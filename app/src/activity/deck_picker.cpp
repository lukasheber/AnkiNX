#include "activity/deck_picker.hpp"

#include "activity/deck_overview.hpp"
#include "activity/forest.hpp"
#include "activity/profiles.hpp"
#include "activity/recap.hpp"
#include "activity/reviewer.hpp"
#include "anki/api.hpp"
#include "app.hpp"
#include "activity/settings.hpp"
#include "activity/stats.hpp"
#include "util/forest.hpp"
#include "util/settings.hpp"
#include "util/sync_flow.hpp"
#include "util/update.hpp"
#include "util/wake.hpp"
#include "view/forest_view.hpp"
#include "view/halo_label.hpp"

#include <algorithm>
#include <chrono>
#include <functional>
#include <utility>

using namespace brls::literals;

namespace
{

const char* ICON_SYNC     = "\xEE\x98\xA7"; // Material sync
const char* ICON_SETTINGS = "\xEE\xA2\xB8"; // Material settings
const char* ICON_EXIT     = "\xEE\xA1\xB9"; // Material exit_to_app
const char* ICON_CLOUD     = "\xEE\x8A\xBF"; // Material cloud_done
const char* ICON_STREAK    = "\xEE\xA0\x8E"; // Material whatshot (a flame)
const char* ICON_FOREST    = "\xEE\x90\x86"; // Material nature (a tree)
const char* ICON_CLOUD_OFF ="\xEE\x8B\x81"; // Material cloud_off

// Width of a line of text in the regular font, as a Label measures it.
float textWidth(const std::string& text, float fontSize)
{
    NVGcontext* vg = brls::Application::getNVGContext();
    if (!vg)
        return 0;
    float bounds[4];
    nvgSave(vg);
    nvgFontFaceId(vg, brls::Application::getFont(brls::FONT_REGULAR));
    nvgFontSize(vg, fontSize);
    nvgTextBounds(vg, 0, 0, text.c_str(), nullptr, bounds);
    nvgRestore(vg);
    return bounds[2] - bounds[0];
}

bool darkTheme() { return brls::Application::getThemeVariant() == brls::ThemeVariant::DARK; }

// Secondary text, readable on both themes (borealis' disabled grey is too
// dark on the dark background). dark: the look's (applyLook).
NVGcolor mutedColor(bool dark)
{
    return dark ? nvgRGB(185, 185, 185) : nvgRGB(110, 110, 110);
}

brls::Theme& lookTheme(bool dark) { return dark ? brls::Theme::getDarkTheme() : brls::Theme::getLightTheme(); }

} // namespace

// An icon label that can turn, anticlockwise, a turn a second (the sync icon
// while media syncs in the background).
class SpinningLabel : public brls::Label
{
  public:
    void setSpinning(bool on) { spinning = on; }
    bool isSpinning() const { return spinning; }

    // Drawn here, not by Label, so it turns about the icon's own centre: a
    // Material icon fills a font-size square standing on the baseline, while
    // the label's box is a line of text (taller, centred elsewhere).
    void draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style,
              brls::FrameContext*) override
    {
        float size = getFontSize();
        float cx = x + width / 2, cy = y + height / 2;
        nvgSave(vg);
        nvgTranslate(vg, cx, cy);
        if (spinning)
        {
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
            nvgRotate(vg, -(float)(ms % 1000) / 1000.0f * 2 * NVG_PI);
        }
        nvgFontFaceId(vg, getFont());
        nvgFontSize(vg, size);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
        nvgFillColor(vg, a(getTextColor()));
        nvgText(vg, -size / 2, size / 2, getFullText().c_str(), nullptr);
        nvgRestore(vg);
    }

  private:
    bool spinning = false;
};

namespace
{

// "11236" -> "11,236" (the separator as the language writes it).
std::string groupDigits(long long n)
{
    std::string digits = std::to_string(n);
    std::string sep    = "ankinx/sync/digit_group"_i18n;
    std::string out;
    for (size_t i = 0; i < digits.size(); i++)
    {
        if (i > 0 && (digits.size() - i) % 3 == 0)
            out += sep;
        out += digits[i];
    }
    return out;
}

// A header button: the controller button's glyph and an icon; tappable.
// dot: a small badge on the icon, hidden until set visible. glyph: the label
// to show the icon in (one made here if null).
brls::Box* headerButton(brls::ControllerButton button, const char* icon, std::function<void()> action,
                        brls::Box** dot = nullptr, brls::Label* glyph = nullptr)
{
    auto* box = new brls::Box(brls::Axis::ROW);
    box->setAlignItems(brls::AlignItems::CENTER);
    box->setPadding(4, 10, 4, 10);
    box->setMarginLeft(14);
    auto* key = new brls::Label();
    key->setFontSize(22);
    key->setText(brls::Hint::getKeyIcon(button, true));
    key->setMarginRight(8);
    box->addView(key);
    if (!glyph)
        glyph = new brls::Label();
    glyph->setFontSize(30);
    glyph->setText(icon);
    box->addView(glyph);
    if (dot)
    {
        *dot = new brls::Box();
        (*dot)->setWidth(10);
        (*dot)->setHeight(10);
        (*dot)->setCornerRadius(5);
        (*dot)->setBackgroundColor(nvgRGB(66, 165, 245));
        (*dot)->setPositionType(brls::PositionType::ABSOLUTE);
        (*dot)->setPositionTop(4);
        (*dot)->setPositionRight(6);
        (*dot)->setVisibility(brls::Visibility::INVISIBLE);
        box->addView(*dot);
    }
    box->addGestureRecognizer(new brls::TapGestureRecognizer(box, std::move(action)));
    return box;
}

class DeckDataSource : public brls::RecyclerDataSource
{
  public:
    explicit DeckDataSource(DeckPickerActivity* activity)
        : activity(activity)
    {
    }

    int numberOfSections(brls::RecyclerFrame*) override { return 1; }

    int numberOfRows(brls::RecyclerFrame*, int) override { return (int)activity->getEntries().size(); }

    brls::RecyclerCell* cellForRow(brls::RecyclerFrame* recycler, brls::IndexPath index) override
    {
        auto* cell = (DeckCell*)recycler->dequeueReusableCell("Deck");
        size_t row = index.row;
        cell->bind(activity->getEntries()[row]);
        // (a cell made, or last coloured, in the other look)
        app::recolour(cell, DeckCell::darkLook);
        cell->showSeparator();
        // (over the forest, the highlighted row shows it through: only its frame is drawn)
        cell->setHideHighlightBackground(activity->forestOn());
        cell->onToggle   = [this, row] { activity->toggle(row); };
        cell->onOverview = [this, row] { activity->overview(row); };
        cell->onFocused  = [this, row] { activity->rememberFocus(row); };
        return cell;
    }

    void didSelectRowAt(brls::RecyclerFrame*, brls::IndexPath index) override { activity->study(index.row); }

  private:
    DeckPickerActivity* activity;
};

} // namespace

bool DeckCell::darkLook = false;

void DeckCell::showSeparator()
{
    // (isFocused: in onFocusLost the focus is not moved yet)
    bool hidden = isFocused() && brls::Application::getInputType() != brls::InputType::TOUCH;
    setLineColor(hidden ? brls::TRANSPARENT : lookTheme(darkLook)["brls/sidebar/separator"]);
}

void DeckCell::onFocusGained()
{
    brls::RecyclerCell::onFocusGained();
    showSeparator();
    if (onFocused)
        onFocused();
}

void DeckCell::onFocusLost()
{
    brls::RecyclerCell::onFocusLost();
    showSeparator();
}

DeckCell::DeckCell()
{
    this->inflateFromXMLRes("xml/cells/deck_cell.xml");
    this->registerAction("ankinx/decks/toggle"_i18n, brls::BUTTON_Y, [this](brls::View*) {
        if (onToggle)
            onToggle();
        return true;
    });
    this->registerAction("ankinx/decks/overview"_i18n, brls::BUTTON_RB, [this](brls::View*) {
        if (onOverview)
            onOverview();
        return true;
    });
    this->updateActionHint(brls::BUTTON_A, "ankinx/decks/study"_i18n);
    moreIcon->setText("\xEE\x97\x93"); // Material more_horiz
    more->addGestureRecognizer(new brls::TapGestureRecognizer(more, [this] {
        if (onOverview)
            onOverview();
    }));
    inputChanged = brls::Application::getGlobalInputTypeChangeEvent()->subscribe([this](brls::InputType) { showSeparator(); });
}

DeckCell::~DeckCell()
{
    brls::Application::getGlobalInputTypeChangeEvent()->unsubscribe(inputChanged);
}

DeckCell* DeckCell::create() { return new DeckCell(); }

void DeckCell::bind(const DeckEntry& deck)
{
    // Indent subdecks; ▶ collapsed / ▼ expanded parents.
    arrow->setMarginLeft((float)(deck.level - 1) * 32.0f);
    arrow->setText(deck.hasChildren ? (deck.collapsed ? "▶" : "▼") : "");
    name->setText(deck.name);
    app::setCount(newCount, deck.newCount, app::CountQueue::New, darkLook);
    app::setCount(learnCount, deck.learnCount, app::CountQueue::Learn, darkLook);
    app::setCount(reviewCount, deck.reviewCount, app::CountQueue::Review, darkLook);
    // Y says what it would do here; greyed out on decks without subdecks.
    this->updateActionHint(brls::BUTTON_Y,
                           deck.hasChildren && !deck.collapsed ? "ankinx/decks/collapse"_i18n
                                                               : "ankinx/decks/expand"_i18n);
    this->setActionAvailable(brls::BUTTON_Y, deck.hasChildren);
}

void DeckPickerActivity::onContentAvailable()
{
    DeckCell::darkLook = darkTheme(); // (until the forest is known: applyLook)
    decks->estimatedRowHeight = 64;
    decks->registerCell("Deck", [] { return DeckCell::create(); });
    decks->setDataSource(new DeckDataSource(this));

    auto* frame = (brls::AppletFrame*)this->getView("frame");
    frame->setTitle("ankinx/title"_i18n);
    // A second, smaller line under the title: the cards due today, as in
    // AnkiDroid's toolbar.
    if (auto* title = dynamic_cast<brls::Label*>(frame->getView("brls/applet_frame/title_label")))
    {
        if (auto* titleBox = dynamic_cast<brls::Box*>(title->getParent()))
        {
            titleBox->setAxis(brls::Axis::COLUMN);
            titleBox->setJustifyContent(brls::JustifyContent::CENTER);
            titleBox->setPaddingTop(0);
            titleBox->setPaddingBottom(0);
            title->setMarginTop(0);
            dueLabel = new HaloLabel();
            dueLabel->setFontSize(16);
            dueLabel->setMarginTop(2);
            dueLabel->setTextColor(mutedColor(darkTheme()));
            dueLabel->setVisibility(brls::Visibility::INVISIBLE);
            titleBox->addView(dueLabel);
        }
    }
    account->setTextColor(mutedColor(darkTheme()));
    studiedToday->setTextColor(mutedColor(darkTheme()));
    streakLabel->setTextColor(mutedColor(darkTheme()));
    streakIcon->setText(ICON_STREAK);
    // The forest behind it all, if one is chosen (Settings > Background): first,
    // so the header, the list and the footer draw over it. Grown at each
    // refresh; its tree count by the streak opens it on the whole screen.
    forest = new ForestView(true);
    // (the asteroid's strike plays once: then the backend hears it was seen)
    forest->onEvent = [](const std::string& name, const std::string& key) {
        if (name != "strikeSeen")
            return;
        brls::Logger::info("forest: the strike of {} has played", key);
        brls::async([key] {
            try
            {
                anki::call("forest_seen", { { "key", key } });
            }
            catch (const anki::Error& e)
            {
                brls::Logger::error("forest: {}", e.what());
            }
        });
    };
    frame->addView(forest, 0);
    forest->onReady = [this] {
        forestDrawn = true;
        revealWhenReady();
    };
    // The splash, over everything (the last view of the frame).
    splash = new brls::Box(brls::Axis::COLUMN);
    // It holds the focus (unseen) while it shows, so no highlight (drawn over
    // everything) shows through it, even after a dialog gives the focus back.
    splash->setFocusable(true);
    splash->setHideHighlight(true);
    splash->setPositionType(brls::PositionType::ABSOLUTE);
    splash->setPositionTop(0);
    splash->setPositionLeft(0);
    splash->setWidthPercentage(100);
    splash->setHeightPercentage(100);
    splash->setJustifyContent(brls::JustifyContent::CENTER);
    splash->setAlignItems(brls::AlignItems::CENTER);
    splash->setBackgroundColor(brls::Application::getTheme()["brls/background"]);
    auto* splashIcon = new brls::Image();
    splashIcon->setImageFromRes("icon/icon.jpg");
    splashIcon->setWidth(144);
    splashIcon->setHeight(144);
    splashIcon->setCornerRadius(28);
    splash->addView(splashIcon);
    splashText = new brls::Label();
    splashText->setText("ankinx/decks/loading"_i18n);
    splashText->setFontSize(20);
    splashText->setTextColor(mutedColor(darkTheme())); // (the splash is in the theme)
    splashText->setMarginTop(28);
    splash->addView(splashText);
    // Its own buttons come first: none of the header's (sync, settings,
    // forest, quit) under it.
    for (brls::ControllerButton button : { brls::BUTTON_X, brls::BUTTON_BACK, brls::BUTTON_LB, brls::BUTTON_START })
        splash->registerAction("", button, [](brls::View*) { return true; }, true);
    frame->addView(splash);
    // Nothing shows over it: dialogs and notifications wait until it is gone.
    // The opening sync runs under it, and it says so.
    app::holdUi();
    app::heldWorkEvent()->subscribe([this](std::string text) {
        if (!splash)
            return;
        heldWorking = !text.empty();
        splashText->setText(heldWorking ? text : "ankinx/decks/loading"_i18n);
        // Done: the list as the sync left it, and the splash waits for it
        // (a list from before the sync would change under the user's eyes).
        if (!heldWorking)
        {
            refresh();
            refreshAwaited = refreshesStarted;
        }
    });
    brls::sync([this] {
        if (splash)
            brls::Application::giveFocus(splash);
    });
    // (never longer than this, whatever is slow: the opening message shows)
    brls::delay(10000, [this] { reveal(); });
    forestIcon->setText(ICON_FOREST);
    forestLabel->setTextColor(mutedColor(darkTheme()));
    forestBox->addGestureRecognizer(new brls::TapGestureRecognizer([this](brls::TapGestureStatus status, brls::Sound*) {
        if (status.state == brls::GestureState::END)
            openForest();
    }));
    // The streak opens the statistics, Memory Forest's heatmap first.
    streakBox->addGestureRecognizer(new brls::TapGestureRecognizer([this](brls::TapGestureStatus status, brls::Sound*) {
        if (status.state == brls::GestureState::END)
            brls::Application::pushActivity(new StatsActivity(0, "ankinx/stats/all_decks"_i18n, forestData));
    }));
    fitTable();
    // This is the root screen: B must not quit by accident (+ quits).
    frame->registerAction("", brls::BUTTON_B, [](brls::View*) { return true; }, true);
    // Screen-wide actions sit in the header, on the right (their buttons, or
    // a tap); the footer keeps what applies to the highlighted deck.
    frame->registerAction("ankinx/decks/sync"_i18n, brls::BUTTON_X, [this](brls::View*) {
        this->sync();
        return true;
    }, true);
    frame->registerAction("ankinx/settings/title"_i18n, brls::BUTTON_BACK, [this](brls::View*) {
        this->openSettings();
        return true;
    }, true);
    frame->registerAction("ankinx/forest/title"_i18n, brls::BUTTON_LB, [this](brls::View*) {
        this->openForest();
        return true;
    }, true);
    app::registerQuit(frame, true);
    if (auto* hintBox = dynamic_cast<brls::Box*>(frame->getView("brls/applet_frame/hint_box")))
    {
        hintBox->setMarginTop(0);
        hintBox->setAlignSelf(brls::AlignSelf::CENTER);
        hintBox->setAlignItems(brls::AlignItems::CENTER);
        // While media syncs in the background the icon turns and its
        // progress is written to the left of the button.
        syncIcon         = new SpinningLabel();
        auto* syncButton = headerButton(brls::BUTTON_X, ICON_SYNC, [this] { sync(); }, &syncDot, syncIcon);
        mediaLabel       = new brls::Label();
        mediaLabel->setFontSize(17);
        mediaLabel->setSingleLine(true);
        mediaLabel->setTextColor(mutedColor(darkTheme()));
        mediaLabel->setMarginRight(10);
        mediaLabel->setVisibility(brls::Visibility::GONE);
        syncButton->addView(mediaLabel, 0);
        hintBox->addView(syncButton);
        sync_flow::mediaSyncEvent()->subscribe([this](bool active) { showMediaSync(active); });
        showMediaSync(sync_flow::mediaSyncing());
        hintBox->addView(headerButton(brls::BUTTON_BACK, ICON_SETTINGS, [this] { openSettings(); }));
        hintBox->addView(headerButton(brls::BUTTON_START, ICON_EXIT, [] { app::quit(); }));
    }
    // The footer's hints are made again at each focus change, in the theme's
    // colours: then in the list's look. (after the footer's own handler, which
    // subscribed when the frame was made)
    brls::Application::getGlobalHintsUpdateEvent()->subscribe([this] {
        app::recolour(this->getView("brls/applet_frame/footer"), DeckCell::darkLook);
    });

    // Woken from sleep: the day may have turned and other devices may have
    // synced. Refresh and pull their changes (if automatic sync is on) once
    // Wi-Fi is back, or, while studying, back on this screen; the card being
    // studied stays as it is. (This screen lives as long as the app.)
    wake::event()->subscribe([this] {
        syncAfterWake = true;
        brls::delay(5000, [this] {
            auto stack = brls::Application::getActivitiesStack();
            if (!stack.empty() && stack.back() == this)
                wakeSync();
        });
    });

    openCollection();
}

void DeckPickerActivity::wakeSync()
{
    if (!syncAfterWake || !ready)
        return;
    syncAfterWake = false;
    refresh();
    sync_flow::autoSync([this] { afterSync(); }, sync_flow::Mode::Automatic, true);
}

void DeckPickerActivity::onResume()
{
    // Also called when a dialog closes (dialogs are activities).
    covered = false;
    if (!ready)
        return;
    // (a rebuild the study screen waited for, left before it ended: followed
    // from here, so that the forest moves and the CPU boost ends with it)
    watchRwkv(true);
    if (returningFromSettings)
    {
        // The account may have changed there.
        returningFromSettings = false;
        afterSync();
    }
    else
        refresh();
    if (syncAfterWake)
    {
        // Woken while elsewhere: this sync also uploads any reviews.
        returningFromStudy = false;
        wakeSync();
    }
    else if (returningFromStudy)
    {
        // Due counts have changed; upload the reviews if automatic sync is on.
        returningFromStudy = false;
        sync_flow::autoSync([this] { afterSync(); }, sync_flow::Mode::Automatic, false);
    }
}

void DeckPickerActivity::openCollection()
{
    showMessage("ankinx/decks/opening"_i18n);
    std::string locale = brls::Application::getPlatform()->getLocale();
    brls::async([this, locale] {
        try
        {
            // (Anki reads "zh" and "zh-Hans" as Simplified Chinese; the console's
            // Traditional Chinese is Anki's zh-TW)
            std::string ankiLocale = locale.rfind("zh-Hant", 0) == 0 ? "zh-TW" : locale;
            anki::json langs       = { ankiLocale, locale.substr(0, locale.find('-')), "en" };
            // RWKV's models are in the app's resources (romfs on the console);
            // Deck options > RWKV > Advanced: the model ("rwkv_size": "small", the
            // default, or "tiny") and "one model for both schedulers".
            anki::json size = settings::get("rwkv_size");
            anki::call("init", { { "base_dir", anki::dataDir() },
                                 { "langs", langs },
                                 { "rwkv_models", BRLS_ASSET("rwkv") },
                                 { "rwkv_size", size.is_string() ? size.get<std::string>() : "small" },
                                 { "rwkv_single_model", settings::get("rwkv_single_model") == true } });
            anki::json status = anki::call("open");
            brls::sync([this, status] {
                ready = true;
                enterProfile(status);
                // The list first, then the opening sync: the backend answers one call at a
                // time, so a list asked for with the sync started could wait for all of it,
                // longer than the splash waits, and the table would come in after it.
                refresh([this] {
                    // Bring in what was studied on other devices, as Anki desktop
                    // does on startup.
                    sync_flow::autoSync([this] { afterSync(); }, sync_flow::Mode::Automatic, true);
                    update::checkInBackground();
                });
                watchRwkv();
            });
        }
        catch (const anki::Error& e)
        {
            std::string text = "ankinx/decks/open_failed"_i18n + "\n\n" + e.what();
            brls::sync([this, text] {
                showMessage(text);
                reveal();
            });
        }
    });
}

void DeckPickerActivity::refresh(std::function<void()> then)
{
    int number = ++refreshesStarted;
    brls::async([this, number, then] {
        try
        {
            anki::json tree = anki::call("deck_tree");
            std::vector<DeckEntry> list;
            for (const auto& d : tree["decks"])
                list.push_back(DeckEntry {
                    d["id"].get<int64_t>(), d["name"].get<std::string>(), d["level"].get<int>(),
                    d["collapsed"].get<bool>(), d["has_children"].get<bool>(), d["new"].get<int>(),
                    d["learn"].get<int>(), d["review"].get<int>(), d.value("filtered", false) });
            // Anki's offline check (no network): reviews or edits not uploaded.
            anki::json status    = anki::call("status");
            const auto& needed   = status["sync_needed"];
            bool pending         = status["username"].is_string() && needed.is_string() && needed != "none";
            std::string studied = tree.value("studied_today", "");
            int streak          = tree.value("streak", 0);
            bool streakCapped   = tree.value("streak_capped", false);
            float pace          = tree.value("secs_per_card", 0.0f);
            brls::sync([this, number, then, list, pending, studied, streak, streakCapped, pace] {
                auto done = [then] {
                    if (then)
                        then();
                };
                // (an older refresh that ends after a newer one: its counts are stale)
                if (number < refreshShown)
                    return done();
                refreshShown = number;
                // Not rebuilt under another screen (onResume refreshes once the
                // list shows again): a reload, or a new width, hands the cells out
                // again for other rows, and the cell borealis gives the focus back
                // to when that screen closes would show another deck. (covered,
                // not the stack's top: a closing screen is on it until it fades)
                bool onTop = !covered;
                if (!onTop && decks->getVisibility() == brls::Visibility::VISIBLE)
                    return done();
                entries     = list;
                secsPerCard = pace;
                studiedToday->setText(studied.empty() ? "ankinx/decks/none_studied"_i18n : studied);
                updateStreak(streak, streakCapped);
                growForest();
                fitStatusLine();
                updateSyncDot(pending);
                updateDueLabel();
                fitTable();
                if (!listShown)
                {
                    listShown = true;
                    // (a forest slow to draw its first frame doesn't hold the
                    // list: it fades in when it comes)
                    brls::delay(5000, [this] {
                        forestWaitOver = true;
                        revealWhenReady();
                    });
                }
                // after this frame's layout: the list in place
                brls::sync([this] { revealWhenReady(); });
                if (entries.empty())
                {
                    // (where to copy a collection to: each profile has its folder)
                    showMessage(profile.empty() ? "ankinx/decks/empty"_i18n
                                                : brls::getStr("ankinx/profiles/empty", profileDir));
                    return done();
                }
                message->setVisibility(brls::Visibility::GONE);
                decks->setVisibility(brls::Visibility::VISIBLE);
                focusedIndex = std::min(focusedIndex, entries.size() - 1);
                decks->setDefaultCellFocus(brls::IndexPath(0, focusedIndex));
                decks->reloadData();
                // The list was hidden while loading, so nothing had focus.
                // (not under the splash: its highlight would draw over it)
                if (!splash && onTop)
                    focusList();
                done();
            });
        }
        catch (const anki::Error& e)
        {
            std::string text = e.what();
            brls::sync([this, text, then] {
                showMessage(text);
                reveal();
                if (then)
                    then();
            });
        }
    });
}

void DeckPickerActivity::study(size_t index)
{
    if (index >= entries.size())
        return;
    rememberFocus(index);
    const DeckEntry& deck = entries[index];
    returningFromStudy    = true;
    brls::Application::pushActivity(new ReviewerActivity(deck.id, deck.name));
}

void DeckPickerActivity::overview(size_t index)
{
    if (index >= entries.size())
        return;
    rememberFocus(index);
    // Studying usually follows: refresh and sync on the way back, as after study.
    returningFromStudy = true;
    brls::Application::pushActivity(new DeckOverviewActivity(entries[index].id, entries[index].filtered));
}

void DeckPickerActivity::toggle(size_t index)
{
    if (index >= entries.size() || !entries[index].hasChildren)
        return;
    rememberFocus(index);
    int64_t id     = entries[index].id;
    bool collapsed = !entries[index].collapsed;
    brls::async([this, id, collapsed] {
        try
        {
            anki::call("set_collapsed", { { "deck_id", id }, { "collapsed", collapsed } });
        }
        catch (const anki::Error& e)
        {
            std::string text = e.what();
            brls::sync([text] { brls::Application::notify(text); });
        }
        brls::sync([this] { refresh(); });
    });
}

void DeckPickerActivity::sync()
{
    if (!ready || splash)
        return;
    sync_flow::start([this] { afterSync(); });
}

void DeckPickerActivity::afterSync()
{
    // Another profile since (Settings > Account): another collection, to
    // bring up to date as when the app opens.
    bool switched = false;
    try
    {
        switched = enterProfile(anki::call("status"));
    }
    catch (const anki::Error&)
    {
    }
    refresh();
    // (a full download opened the collection again: RWKV starts over)
    watchRwkv();
    if (switched)
        sync_flow::autoSync([this] { afterSync(); }, sync_flow::Mode::Automatic, true);
}

void DeckPickerActivity::watchRwkv(bool quiet)
{
    if (!quiet)
        rwkvQuiet = false;
    if (rwkvWatching)
        return;
    rwkvWatching = true;
    rwkvQuiet    = quiet;
    pollRwkv();
}

void DeckPickerActivity::pollRwkv()
{
    // (often while it loads: the counts change once it's ready)
    brls::delay(rwkvLoading ? 500 : 2000, [this] {
        brls::async([this] {
            anki::json status;
            try
            {
                status = anki::call("rwkv_status");
            }
            catch (const anki::Error& e)
            {
                status = { { "state", "error" }, { "error", e.what() } };
            }
            brls::sync([this, status] {
                std::string state = status.value("state", "");
                rwkvLoading = state == "loading";
                ForestView::hold(rwkvLoading);
                if (state == "loading")
                {
                    // (a rebuild: its end is news, quiet or not)
                    rwkvQuiet = false;
                    // (logged every 2 s, as before the faster polling)
                    static int polls = 0;
                    if (polls++ % 4 == 0)
                        brls::Logger::info("RWKV: loading, {} of {} reviews replayed", status.value("done", 0),
                                           status.value("total", 0));
                    pollRwkv();
                    return;
                }
                rwkvWatching = false;
                if (std::exchange(rwkvQuiet, false))
                    return;
                brls::Logger::info("RWKV: {}", status.dump());
                if (state == "ready")
                {
                    // No notice: studying an RWKV deck waits for this on its
                    // own (the study screen's wait moves on by itself), and a
                    // sync reloads the state each time.
                    rwkvTold.clear();
                    refresh();
                }
                else if (state == "off" && status.value("reason", "") != "not_used")
                {
                    // Presets set to RWKV, but it can't run here: FSRS
                    // schedules them, as on clients without RWKV.
                    std::string told = profile + "/" + status.value("reason", "");
                    if (std::exchange(rwkvTold, told) == told)
                        return;
                    app::notify(status.value("reason", "") == "memory" ? "ankinx/decks/rwkv_off_memory"_i18n
                                                                                       : "ankinx/decks/rwkv_off"_i18n);
                }
            });
        });
    });
}

// What the status says of the profile in use and its account, for the
// status line and the settings that go with a profile; whether it is
// another profile than before.
bool DeckPickerActivity::enterProfile(const anki::json& status)
{
    std::string id = status.value("profile", "");
    bool switched  = id != profile;
    profile        = id;
    profileDir     = status.value("profile_dir", "");
    settings::setProfile(id);
    if (switched)
        focusedIndex = 0;
    // Named only when there is more than one.
    profileName = status.value("profile_count", 1) > 1 ? profiles::displayName(status.value("profile_name", "")) : "";
    updateAccountLabel(status["username"].is_string() ? status["username"].get<std::string>() : "");
    return switched;
}

// Settings (account, controls, about), docs/ux-plan.md (Settings).
void DeckPickerActivity::openSettings()
{
    if (!ready)
        return;
    returningFromSettings = true;
    brls::Application::pushActivity(new SettingsActivity());
}

void DeckPickerActivity::updateAccountLabel(const std::string& username)
{
    // Short, so it never runs into the centred study line: an icon and the
    // username, after the profile's name when there are several.
    account->setText((profileName.empty() ? "" : profileName + "  ·  ") +
                     (username.empty() ? std::string(ICON_CLOUD_OFF) + "  " + "ankinx/decks/not_logged_in"_i18n
                                       : std::string(ICON_CLOUD) + "  " + username));
    fitStatusLine();
}

// The account (left) stops short of the centred study line: a long email
// ends in "…" instead of running into it.
void DeckPickerActivity::fitStatusLine()
{
    const float LEFT = 65, GAP = 24;
    float studied    = textWidth(studiedToday->getFullText(), 17);
    float room       = (brls::Application::contentWidth - studied) / 2 - LEFT - GAP;
    float needed     = textWidth(account->getFullText(), 16) + 2;
    account->setWidth(std::max(80.0f, std::min(needed, room)));
}

void DeckPickerActivity::updateSyncDot(bool pending)
{
    if (syncDot)
        syncDot->setVisibility(pending ? brls::Visibility::VISIBLE : brls::Visibility::INVISIBLE);
}

// A media sync running in the background: the sync icon turns, and once it
// has files to move (most syncs only check) its progress is written beside
// it, updated until it ends.
void DeckPickerActivity::showMediaSync(bool active)
{
    syncIcon->setSpinning(active);
    int generation = ++mediaGeneration;
    mediaLabel->setVisibility(brls::Visibility::GONE);
    if (active)
        refreshMediaProgress(generation);
}

void DeckPickerActivity::refreshMediaProgress(int generation)
{
    brls::async([this, generation] {
        anki::json progress;
        try
        {
            progress = anki::call("media_sync_progress");
        }
        catch (const anki::Error&)
        {
            // Not this time (the collection opening, say): ask again below.
        }
        brls::sync([this, generation, progress] {
            if (generation != mediaGeneration)
                return;
            static int loggedGeneration = 0;
            if (progress.is_object() && progress["usn_error"].is_string() &&
                loggedGeneration != generation)
            {
                loggedGeneration = generation;
                brls::Logger::warning("media sync: AnkiWeb's media position unknown ({}), no percentage",
                                      progress["usn_error"].get<std::string>());
            }
            if (progress.is_object() && progress.value("moving", false))
            {
                if (progress["files"].is_number())
                {
                    std::string files = groupDigits(progress["files"].get<long long>());
                    mediaLabel->setText(progress["percent"].is_number()
                                            ? brls::getStr("ankinx/sync/media_progress", files,
                                                           progress["percent"].get<int>())
                                            : brls::getStr("ankinx/sync/media_files", files));
                }
                else
                {
                    // (no media list yet: a profile's first media download)
                    mediaLabel->setText("ankinx/sync/media_syncing"_i18n);
                }
                mediaLabel->setVisibility(brls::Visibility::VISIBLE);
            }
            brls::delay(1500, [this, generation] {
                if (generation == mediaGeneration)
                    refreshMediaProgress(generation);
            });
        });
    });
}

// Top-level decks' counts already include their subdecks' (within limits).
void DeckPickerActivity::updateDueLabel()
{
    if (!dueLabel)
        return;
    int due = 0;
    for (const auto& deck : entries)
        if (deck.level == 1)
            due += deck.newCount + deck.learnCount + deck.reviewCount;
    std::string text = due == 0 ? "ankinx/decks/due_none"_i18n
                                : brls::getStr(due == 1 ? "ankinx/decks/due_one" : "ankinx/decks/due_other",
                                               std::to_string(due));
    // "~N min" at the recent pace, as AnkiDroid shows (learning cards come
    // back, so it is a rough guide).
    if (due > 0 && secsPerCard > 0)
    {
        int minutes = (int)(due * secsPerCard / 60 + 0.5f);
        text += "  ·  " + (minutes < 1 ? "ankinx/decks/estimate_short"_i18n
                                       : brls::getStr("ankinx/decks/estimate", std::to_string(minutes)));
    }
    dueLabel->setText(text);
    dueLabel->setVisibility(brls::Visibility::VISIBLE);
}

// Days in a row with reviews (today counts once studied); hidden at 0.
void DeckPickerActivity::updateStreak(int days, bool capped)
{
    streakBox->setVisibility(days > 0 ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
    std::string number = std::to_string(days) + (capped ? "+" : "");
    streakLabel->setText(brls::getStr(days == 1 ? "ankinx/decks/streak_one" : "ankinx/decks/streak_other", number));
}

// The table is only as wide as the longest deck name (with its indent)
// needs, centred on the screen, so the counts stay close to the names.
void DeckPickerActivity::fitTable()
{
    // Widths from deck_cell.xml: padding 20 + arrow 36 ... counts 3 × 90 +
    // ⋯ 60 + padding 10.
    const float FIXED = 20 + 36 + 3 * 90 + 60 + 10;
    const float GAP   = 48; // between the name and the first count
    float names       = 0;
    for (const auto& deck : entries)
        names = std::max(names, (float)(deck.level - 1) * 32.0f + textWidth(deck.name, 22));
    float width = std::clamp(FIXED + names + GAP, 760.0f, 1200.0f);
    decks->setWidth(width);
    columns->setWidth(width);
}

void DeckPickerActivity::showMessage(const std::string& text)
{
    message->setText(text);
    message->setVisibility(brls::Visibility::VISIBLE);
    decks->setVisibility(brls::Visibility::GONE);
}

// Memory Forest, if a scenery is chosen: grown from the collection (the
// backend keeps it until the collection changes, so a refresh with nothing
// new leaves the scene as it is), behind the list, with its tree count.
void DeckPickerActivity::revealWhenReady()
{
    if (listShown && !heldWorking && refreshShown >= refreshAwaited && (!forestShown || forestDrawn || forestWaitOver))
        reveal();
}

void DeckPickerActivity::reveal()
{
    if (!splash)
        return;
    brls::Box* view = splash;
    splash          = nullptr;
    view->setFocusable(false);
    // (what waited for it shows once it is gone)
    view->hide([view] {
        view->setVisibility(brls::Visibility::GONE);
        app::releaseUi();
    }, true, 250);
    // The forest not drawn yet: it fades in when it is.
    if (forestShown && !forestDrawn)
        forest->fadeIn = true;
    if (decks->getVisibility() == brls::Visibility::VISIBLE && brls::Application::getActivitiesStack().back() == this)
        focusList();
}

// The focus on the remembered row's cell. (giveFocus(decks) alone takes the
// cell the recycler noted last, another row's when the list was filled while
// hidden under the splash.)
void DeckPickerActivity::focusList()
{
    brls::View* cell = decks->getVisibleCell(brls::IndexPath(0, focusedIndex));
    brls::Application::giveFocus(cell ? cell : decks);
}

void DeckPickerActivity::applyLook()
{
    bool dark          = darkTheme() || forestShown;
    DeckCell::darkLook = dark;
    brls::Theme& theme = lookTheme(dark);
    auto* frame        = (brls::AppletFrame*)this->getView("frame");
    // What borealis draws from the theme (the highlight, the veil over the
    // forest), then what it coloured when it made the views.
    frame->overrideTheme(&theme);
    app::recolour(frame, dark);
    if (brls::View* header = frame->getView("brls/applet_frame/header"))
        header->setLineColor(theme["brls/applet_frame/separator"]);
    if (auto* footer = dynamic_cast<brls::Box*>(frame->getView("brls/applet_frame/footer")))
        if (!footer->getChildren().empty())
            footer->getChildren()[0]->setLineColor(theme["brls/applet_frame/separator"]); // (its top line)
    decks->setLineColor(theme["brls/sidebar/separator"]);
    for (brls::Label* label : { dueLabel, (brls::Label*)account, (brls::Label*)studiedToday, (brls::Label*)streakLabel,
                                (brls::Label*)forestLabel, mediaLabel })
        if (label)
            label->setTextColor(mutedColor(dark));
    colNew->setTextColor(app::countColor(app::CountQueue::New, dark));
    colLearn->setTextColor(app::countColor(app::CountQueue::Learn, dark));
    colDue->setTextColor(app::countColor(app::CountQueue::Review, dark));
}

void DeckPickerActivity::growForest()
{
    const forest::Scenery* scenery = forest::forToday();
    forestShown          = scenery != nullptr;
    HaloLabel::backdrop = forestShown;
    applyLook();
    if (!scenery)
    {
        forestData.clear();
        forest->show("");
        forestBox->setVisibility(brls::Visibility::GONE);
        return;
    }
    brls::async([this, scenery] {
        try
        {
            forest::Grown grown = forest::grow(*scenery);
            brls::sync([this, data = std::move(grown.data), trees = grown.trees, recap = grown.recap] {
                forestData = data;
                forest->show(data);
                forestLabel->setText(brls::getStr(trees == 1 ? "ankinx/forest/trees_one" : "ankinx/forest/trees_other",
                                                  std::to_string(trees)));
                forestBox->setVisibility(brls::Visibility::VISIBLE);
                if (recap.entry == "card")
                    offerRecap(recap);
            });
        }
        catch (const anki::Error& e)
        {
            brls::Logger::error("forest: {}", e.what());
        }
    });
}

// The year's recap, from Dec 1 to Jan 15, offered once (the add-on's card in
// the forest's corner): Open, or Not now. Answered either way, it is there
// after from the full-screen forest (L, or the tree count), with Y.
void DeckPickerActivity::offerRecap(const forest::Recap& recap)
{
    // (once a run: the answer reaches the backend in the background, and a
    // refresh before then still has the card)
    static int offered = 0;
    if (offered == recap.year || brls::Application::getActivitiesStack().back() != this)
        return;
    offered = recap.year;
    forest->query("recap", "{}", [this, recap](const std::string& answer) {
        anki::json w = anki::json::parse(answer, nullptr, false);
        if (!w.is_object() || brls::Application::getActivitiesStack().back() != this)
        {
            offered = 0;
            return;
        }
        const anki::json& card = w["card"];
        auto* dialog = new brls::Dialog(card.value("title", "") + "\n\n" + card.value("text", ""));
        // (Open first, as the add-on's card has it: the one focused)
        dialog->addButton(card.value("open", ""), [this] {
            if (!forestData.empty())
                brls::Application::pushActivity(new RecapActivity(forestData, forest));
        });
        dialog->addButton(card.value("notNow", ""), [recap] { RecapActivity::answer(recap.year, recap.early, "dismissed"); });
        app::whenShown([dialog] { dialog->open(); });
    });
}

void DeckPickerActivity::openForest()
{
    if (!forestData.empty())
        brls::Application::pushActivity(new ForestActivity(forestData, forest));
}
