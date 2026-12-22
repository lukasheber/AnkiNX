#include "activity/settings.hpp"

#include "activity/profiles.hpp"
#include "activity/stats.hpp"
#include "anki/api.hpp"
#include "anki_switch_core.h"
#include "app.hpp"
#include "util/forest.hpp"
#include "util/keyboard.hpp"
#include "util/settings.hpp"
#include "util/sync_flow.hpp"
#include "util/update.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>

using namespace brls::literals;

namespace
{

// A scrolling column of cells, as in the Switch's System Settings.
brls::Box* column(brls::ScrollingFrame** scroller)
{
    auto* box = new brls::Box(brls::Axis::COLUMN);
    box->setPadding(20, 40, 30, 40);
    *scroller = new brls::ScrollingFrame();
    (*scroller)->setContentView(box);
    (*scroller)->setGrow(1.0f);
    return box;
}

brls::Header* header(const std::string& title)
{
    auto* h = new brls::Header();
    h->setTitle(title);
    return h;
}

brls::DetailCell* detail(const std::string& title, const std::string& value)
{
    auto* cell = new brls::DetailCell();
    cell->setText(title);
    cell->setDetailText(value);
    return cell;
}

// A value that is "Off" in the switches' grey (BooleanCell's), not the value
// blue, in which it reads as on.
void showOff(brls::DetailCell* cell, bool off)
{
    auto theme = brls::Application::getTheme();
    cell->setDetailTextColor(off ? theme["brls/text_disabled"] : theme["brls/list/listItem_value_color"]);
}

// The same for a selector whose first choice is Off.
void greyFirstChoice(brls::SelectorCell* cell)
{
    showOff(cell, cell->getSelection() == 0);
    cell->getEvent()->subscribe([cell](int index) { showOff(cell, index == 0); });
}

// ---------- Memory Forest's Nature, and Customize (events.rules) ----------

const char* NATURE_LEVELS[] = { "peaceful", "wild", "merciless" };

// What Customize changes in a level: the bad habits' marks, on unless the
// level is Peaceful, and the days behind what a missed day costs.
const char* NATURE_MARKS[] = { "crows", "grass", "tumbleweeds" };
struct NatureNumber
{
    const char* key;
    int level; // (the level it belongs to; -1 every level's)
    int own, lo, hi;
    const char* label;  // ankinx/settings/<label>
    const char* after;  // what follows the days, or nullptr
    bool study;         // "days of study", not "days"
};
const NatureNumber NATURE_NUMBERS[] = {
    { "strike_after", 2, 1, 1, 14, "nature_strikes_after", "nature_without_reviews", false },
    { "fire_from", 1, 3, 1, 14, "nature_breaks_out_after", "nature_without_reviews", false },
    { "fire_heal", 1, 7, 1, 30, "nature_goes_out_after", nullptr, true },
    { "grass_after", -1, 7, 3, 60, "nature_grass_after", "nature_without_new_cards", false },
};

std::string plural(const std::string& key, int n)
{
    return brls::getStr("ankinx/settings/" + key + (n == 1 ? "_one" : "_other"), n);
}

bool natureMark(const anki::json& custom, int level, const char* mark)
{
    auto it = custom.find(mark);
    return it != custom.end() && it->is_boolean() ? it->get<bool>() : level != 0;
}

int natureNumber(const anki::json& custom, int level, const NatureNumber& n)
{
    auto it = custom.find(n.key);
    if ((n.level == -1 || n.level == level) && it != custom.end() && it->is_number_integer())
    {
        int v = it->get<int>();
        if (v >= n.lo && v <= n.hi)
            return v;
    }
    return n.own;
}

int natureNumber(const anki::json& custom, int level, const char* key)
{
    for (const NatureNumber& n : NATURE_NUMBERS)
        if (std::string(n.key) == key)
            return natureNumber(custom, level, n);
    return 0;
}

// Customize's change kept: only what differs from the level's own (the
// config's nature_custom), so a level picked is that level again.
void setNatureCustom(const std::string& key, anki::json value, anki::json own)
{
    anki::json custom = settings::forestNatureCustom();
    if (value == own)
        custom.erase(key);
    else
        custom[key] = std::move(value);
    settings::set("forest_nature_custom", custom);
}

// What a level does, its numbers as Customize has them, and for one that
// takes trees away, that switching back brings them again
// (settings/forest_tab.nature_note).
std::string natureNoteOf(int level)
{
    anki::json custom = settings::forestNatureCustom();
    std::string note;
    if (level == 1)
    {
        int from = natureNumber(custom, 1, "fire_from"), heal = natureNumber(custom, 1, "fire_heal");
        // (no days before it to warn after: smoke each day until you study)
        note = from == 1 ? "ankinx/settings/nature_wild_smoke_daily"_i18n + " " + plural("nature_wild_fire_daily", heal)
                         : plural("nature_wild_smoke", from - 1) + " " + plural("nature_wild_fire", heal);
    }
    else if (level == 2)
        note = plural("nature_merciless", natureNumber(custom, 2, "strike_after"));
    else
        note = "ankinx/settings/nature_peaceful_note"_i18n;
    if (std::any_of(std::begin(NATURE_MARKS), std::end(NATURE_MARKS),
                    [&](const char* m) { return natureMark(custom, level, m); }))
        note += " " + "ankinx/settings/nature_bad_habits"_i18n;
    return level ? note + " " + "ankinx/settings/nature_switch_back"_i18n : note;
}

// (notes: readable in both themes; text_disabled is for values that are off)
brls::Label* hint(const std::string& text)
{
    auto* label = new brls::Label();
    label->setFontSize(16);
    label->setMarginTop(4);
    label->setMarginLeft(16);
    label->setMarginBottom(8);
    label->setTextColor(brls::Application::getTheme()["brls/header/subtitle"]);
    label->setText(text);
    return label;
}

// Customize the level: its numbers, the marks on or off, and a way back to
// the level's own. Filled again when the level changes.
void fillNatureCustom(brls::Box* box, brls::Label* note, int level)
{
    box->clearViews();
    static const char* NAMES[] = { "ankinx/settings/nature_peaceful", "ankinx/settings/nature_wild",
                                   "ankinx/settings/nature_merciless" };
    box->addView(header(brls::getStr("ankinx/settings/nature_customize", brls::getStr(NAMES[level]))));
    anki::json custom = settings::forestNatureCustom();
    // (each row put back to the level's own by Start again)
    auto resets = std::make_shared<std::vector<std::function<void()>>>();
    auto numberRow = [&](const NatureNumber& n) {
        std::vector<std::string> options;
        for (int d = n.lo; d <= n.hi; d++)
        {
            std::string text = std::to_string(d) + " " + plural(n.study ? "nature_days_of_study" : "nature_days", d);
            if (n.after)
                text += " " + brls::getStr(std::string("ankinx/settings/") + n.after);
            options.push_back(text);
        }
        auto* cell = new brls::SelectorCell();
        cell->init(brls::getStr(std::string("ankinx/settings/") + n.label), options,
                   natureNumber(custom, level, n) - n.lo, [n, note, level](int index) {
                       setNatureCustom(n.key, n.lo + index, n.own);
                       note->setText(natureNoteOf(level));
                   });
        resets->push_back([cell, n] { cell->setSelection(n.own - n.lo, true); });
        box->addView(cell);
    };
    for (const NatureNumber& n : NATURE_NUMBERS)
        if (n.level == level)
            numberRow(n);
    static const char* MARK_LABELS[] = { "ankinx/settings/nature_crows", "ankinx/settings/nature_grass",
                                         "ankinx/settings/nature_tumbleweeds" };
    for (int m = 0; m < 3; m++)
    {
        const char* mark = NATURE_MARKS[m];
        auto* cell       = new brls::BooleanCell();
        cell->init(brls::getStr(MARK_LABELS[m]), natureMark(custom, level, mark), [mark, note, level](bool on) {
            setNatureCustom(mark, on, level != 0);
            note->setText(natureNoteOf(level));
        });
        resets->push_back([cell, level] { cell->setOn(level != 0, false); });
        box->addView(cell);
        if (m == 0)
            box->addView(hint("ankinx/settings/nature_crows_note"_i18n));
        else if (m == 1)
            numberRow(NATURE_NUMBERS[3]); // (the grass's days, under it)
        else
            box->addView(hint("ankinx/settings/nature_tumbleweeds_note"_i18n));
    }
    auto* reset = detail(brls::getStr("ankinx/settings/nature_reset", brls::getStr(NAMES[level])), "");
    reset->registerClickAction([resets, note, level](brls::View*) {
        settings::set("forest_nature_custom", anki::json::object());
        for (auto& put : *resets)
            put();
        note->setText(natureNoteOf(level));
        return true;
    });
    box->addView(reset);
}

std::string accountText()
{
    try
    {
        anki::json status = anki::call("status");
        if (status["username"].is_string())
            return status["username"].get<std::string>();
    }
    catch (const anki::Error&)
    {
    }
    return "ankinx/settings/not_logged_in"_i18n;
}

// The profile in use: its name, and its folder on the SD card.
std::string profileText(const char* field = "profile_name")
{
    try
    {
        std::string value = anki::call("status").value(field, "");
        return field == std::string("profile_name") ? profiles::displayName(value) : value;
    }
    catch (const anki::Error&)
    {
        return "";
    }
}

std::string layoutName(controls::Layout layout)
{
    return layout == controls::Layout::OneJoyCon ? "ankinx/controls/layout_one_joycon"_i18n
                                                 : "ankinx/controls/layout_standard"_i18n;
}

// Memory Forest's decks, each in the forest or left out with its subdecks (the add-on's
// Decks tab): a list of every deck, a switch each; `changed` runs after each change.
void openForestDecks(std::function<void()> changed)
{
    struct Deck
    {
        int64_t id;
        std::string name;
        brls::BooleanCell* cell;
    };
    auto decks = std::make_shared<std::vector<Deck>>();
    // a deck is in unless it, or a deck above it, is left out
    auto out = [decks](const Deck& deck, const std::vector<int64_t>& excluded) {
        for (const auto& other : *decks)
            if (std::find(excluded.begin(), excluded.end(), other.id) != excluded.end() &&
                (other.name == deck.name || deck.name.rfind(other.name + "::", 0) == 0))
                return true;
        return false;
    };
    try
    {
        anki::json names = anki::call("deck_names");
        for (const auto& d : names["decks"])
            decks->push_back({ d.value("id", (int64_t)0), d.value("name", ""), nullptr });
    }
    catch (const anki::Error& e)
    {
        brls::Application::notify(e.what());
        return;
    }
    brls::ScrollingFrame* scroller = nullptr;
    brls::Box* box                 = column(&scroller);
    auto* note                     = new brls::Label();
    note->setFontSize(16);
    note->setMarginBottom(12);
    note->setText("ankinx/settings/forest_decks_note"_i18n);
    box->addView(note);
    std::vector<int64_t> excluded = settings::forestExcluded();
    for (size_t i = 0; i < decks->size(); i++)
    {
        Deck& deck   = (*decks)[i];
        size_t level = 0, at = 0;
        while ((at = deck.name.find("::", at)) != std::string::npos)
            level++, at += 2;
        size_t last = deck.name.rfind("::");
        deck.cell   = new brls::BooleanCell();
        deck.cell->setMarginLeft((float)level * 32);
        deck.cell->init(last == std::string::npos ? deck.name : deck.name.substr(last + 2), !out(deck, excluded),
                        [decks, out, i, changed](bool on) {
                            std::vector<int64_t> now = settings::forestExcluded();
                            const Deck& deck         = (*decks)[i];
                            auto mine                = std::find(now.begin(), now.end(), deck.id);
                            if (on && mine == now.end())
                            {
                                // (in again only with the deck above it: it is left out with it)
                                deck.cell->setOn(false, false);
                                brls::Application::notify("ankinx/settings/forest_decks_parent"_i18n);
                                return;
                            }
                            if (on)
                                now.erase(mine);
                            else
                                now.push_back(deck.id);
                            settings::setForestExcluded(now);
                            for (const auto& other : *decks)
                                other.cell->setOn(!out(other, now), false);
                            changed();
                        });
        box->addView(deck.cell);
    }
    // (pushed with its cells in it, so the first one has the focus)
    auto* frame = new brls::AppletFrame(scroller);
    frame->setTitle("ankinx/settings/forest_decks"_i18n);
    app::hideStatus(frame);
    brls::Application::pushActivity(new brls::Activity(frame));
}

// How many card types are typed in hiragana (Settings › Study).
std::string hiraganaText()
{
    anki::json chosen = settings::get("kana_card_types");
    size_t count      = chosen.is_array() ? chosen.size() : 0;
    return count == 0 ? "hints/off"_i18n : brls::getStr("ankinx/settings/hiragana_count", std::to_string(count));
}

void showHiragana(brls::DetailCell* cell)
{
    auto theme = brls::Application::getTheme();
    cell->setDetailText(hiraganaText());
    // (Off in grey, as the switches show it)
    cell->setDetailTextColor(settings::get("kana_card_types").size() ? theme["brls/list/listItem_value_color"]
                                                                     : theme["brls/text_disabled"]);
}

// The card types whose typed answers are hiragana: each note type of the
// collection with a switch per card type. Note types that ask for typed
// answers come first, and those card types say so. `changed` runs after
// each change.
void openHiraganaCardTypes(std::function<void()> changed)
{
    anki::json notetypes;
    try
    {
        notetypes = anki::call("card_types")["notetypes"];
    }
    catch (const anki::Error& e)
    {
        brls::Application::notify(e.what());
        return;
    }
    brls::ScrollingFrame* scroller = nullptr;
    brls::Box* box                 = column(&scroller);
    auto* note                     = new brls::Label();
    note->setFontSize(16);
    note->setMarginBottom(12);
    note->setText("ankinx/settings/hiragana_note"_i18n);
    box->addView(note);
    auto typing = [](const anki::json& nt) {
        for (const auto& t : nt["templates"])
            if (t.value("typing", false))
                return true;
        return false;
    };
    for (bool typed : { true, false })
        for (const auto& nt : notetypes)
        {
            if (typing(nt) != typed)
                continue;
            box->addView(header(nt.value("name", "")));
            int64_t id = nt.value("id", (int64_t)0);
            for (const auto& t : nt["templates"])
            {
                int ord           = t.value("ord", 0);
                std::string title = t.value("name", "");
                if (t.value("typing", false))
                    title += "  ·  " + "ankinx/settings/hiragana_typed"_i18n;
                auto* cell = new brls::BooleanCell();
                cell->init(title, settings::kanaCardType(id, ord), [id, ord, changed](bool on) {
                    settings::setKanaCardType(id, ord, on);
                    changed();
                });
                box->addView(cell);
            }
        }
    // (pushed with its cells in it, so the first one has the focus)
    auto* frame = new brls::AppletFrame(scroller);
    frame->setTitle("ankinx/settings/hiragana"_i18n);
    app::hideStatus(frame);
    brls::Application::pushActivity(new brls::Activity(frame));
}

} // namespace

SettingsActivity::SettingsActivity() = default;

SettingsActivity::~SettingsActivity() { *alive = false; }

void SettingsActivity::onContentAvailable()
{
    frame->setTitle("ankinx/settings/title"_i18n);
    app::hideStatus(frame); // no + here: quit from the deck list
    tabs->addTab("ankinx/settings/tab_account"_i18n, [this] { return accountTab(); });
    tabs->addTab("ankinx/settings/tab_controls"_i18n, [this] { return controlsTab(); });
    tabs->addTab("ankinx/settings/tab_study"_i18n, [this] { return studyTab(); });
    tabs->addTab("ankinx/settings/tab_background"_i18n, [this] { return backgroundTab(); });
    tabs->addTab("ankinx/stats/title"_i18n, [this] { return statsTab(); });
    tabs->addTab("ankinx/settings/tab_collection"_i18n, [this] { return collectionTab(); });
    tabs->addTab("ankinx/settings/tab_about"_i18n, [this] { return aboutTab(); });
}

brls::View* SettingsActivity::accountTab()
{
    brls::ScrollingFrame* scroller;
    brls::Box* box = column(&scroller);
    // Each profile has its own collection and account: what follows is the
    // one in use's (its action comes after them, as it changes what they say).
    box->addView(header("ankinx/profiles/profile"_i18n));
    auto* profile = detail("ankinx/profiles/profile"_i18n, profileText());
    box->addView(profile);
    box->addView(header("ankinx/settings/ankiweb"_i18n));

    auto* account = detail("ankinx/settings/account"_i18n, accountText());
    account->registerClickAction([account, token = alive](brls::View*) {
        anki::json status;
        try
        {
            status = anki::call("status");
        }
        catch (const anki::Error&)
        {
            return true;
        }
        if (!status["username"].is_string())
        {
            sync_flow::login([account, token](bool) {
                if (*token)
                    account->setDetailText(accountText());
            });
            return true;
        }
        auto* dialog = new brls::Dialog("ankinx/decks/logged_in_as"_i18n + " " + accountText());
        dialog->addButton("hints/cancel"_i18n, [] {});
        dialog->addButton("ankinx/decks/logout"_i18n, [account, token] {
            sync_flow::logout();
            if (*token)
                account->setDetailText(accountText());
        });
        dialog->open();
        return true;
    });
    box->addView(account);

    // A self-hosted sync server instead of AnkiWeb (as Anki's preferences):
    // used at the next login, so changing it logs out.
    auto serverText = [] {
        anki::json server = settings::get("sync_server");
        return server.is_string() ? server.get<std::string>() : "ankinx/settings/ankiweb_default"_i18n;
    };
    auto* server = detail("ankinx/settings/sync_server"_i18n, serverText());
    server->registerClickAction([server, account, serverText, token = alive](brls::View*) {
        anki::json current = settings::get("sync_server");
        keyboard::text("ankinx/settings/sync_server_prompt"_i18n, current.is_string() ? current.get<std::string>() : "",
                       200, [server, account, serverText, token](const std::string& text) {
                           std::string url = text;
                           while (!url.empty() && url.back() == ' ')
                               url.pop_back();
                           if (!url.empty() && url.back() != '/')
                               url += '/'; // rslib joins "sync/..." onto it
                           anki::json before = settings::get("sync_server");
                           if (before.is_string() ? before.get<std::string>() == url : url.empty())
                               return;
                           settings::set("sync_server", url.empty() ? anki::json() : anki::json(url));
                           sync_flow::logout();
                           brls::Application::notify("ankinx/settings/sync_server_changed"_i18n);
                           if (!*token)
                               return;
                           server->setDetailText(serverText());
                           account->setDetailText(accountText());
                       });
        return true;
    });
    box->addView(server);

    profile->registerClickAction([profile, account, server, serverText, token = alive](brls::View*) {
        brls::Application::pushActivity(new ProfilesActivity([profile, account, server, serverText, token] {
            if (!*token)
                return;
            profile->setDetailText(profileText());
            account->setDetailText(accountText());
            server->setDetailText(serverText());
        }));
        return true;
    });

    auto* autoSync = new brls::BooleanCell();
    autoSync->init("ankinx/settings/auto_sync"_i18n, settings::autoSync(), [](bool on) { settings::setAutoSync(on); });
    box->addView(autoSync);

    auto* syncNow = detail("ankinx/settings/sync_now"_i18n, "");
    syncNow->registerClickAction([account, token = alive](brls::View*) {
        sync_flow::start([account, token] {
            if (*token)
                account->setDetailText(accountText());
        });
        return true;
    });
    box->addView(syncNow);
    return scroller;
}

brls::View* SettingsActivity::controlsTab()
{
    brls::ScrollingFrame* scroller;
    brls::Box* box = column(&scroller);
    box->addView(header("ankinx/controls/layout"_i18n));

    // Automatic says what it detected, e.g. "Automatic (One Joy-Con)".
    std::string detected = layoutName(controls::oneJoyConDetected() ? controls::Layout::OneJoyCon
                                                                    : controls::Layout::Standard);
    auto* layout = new brls::SelectorCell();
    layout->init("ankinx/controls/layout"_i18n,
                 { "ankinx/controls/layout_automatic"_i18n + " (" + detected + ")",
                   "ankinx/controls/layout_standard"_i18n, "ankinx/controls/layout_one_joycon"_i18n },
                 (int)controls::layoutChoice(), [this, token = alive](int selected) {
                     controls::setLayoutChoice((controls::LayoutChoice)selected);
                     // Rebuild after the selector's dropdown has closed.
                     brls::sync([this, token] {
                         if (*token)
                             fillBindings();
                     });
                 });
    box->addView(layout);

    box->addView(detail("ankinx/controls/detected"_i18n, controls::describeControllers()));

    auto* grip = detail("ankinx/controls/change_grip"_i18n, "");
    grip->registerClickAction([this, token = alive](brls::View*) {
        controls::showControllerSupport();
        if (*token)
            fillBindings(); // the layout in use may have changed
        return true;
    });
    box->addView(grip);

    // A new tab: new rows (the old ones went with the old tab).
    bindingsHeader = nullptr;
    bindingCells.clear();
    bindingsBox = new brls::Box(brls::Axis::COLUMN);
    box->addView(bindingsBox);
    fillBindings();
    return scroller;
}

void SettingsActivity::fillBindings()
{
    if (!bindingsBox)
        return;
    controls::Layout layout = controls::activeLayout();
    // Built once, then updated in place: rebuilding would delete the focused
    // row (and the reset row while its own action runs).
    if (bindingsHeader)
    {
        bindingsHeader->setTitle("ankinx/controls/buttons"_i18n + ": " + layoutName(layout));
        for (auto& [action, cell] : bindingCells)
            cell->setDetailText(controls::glyph(controls::binding(layout, action)));
        return;
    }
    bindingsHeader = header("ankinx/controls/buttons"_i18n + ": " + layoutName(layout));
    bindingsBox->addView(bindingsHeader);
    for (controls::Action action : controls::allActions())
    {
        auto* cell = detail(brls::getStr(controls::actionName(action)),
                            controls::glyph(controls::binding(layout, action)));
        cell->registerClickAction([this, action](brls::View*) {
            captureButton(action);
            return true;
        });
        bindingCells.emplace_back(action, cell);
        bindingsBox->addView(cell);
    }
    auto* reset = detail("ankinx/controls/reset"_i18n, "");
    reset->registerClickAction([this](brls::View*) {
        controls::resetBindings(controls::activeLayout());
        fillBindings();
        brls::Application::notify("ankinx/controls/reset_done"_i18n);
        return true;
    });
    bindingsBox->addView(reset);
}

// "Press a button for Again": the next bindable button pressed is taken;
// B cancels. A taken button swaps with this action's old one.
void SettingsActivity::captureButton(controls::Action action)
{
    controls::Layout layout = controls::activeLayout();
    std::string name        = brls::getStr(controls::actionName(action));

    auto* content = new brls::Box(brls::Axis::COLUMN);
    content->setPadding(40, 40, 40, 40);
    content->setFocusable(true);
    content->setHideHighlight(true);
    auto* label = new brls::Label();
    label->setText(brls::getStr("ankinx/controls/press_button", name));
    label->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    content->addView(label);

    auto* dialog = new brls::Dialog(content);
    for (brls::ControllerButton button : controls::bindableButtons())
        content->registerAction("", button, [this, dialog, layout, action, button, token = alive](brls::View*) {
            controls::Action swapped = controls::setBinding(layout, action, button);
            dialog->close([this, swapped, token] {
                if (!*token)
                    return;
                fillBindings();
                if (swapped != controls::Action::_Count)
                    brls::Application::notify(
                        brls::getStr("ankinx/controls/swapped", brls::getStr(controls::actionName(swapped))));
            });
            return true;
        }, true);
    dialog->setCancelable(true);
    dialog->open();
}

brls::View* SettingsActivity::studyTab()
{
    brls::ScrollingFrame* scroller;
    brls::Box* box = column(&scroller);
    box->addView(header("ankinx/settings/cards"_i18n));
    auto* scripts = new brls::BooleanCell();
    scripts->init("ankinx/settings/card_scripts"_i18n, settings::cardScripts(),
                  [](bool on) { settings::setCardScripts(on); });
    box->addView(scripts);
    // The whiteboard's Draw pill over the card (handheld), off by default.
    auto* drawButton = new brls::BooleanCell();
    drawButton->init("ankinx/settings/draw_button"_i18n, settings::get("draw_button") == true,
                     [](bool on) { settings::set("draw_button", on); });
    box->addView(drawButton);

    box->addView(header("ankinx/settings/answering"_i18n));
    auto* swipes = new brls::BooleanCell();
    swipes->init("ankinx/settings/swipe_answers"_i18n, settings::get("swipe_answers") == true,
                 [](bool on) { settings::set("swipe_answers", on); });
    box->addView(swipes);
    static const char* ZONES[] = { "off", "sides", "four" };
    anki::json zones = settings::get("tap_zones");
    auto* tapZones   = new brls::SelectorCell();
    tapZones->init("ankinx/settings/tap_zones"_i18n,
                   { "ankinx/settings/tap_zones_off"_i18n, "ankinx/settings/tap_zones_sides"_i18n,
                     "ankinx/settings/tap_zones_four"_i18n },
                   zones == "sides" ? 1 : zones == "four" ? 2 : 0, [](int index) {
                       if (index >= 0 && index < 3)
                           settings::set("tap_zones", ZONES[index]);
                   });
    greyFirstChoice(tapZones);
    box->addView(tapZones);
    auto* rumble = new brls::BooleanCell();
    rumble->init("ankinx/settings/rumble"_i18n, settings::get("rumble") == true,
                 [](bool on) { settings::set("rumble", on); });
    box->addView(rumble);
    // RWKV-Instant: offer the preset's faster options when the next card is
    // slow (reviewer, util/rwkv_speed); off after "Don't ask again".
    auto* rwkvSpeed = new brls::BooleanCell();
    rwkvSpeed->init("ankinx/settings/rwkv_speed_offer"_i18n, settings::get("rwkv_speed_offer") != false,
                    [](bool on) { settings::set("rwkv_speed_offer", on); });
    box->addView(rwkvSpeed);
    // A keyboard under the thumbs for type-answer cards (view/thumb_keyboard).
    static const char* KEYBOARDS[] = { "system", "split", "thumb_right", "thumb_left" };
    anki::json keyboardChoice = settings::get("typing_keyboard");
    int keyboardIndex         = 0;
    for (int i = 1; i < 4; i++)
        if (keyboardChoice == KEYBOARDS[i])
            keyboardIndex = i;
    auto* keyboard = new brls::SelectorCell();
    keyboard->init("ankinx/settings/typing_keyboard"_i18n,
                   { "ankinx/settings/typing_keyboard_system"_i18n, "ankinx/settings/typing_keyboard_split"_i18n,
                     "ankinx/settings/typing_keyboard_right"_i18n, "ankinx/settings/typing_keyboard_left"_i18n },
                   keyboardIndex, [](int index) {
                       if (index >= 0 && index < 4)
                           settings::set("typing_keyboard", KEYBOARDS[index]);
                   });
    box->addView(keyboard);
    auto* keyboardNote = new brls::Label();
    keyboardNote->setFontSize(16);
    keyboardNote->setMarginTop(8);
    keyboardNote->setMarginLeft(16);
    keyboardNote->setTextColor(brls::Application::getTheme()["brls/header/subtitle"]);
    keyboardNote->setText("ankinx/settings/typing_keyboard_note"_i18n);
    box->addView(keyboardNote);
    // Card types typed in hiragana (romaji converted as it is typed).
    auto* hiragana = new brls::DetailCell();
    hiragana->setText("ankinx/settings/hiragana"_i18n);
    showHiragana(hiragana);
    hiragana->registerClickAction([hiragana](brls::View*) {
        openHiraganaCardTypes([hiragana] { showHiragana(hiragana); });
        return true;
    });
    box->addView(hiragana);

    // Docked: card text a size up by default, for reading from the couch.
    box->addView(header("ankinx/settings/tv"_i18n));
    static const float SCALES[] = { 1.0f, 1.25f, 1.5f };
    float scale  = settings::tvCardScale();
    int selected = scale < 1.1f ? 0 : scale < 1.4f ? 1 : 2;
    auto* tv     = new brls::SelectorCell();
    tv->init("ankinx/settings/tv_card_size"_i18n,
             { "ankinx/settings/tv_same"_i18n, "ankinx/settings/tv_larger"_i18n, "ankinx/settings/tv_largest"_i18n },
             selected, [](int index) {
                 if (index >= 0 && index < 3)
                     settings::set("tv_card_scale", SCALES[index]);
             });
    box->addView(tv);
    return scroller;
}

// What is behind the deck list: Memory Forest, off or in one of its sceneries
// (by their names in the add-on, which are English).
brls::View* SettingsActivity::backgroundTab()
{
    brls::ScrollingFrame* scroller;
    brls::Box* box = column(&scroller);
    box->addView(header("ankinx/settings/forest_header"_i18n));
    // Off, Surprise me daily, then the sceneries there are today (a
    // holiday's only in its week)
    static std::vector<std::string> keys;
    keys = { "", forest::DAILY };
    std::vector<std::string> names = { "ankinx/settings/forest_off"_i18n, "ankinx/settings/forest_daily"_i18n };
    for (const forest::Scenery* s : forest::available(forest::Date::today()))
    {
        keys.push_back(s->key);
        names.push_back(s->label);
    }
    auto at          = std::find(keys.begin(), keys.end(), settings::forest());
    auto* forestCell = new brls::SelectorCell();
    forestCell->init("ankinx/settings/forest"_i18n, names, at == keys.end() ? 0 : (int)(at - keys.begin()),
                     [](int index) {
                         if (index >= 0 && index < (int)keys.size())
                             settings::setForest(keys[index]);
                     });
    greyFirstChoice(forestCell);
    box->addView(forestCell);

    // Nature: what missing days cost the forest, and a line on each, with its
    // numbers as Customize has them (settings/forest_tab.nature_note)
    std::string nature = settings::forestNature();
    int level          = nature == "wild" ? 1 : nature == "merciless" ? 2 : 0;
    auto* natureNote   = new brls::Label();
    natureNote->setFontSize(16);
    natureNote->setMarginTop(8);
    natureNote->setMarginLeft(16);
    natureNote->setTextColor(brls::Application::getTheme()["brls/header/subtitle"]);
    natureNote->setText(natureNoteOf(level));
    // Customize (Memory Forest's page behind "Customize <level> ›"): under it
    auto* custom     = new brls::Box(brls::Axis::COLUMN);
    auto* natureCell = new brls::SelectorCell();
    natureCell->init("ankinx/settings/nature"_i18n,
                     { "ankinx/settings/nature_peaceful"_i18n, "ankinx/settings/nature_wild"_i18n,
                       "ankinx/settings/nature_merciless"_i18n },
                     level, [natureNote, custom](int index) {
                         if (index < 0 || index > 2)
                             return;
                         settings::set("forest_nature", NATURE_LEVELS[index]);
                         natureNote->setText(natureNoteOf(index));
                         fillNatureCustom(custom, natureNote, index);
                     });
    box->addView(natureCell);
    box->addView(natureNote);
    box->addView(custom);
    fillNatureCustom(custom, natureNote, level);

    // Live weather: the real sky over your city, and the time of day by the
    // clock; the scenery's own without a city
    box->addView(header("ankinx/settings/weather_header"_i18n));
    auto cityText = [] {
        std::string c = settings::forestCity();
        return c.empty() ? "ankinx/settings/weather_off"_i18n : c;
    };
    auto* city = detail("ankinx/settings/weather_city"_i18n, cityText());
    city->registerClickAction([city, cityText, token = alive](brls::View*) {
        keyboard::text("ankinx/settings/weather_prompt"_i18n, settings::forestCity(), 80,
                       [city, cityText, token](const std::string& text) {
                           if (!*token)
                               return;
                           size_t a = text.find_first_not_of(' '), b = text.find_last_not_of(' ');
                           settings::set("forest_city", a == std::string::npos ? "" : text.substr(a, b - a + 1));
                           city->setDetailText(cityText());
                           showOff(city, settings::forestCity().empty());
                       });
        return true;
    });
    showOff(city, settings::forestCity().empty());
    box->addView(city);
    auto* weatherNote = new brls::Label();
    weatherNote->setFontSize(16);
    weatherNote->setMarginTop(8);
    weatherNote->setMarginLeft(16);
    weatherNote->setTextColor(brls::Application::getTheme()["brls/header/subtitle"]);
    weatherNote->setText("ankinx/settings/weather_note"_i18n);
    box->addView(weatherNote);

    // What counts (Memory Forest's Decks tab): the decks, the day it starts, suspended cards
    box->addView(header("ankinx/settings/forest_counts"_i18n));
    auto decksText = [] {
        size_t out = settings::forestExcluded().size();
        return out ? brls::getStr("ankinx/settings/forest_decks_out", std::to_string(out))
                   : "ankinx/settings/forest_decks_all"_i18n;
    };
    auto* decks = detail("ankinx/settings/forest_decks"_i18n, decksText());
    decks->registerClickAction([decks, decksText, token = alive](brls::View*) {
        openForestDecks([decks, decksText, token] {
            if (*token)
                decks->setDetailText(decksText());
        });
        return true;
    });
    box->addView(decks);
    auto startText = [] {
        std::string start = settings::forestStart();
        return start.empty() ? "ankinx/settings/forest_start_first"_i18n : start;
    };
    auto* start = detail("ankinx/settings/forest_start"_i18n, startText());
    start->registerClickAction([start, startText, token = alive](brls::View*) {
        keyboard::text("ankinx/settings/forest_start_prompt"_i18n, settings::forestStart(), 10,
                       [start, startText, token](const std::string& text) {
                           if (!*token)
                               return;
                           // a day as YYYY-MM-DD, or nothing for your first day of study
                           int y = 0, m = 0, d = 0;
                           char rest = 0;
                           bool none = text.find_first_not_of(' ') == std::string::npos;
                           bool day  = std::sscanf(text.c_str(), " %4d-%2d-%2d %c", &y, &m, &d, &rest) == 3 &&
                                      forest::Date::fromOrdinal(forest::Date { y, m, d }.ordinal()) == forest::Date { y, m, d };
                           if (!none && !day)
                           {
                               brls::Application::notify("ankinx/settings/forest_start_bad"_i18n);
                               return;
                           }
                           settings::set("forest_start", none ? "" : forest::Date { y, m, d }.iso());
                           start->setDetailText(startText());
                       });
        return true;
    });
    box->addView(start);
    auto* keepEarlier = new brls::BooleanCell();
    keepEarlier->init("ankinx/settings/forest_keep_earlier"_i18n, settings::forestKeepEarlier(),
                      [](bool on) { settings::set("forest_keep_earlier", on); });
    box->addView(keepEarlier);
    auto* keepSuspended = new brls::BooleanCell();
    keepSuspended->init("ankinx/settings/forest_keep_suspended"_i18n, settings::forestKeepSuspended(),
                        [](bool on) { settings::set("forest_keep_suspended", on); });
    box->addView(keepSuspended);
    auto* countsNote = new brls::Label();
    countsNote->setFontSize(16);
    countsNote->setMarginTop(8);
    countsNote->setMarginLeft(16);
    countsNote->setTextColor(brls::Application::getTheme()["brls/header/subtitle"]);
    countsNote->setText("ankinx/settings/forest_counts_note"_i18n);
    box->addView(countsNote);

    auto* note = new brls::Label();
    note->setFontSize(16);
    note->setMarginTop(24);
    note->setTextColor(brls::Application::getTheme()["brls/text"]);
    note->setText("ankinx/settings/forest_note"_i18n);
    box->addView(note);
    return scroller;
}

// Statistics for the whole collection (each deck's are on its overview, R).
brls::View* SettingsActivity::statsTab()
{
    brls::ScrollingFrame* scroller;
    brls::Box* box = column(&scroller);
    box->addView(header("ankinx/stats/title"_i18n));
    auto* all = detail("ankinx/stats/all_decks"_i18n, "");
    all->registerClickAction([](brls::View*) {
        brls::Application::pushActivity(new StatsActivity(0, "ankinx/stats/all_decks"_i18n));
        return true;
    });
    box->addView(all);
    auto* note = new brls::Label();
    note->setText("ankinx/stats/deck_hint"_i18n);
    note->setFontSize(16);
    note->setMarginTop(8);
    note->setMarginLeft(16);
    box->addView(note);
    return scroller;
}

// Check Database and backups, as in Anki's Tools menu and AnkiDroid's
// Advanced settings.
brls::View* SettingsActivity::collectionTab()
{
    brls::ScrollingFrame* scroller;
    brls::Box* box = column(&scroller);
    box->addView(header("ankinx/settings/maintenance"_i18n));

    auto* check = detail("ankinx/settings/check_database"_i18n, "");
    check->registerClickAction([](brls::View*) {
        sync_flow::blocking(
            "ankinx/settings/checking"_i18n, [] { return anki::call("check_database"); },
            [](const anki::json* result, const anki::Error* error) {
                sync_flow::showMessage(error ? std::string(error->what()) : result->value("message", ""));
            });
        return true;
    });
    box->addView(check);

    box->addView(header("ankinx/settings/backups"_i18n));
    auto countText = [] {
        try
        {
            size_t n = anki::call("list_backups")["backups"].size();
            if (n == 0)
                return "ankinx/settings/no_backups"_i18n;
            return brls::getStr(n == 1 ? "ankinx/settings/backup_count_one" : "ankinx/settings/backup_count",
                                std::to_string(n));
        }
        catch (const anki::Error&)
        {
            return std::string();
        }
    };
    auto* restore = detail("ankinx/settings/restore"_i18n, countText());

    auto* backupNow = detail("ankinx/settings/backup_now"_i18n, "");
    backupNow->registerClickAction([restore, countText, token = alive](brls::View*) {
        sync_flow::blocking(
            "ankinx/settings/backing_up"_i18n, [] { return anki::call("backup_now"); },
            [restore, countText, token](const anki::json*, const anki::Error* error) {
                if (error)
                    return sync_flow::showMessage(error->what());
                brls::Application::notify("ankinx/settings/backup_done"_i18n);
                if (*token)
                    restore->setDetailText(countText());
            });
        return true;
    });
    box->addView(backupNow);

    // Pick a backup (newest first), confirm, then replace the collection.
    restore->registerClickAction([](brls::View*) {
        anki::json backups;
        try
        {
            backups = anki::call("list_backups")["backups"];
        }
        catch (const anki::Error& e)
        {
            sync_flow::showMessage(e.what());
            return true;
        }
        if (backups.empty())
        {
            brls::Application::notify("ankinx/settings/no_backups"_i18n);
            return true;
        }
        std::vector<std::string> labels;
        for (const auto& b : backups)
            labels.push_back(b.value("label", ""));
        auto* dropdown = new brls::Dropdown("ankinx/settings/restore"_i18n, labels, [backups](int index) {
            if (index < 0 || index >= (int)backups.size())
                return;
            std::string name  = backups[index].value("name", "");
            std::string label = backups[index].value("label", "");
            // After the menu has closed.
            brls::sync([name, label] {
                auto* dialog = new brls::Dialog(brls::getStr("ankinx/settings/restore_confirm", label));
                dialog->addButton("hints/cancel"_i18n, [] {});
                dialog->addButton("ankinx/settings/restore_button"_i18n, [name] {
                    sync_flow::blocking(
                        "ankinx/settings/restoring"_i18n,
                        [name] { return anki::call("restore_backup", { { "name", name } }); },
                        [](const anki::json*, const anki::Error* error) {
                            if (error)
                                sync_flow::showMessage(error->what());
                            else
                                sync_flow::showMessage("ankinx/settings/restored"_i18n);
                        });
                });
                dialog->open();
            });
        }, -1); // (a backup to choose, none current: none ticked)
        brls::Application::pushActivity(new brls::Activity(app::withoutStatus(dropdown)));
        return true;
    });
    box->addView(restore);

    auto* note = new brls::Label();
    note->setFontSize(16);
    note->setMarginTop(16);
    note->setTextColor(brls::Application::getTheme()["brls/text"]);
    note->setText(brls::getStr("ankinx/settings/backups_note", profileText("profile_dir") + "/backups"));
    box->addView(note);
    return scroller;
}

brls::View* SettingsActivity::aboutTab()
{
    brls::ScrollingFrame* scroller;
    brls::Box* box = column(&scroller);
    box->addView(header("AnkiNX"));

    // The language (also of Anki's own messages): the console's, or one of
    // the translations. borealis reads it at start, so it applies after a restart.
    static const char* CODES[] = { "", "en-US", "pt-BR", "es", "ja", "zh-Hans" };
    const int count            = (int)(sizeof CODES / sizeof CODES[0]);
    std::vector<std::string> names = { "ankinx/settings/language_auto"_i18n, "English", "Português (Brasil)", "Español",
                                       "日本語", "简体中文" };
    anki::json chosen = settings::get("language");
    int selected      = 0;
    for (int i = 1; i < count; i++)
        if (chosen.is_string() && chosen.get<std::string>() == CODES[i])
            selected = i;
    auto* language = new brls::SelectorCell();
    language->init("ankinx/settings/language"_i18n, names, selected, [count](int index) {
        if (index < 0 || index >= count)
            return;
        settings::set("language", index ? anki::json(CODES[index]) : anki::json());
        brls::Application::notify("ankinx/settings/language_restart"_i18n);
    });
    box->addView(language);

    // Light or dark: the console's, or always one of them. Applied at start
    // (views keep the colours they were made with), so after a restart.
    static const char* THEMES[] = { "system", "light", "dark" };
    std::string theme = settings::theme();
    auto* themeCell   = new brls::SelectorCell();
    themeCell->init("ankinx/settings/theme"_i18n,
                    { "ankinx/settings/theme_system"_i18n, "ankinx/settings/theme_light"_i18n,
                      "ankinx/settings/theme_dark"_i18n },
                    theme == "light" ? 1 : theme == "dark" ? 2 : 0, [](int index) {
                        if (index < 0 || index >= 3)
                            return;
                        settings::setTheme(THEMES[index]);
                        if (settings::themeChangePending())
                            brls::Application::notify("ankinx/settings/theme_restart"_i18n);
                    });
    box->addView(themeCell);

    box->addView(detail("ankinx/settings/version"_i18n, ANKINX_VERSION));

    // Updates from GitHub releases: what the last check found (or the
    // download); A checks now (or offers the newer version).
    auto updateText = [] { return update::statusText(); };
    auto* updates   = detail("ankinx/update/title"_i18n, updateText());
    updates->registerClickAction([updates, updateText, token = alive](brls::View*) {
        if (update::info().newer)
            update::offer();
        else
            update::checkNow([updates, updateText, token] {
                if (*token)
                    updates->setDetailText(updateText());
            });
        return true;
    });
    box->addView(updates);
    auto* autoCheck = new brls::BooleanCell();
    autoCheck->init("ankinx/update/auto_check"_i18n, settings::get("check_updates") != false,
                    [](bool on) { settings::set("check_updates", on); });
    box->addView(autoCheck);
    auto* autoInstall = new brls::BooleanCell();
    autoInstall->init("ankinx/update/auto_install"_i18n, update::automatic(), [updates, updateText](bool on) {
        update::setAutomatic(on);
        updates->setDetailText(updateText());
    });
    box->addView(autoInstall);

    box->addView(detail("ankinx/settings/backend"_i18n, std::string("Anki ") + anki_buildhash()));
    box->addView(detail("ankinx/settings/data_folder"_i18n, profileText("profile_dir")));
    box->addView(detail("ankinx/settings/licence"_i18n, "AGPL-3.0-or-later"));
    box->addView(detail("ankinx/settings/source"_i18n, "github.com/lukasheber/AnkiNX"));
    return scroller;
}
