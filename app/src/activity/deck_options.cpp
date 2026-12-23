#include "activity/deck_options.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <utility>

#include "app.hpp"
#include "util/keyboard.hpp"
#include "util/settings.hpp"
#include "util/sync_flow.hpp"
#include "view/help_window.hpp"
#include "view/number_input.hpp"
#include "view/steps_input.hpp"

using namespace brls::literals;

namespace
{

std::string t(const std::string& key) { return brls::getStr("ankinx/options/" + key); }

// The sections on the left, as in Settings, and the rows of one of them. The
// sidebar is narrower than Settings', and its items lower: all the sections
// show without scrolling.
constexpr float SIDEBAR_W   = 360;
constexpr float SIDEBAR_PAD = 40;
constexpr float SECTION_H   = 54;
constexpr float SIDE        = 40;
constexpr float COLUMN_W    = 1280 - SIDEBAR_W - 2 * SIDE;
// The longest a row's value gets before its name does.
constexpr float VALUE_W = 430;
// The fork's slider for a weekday: 0 to 100% in 25% steps.
constexpr int EASY_STEPS = 4;

brls::Header* header(const std::string& title)
{
    auto* h = new brls::Header();
    h->setTitle(title);
    return h;
}

// 2.5 -> "2.50", 20 -> "20".
std::string formatValue(const anki::json& value, bool decimal)
{
    if (!value.is_number())
        return value.is_string() ? value.get<std::string>() : "";
    char buf[32];
    if (decimal)
        std::snprintf(buf, sizeof buf, "%.2f", value.get<double>());
    else
        std::snprintf(buf, sizeof buf, "%lld", (long long)value.get<double>());
    return buf;
}

// Follow RWKV's load after a model change until it ends, whichever screen is
// up by then: asking for its status is what ends the CPU boost (and logs that
// it is ready), and only the deck list asked, so the boost stayed on until
// one went back there.
void followRwkvLoad()
{
    static bool following = false; // (main thread only)
    if (std::exchange(following, true))
        return;
    static std::function<void()> poll = [] {
        brls::delay(1000, [] {
            brls::async([] {
                bool loading = false;
                try
                {
                    loading = anki::call("rwkv_status").value("state", "") == "loading";
                }
                catch (const anki::Error& e)
                {
                    brls::Logger::warning("RWKV: status: {}", e.what());
                }
                brls::sync([loading] {
                    if (loading)
                        poll();
                    else
                        following = false;
                });
            });
        });
    };
    poll();
}

// Each number's limits (the backend's: set_deck_option in api.rs), and the
// steps of its window.
NumberSpec numberSpec(const std::string& key, bool decimal)
{
    static const std::map<std::string, NumberSpec> specs = {
        { "new_per_day", { 0, 9999, 1, 10 } },
        { "reviews_per_day", { 0, 9999, 10, 50 } },
        { "graduating_interval_good", { 1, 36500, 1, 5 } },
        { "graduating_interval_easy", { 1, 36500, 1, 5 } },
        { "minimum_lapse_interval", { 1, 36500, 1, 5 } },
        { "leech_threshold", { 1, 9999, 1, 5 } },
        { "desired_retention", { 0.7, 0.99, 0.01, 0.05, 2 } },
        { "cap_answer_time_to_secs", { 1, 7200, 5, 30 } },
        { "seconds_to_show_question", { 0, 9999, 0.5, 5, 2 } },
        { "seconds_to_show_answer", { 0, 9999, 0.5, 5, 2 } },
        { "maximum_review_interval", { 1, 36500, 10, 365 } },
        { "starting_ease", { 1.31, 5, 0.05, 0.5, 2 } },
        { "easy_bonus", { 1, 5, 0.05, 0.5, 2 } },
        { "interval_modifier", { 0.5, 2, 0.05, 0.25, 2 } },
        { "hard_interval", { 0.5, 1.3, 0.05, 0.1, 2 } },
        { "new_interval", { 0, 1, 0.05, 0.25, 2 } },
        { "rwkv_minimum_reviews_per_day", { 0, 9999, 10, 50 } },
        { "rwkv_min_intervening_reviews", { 0, 10000, 1, 5 } },
        { "rwkv_min_elapsed_secs", { 0, 86400, 5, 60 } },
        { "rwkv_refresh_interval", { 1, 10000, 1, 5 } },
        // (the collection's review fuzz: easy_days.rs; its factors in percent)
        { "review_fuzz_base", { 0, 10, 0.1, 1, 1 } },
        { "review_fuzz_factor_short", { 0, 100, 1, 5 } },
        { "review_fuzz_factor_mid", { 0, 100, 1, 5 } },
        { "review_fuzz_factor_long", { 0, 100, 1, 5 } },
    };
    auto known = specs.find(key);
    return known != specs.end() ? known->second : NumberSpec { 0, 9999, 1, 10, decimal ? 2 : 0 };
}

// A dialog whose button doesn't close it (borealis' buttons do): it stays
// until its owner closes it, so only one place ever does.
class StayingDialog : public brls::Dialog
{
  public:
    StayingDialog(brls::Box* content, const std::string& button, std::function<void()> onPress)
        : brls::Dialog(content)
    {
        setCancelable(false);
        addButton(button, [] {});
        button1->registerClickAction([onPress](brls::View*) {
            onPress();
            return true;
        });
    }
};

// An optimization's progress dialog.
struct OptimizeRun
{
    StayingDialog* dialog = nullptr;
    brls::Label* label    = nullptr;
    bool cancelling       = false;
};

// Text styled as borealis' text dialogs; `label` gets the label, to update.
brls::Box* dialogText(const std::string& text, brls::Label** label)
{
    brls::Style style = brls::Application::getStyle();
    auto* textLabel   = new brls::Label();
    textLabel->setText(text);
    textLabel->setFontSize(style["brls/dialog/fontSize"]);
    textLabel->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    textLabel->setSingleLine(false);
    auto* box = new brls::Box();
    box->addView(textLabel);
    box->setAlignItems(brls::AlignItems::CENTER);
    box->setJustifyContent(brls::JustifyContent::CENTER);
    box->setPadding(style["brls/dialog/paddingTopBottom"], style["brls/dialog/paddingLeftRight"],
                    style["brls/dialog/paddingTopBottom"], style["brls/dialog/paddingLeftRight"]);
    *label = textLabel;
    return box;
}

// Follow the optimization until it ends, then close the dialog and pass on
// its result (on the UI thread).
void watchOptimize(std::shared_ptr<OptimizeRun> run, std::function<void(const anki::json&)> done)
{
    brls::delay(500, [run, done] {
        anki::json status;
        try
        {
            status = anki::call("optimize_status");
        }
        catch (const anki::Error& e)
        {
            status = { { "active", false }, { "result", { { "outcome", "error" }, { "message", e.what() } } } };
        }
        if (status.value("active", false))
        {
            if (!run->cancelling)
            {
                std::string progress = status.value("progress", "");
                run->label->setText(progress.empty() ? t("optimizing") : t("optimizing") + "\n\n" + progress);
            }
            watchOptimize(run, done);
            return;
        }
        brls::Application::getPlatform()->disableScreenDimming(false, "optimize", "AnkiNX");
        anki::json result = status["result"].is_object() ? status["result"] : anki::json::object();
        run->dialog->close([done, result] { done(result); });
    });
}

} // namespace

DeckOptionsActivity::DeckOptionsActivity(int64_t deckId, std::string deckName)
    : deckId(deckId)
    , deckName(std::move(deckName))
{
}

DeckOptionsActivity::~DeckOptionsActivity() { *alive = false; }

brls::View* DeckOptionsActivity::createContentView()
{
    sidebar = new brls::Sidebar();
    sidebar->setWidth(SIDEBAR_W);
    if (auto* items = dynamic_cast<brls::Box*>(sidebar->getChildren()[0]))
        items->setPadding(16, 24, 16, SIDEBAR_PAD);
    panes = new brls::Box(brls::Axis::ROW);
    panes->setGrow(1.0f);
    panes->addView(sidebar);
    frame = new brls::AppletFrame(panes);
    // (a subdeck by its own name: the whole path can be long)
    size_t parent = deckName.rfind("::");
    std::string name = parent == std::string::npos ? deckName : deckName.substr(parent + 2);
    frame->setTitle(name.empty() ? t("title") : t("title") + " · " + name);
    // The preset in use, whichever section shows: what changes here is its.
    presetLabel = new brls::Label();
    presetLabel->setFontSize(20);
    presetLabel->setSingleLine(true);
    presetLabel->setMaxWidth(520);
    // (on the title's line)
    presetLabel->setMarginTop(brls::Application::getStyle()["brls/applet_frame/header_title_top_offset"]);
    if (auto* header = dynamic_cast<brls::Box*>(frame->getView("brls/applet_frame/header")))
    {
        header->setAlignItems(brls::AlignItems::CENTER);
        header->addView(presetLabel);
    }
    if (auto* title = dynamic_cast<brls::Label*>(frame->getView("brls/applet_frame/title_label")))
    {
        title->setSingleLine(true);
        title->setMaxWidth(580);
    }
    return frame;
}

void DeckOptionsActivity::onContentAvailable()
{
    app::hideStatus(frame);
    load();
}

// Start a section: the rows added to `list` from here on are its.
void DeckOptionsActivity::section(const std::string& title)
{
    auto* page = this->page();
    // B: from the rows to the sections, as in Settings (by touch, out).
    page->registerAction("hints/back"_i18n, brls::BUTTON_B, [this](brls::View*) {
        if (brls::Application::getInputType() == brls::InputType::TOUCH)
            brls::Application::popActivity();
        else
            brls::Application::giveFocus(sidebar->getItem(shown));
        return true;
    }, false, false, brls::SOUND_BACK);
    panes->addView(page);
    int index = (int)sections.size();
    sections.push_back(page);
    sidebar->addItem(title, [this, index](brls::View*) { showSection(index); });
    sidebar->getItem(index)->setHeight(SECTION_H);
    // (left from More RWKV options: back to the section it is part of)
    sidebar->getItem(index)->getFocusEvent()->subscribe([this](brls::View*) {
        if (morePage && morePage->getVisibility() == brls::Visibility::VISIBLE)
            showSection(shown);
    });
}

// A hidden page: the rows added to `list` from here on are its.
brls::ScrollingFrame* DeckOptionsActivity::page()
{
    list = new brls::Box(brls::Axis::COLUMN);
    list->setPadding(20, SIDE, 30, SIDE);
    auto* page = new brls::ScrollingFrame();
    page->setContentView(list);
    page->setGrow(1.0f);
    page->setVisibility(brls::Visibility::GONE);
    return page;
}

void DeckOptionsActivity::openMore()
{
    sections[shown]->setVisibility(brls::Visibility::GONE);
    morePage->setVisibility(brls::Visibility::VISIBLE);
    brls::Application::giveFocus(morePage);
}

// Its rows are all built once and stay (a change updates them in place):
// only one section's show.
void DeckOptionsActivity::showSection(int index)
{
    shown = index;
    if (morePage)
        morePage->setVisibility(brls::Visibility::GONE);
    for (int i = 0; i < (int)sections.size(); i++)
        sections[i]->setVisibility(i == index ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
}

void DeckOptionsActivity::load()
{
    brls::async([this, token = alive, id = deckId] {
        try
        {
            anki::json options = anki::call("deck_options", { { "deck_id", id } });
            brls::sync([this, token, options] {
                if (!*token)
                    return;
                if (built)
                    refresh(options);
                else
                    fill(options);
            });
        }
        catch (const anki::Error& e)
        {
            std::string text = e.what();
            brls::sync([token, text] {
                if (*token)
                    brls::Application::notify(text);
            });
        }
    });
}

void DeckOptionsActivity::fill(const anki::json& options)
{
    values           = options["values"];
    fsrs             = options.value("fsrs", false);
    labels           = options["labels"];
    helps            = options["help"];
    helps["autoplay"] = t("autoplay_help"); // (worded the other way round here)
    orderChoicesJson = options["choices"];
    built            = true;

    // The deck's preset, chosen among all as with the desktop's selector,
    // and its menu (add, clone, rename, remove, save to all subdecks). A
    // shared one changes other decks too.
    section(t("preset_short"));
    presetCell = new brls::SelectorCell();
    presetCell->init(t("preset"), { "" }, 0, [this](int index) {
        if (index >= 0 && index < (int)presetIds.size() && presetIds[index] != presetId)
            apply({ { "preset", { { "select", presetIds[index] } } } });
    });
    list->addView(presetCell);
    auto* presetMenu = new brls::DetailCell();
    presetMenu->setText(t("preset_menu"));
    presetMenu->registerClickAction([this](brls::View*) {
        presetActions();
        return true;
    });
    list->addView(presetMenu);
    sharedNote = new brls::Label();
    sharedNote->setFontSize(16);
    sharedNote->setMarginLeft(16);
    sharedNote->setMarginBottom(8);
    // (under Manage presets: clear of its highlight border)
    sharedNote->setMarginTop(10);
    sharedNote->setTextColor(brls::Application::getTheme()["brls/header/subtitle"]);
    list->addView(sharedNote);
    showPresets(options);

    // Before the sections whose rows depend on it.
    fillScheduler(options);

    section(t("daily_limits"));
    limit(t("new_per_day"), "new_per_day");
    limit(t("reviews_per_day"), "reviews_per_day");
    fillRwkvLimits();
    toggle(label("include_suspended", "Include suspended cards in the learnable pool"), "include_suspended");
    orderChoice("suspended_order");
    toggle(label("same_day_reviews_ignore_limit", "Same-day reviews ignore review limit"), "same_day_reviews_ignore_limit");
    // (collection-wide, both)
    for (const char* key : { "new_cards_ignore_review_limit", "apply_all_parent_limits" })
        collectionToggle(label(key, key), key, options.value(key, false));

    // New cards and Lapses on one page: the steps of both, of which few are
    // left with FSRS.
    section(t("learning"));
    list->addView(header(t("new_cards")));
    steps(t("learn_steps"), "learn_steps");
    // (SM-2's, as on the desktop: with FSRS a note stands for them, as the
    // switch that hides them is in another section)
    number(t("graduating_interval"), "graduating_interval_good", false);
    sm2Rows.push_back(list->getChildren().back());
    number(t("easy_interval"), "graduating_interval_easy", false);
    sm2Rows.push_back(list->getChildren().back());
    unusedNote({ t("graduating_interval"), t("easy_interval") });

    list->addView(header(t("lapses")));
    steps(t("relearn_steps"), "relearn_steps");
    // As the desktop's Lapses: the fork's two collection-wide same-day
    // switches under the relearning steps (with FSRS or RWKV-Instant, and with
    // FSRS), SM-2's minimum interval without FSRS.
    sameDayRows.push_back(collectionToggle(t("fsrs_short_term_with_steps"), "fsrs_short_term_with_steps",
                                           options.value("fsrs_short_term_with_steps", false)));
    fsrsOnRows.push_back(collectionToggle(t("fsrs_skip_learning_queues"), "fsrs_skip_learning_queues",
                                          options.value("fsrs_skip_learning_queues", false)));
    number(t("minimum_interval"), "minimum_lapse_interval", false);
    sm2Rows.push_back(list->getChildren().back());
    number(t("leech_threshold"), "leech_threshold", false);
    choice(t("leech_action"), "leech_action", { "suspend", "tag" }, { t("leech_suspend"), t("leech_tag") });
    unusedNote({ t("minimum_interval") });

    fillDisplayOrder(options);
    fillEasyDays(options);

    // What the desktop's fork groups as Study behavior: four short sections.
    section(t("study_behavior"));
    list->addView(header(t("burying")));
    toggle(t("bury_new"), "bury_new");
    toggle(t("bury_reviews"), "bury_reviews");
    toggle(t("bury_interday"), "bury_interday_learning");

    list->addView(header(t("audio")));
    // (the desktop's "Don't play audio automatically", the other way round:
    // on is what it does)
    inverted.insert("disable_autoplay");
    toggle(t("autoplay"), "disable_autoplay", "autoplay");
    toggle(t("skip_question_audio"), "skip_question_when_replaying_answer");

    list->addView(header(t("timer")));
    toggle(t("show_timer"), "show_timer");
    toggle(t("stop_timer"), "stop_timer_on_answer");
    number(t("cap_answer_time"), "cap_answer_time_to_secs", false);

    list->addView(header(t("auto_advance")));
    number(t("question_secs"), "seconds_to_show_question", true);
    number(t("answer_secs"), "seconds_to_show_answer", true);
    toggle(t("wait_for_audio"), "wait_for_audio");
    choice(t("question_action"), "question_action", { "show_answer", "reminder" },
           { t("qa_show_answer"), t("qa_reminder") });
    choice(t("answer_action"), "answer_action", { "bury", "again", "good", "hard", "reminder" },
           { t("aa_bury"), t("aa_again"), t("aa_good"), t("aa_hard"), t("aa_reminder") });

    section(t("advanced"));
    number(t("maximum_interval"), "maximum_review_interval", false);
    // FSRS's same-day minimum interval, in Advanced as on the desktop.
    steps(label("fsrs_minimum_interval", t("fsrs_minimum_interval")), "fsrs_minimum_interval", true);
    fsrsOnRows.push_back(list->getChildren().back());
    // Custom scheduling: JavaScript for every deck, written in Anki desktop
    // (AnkiNX runs it when studying); here whether there is some, and a way
    // to delete it, as the reset button in Anki's deck options. FSRS leaves
    // it alone, as in Anki.
    customScheduling     = options.value("custom_scheduling", false);
    customSchedulingCell = new brls::DetailCell();
    customSchedulingCell->setText(allDecks(t("custom_scheduling")));
    showCustomScheduling();
    customSchedulingCell->registerClickAction([this](brls::View*) {
        if (!customScheduling)
        {
            brls::Application::notify(t("custom_scheduling_note"));
            return true;
        }
        auto* dialog = new brls::Dialog(t("custom_scheduling_off_confirm"));
        dialog->addButton("hints/cancel"_i18n, [] {});
        dialog->addButton(t("custom_scheduling_off"), [this, token = alive] {
            if (*token)
                apply({ { "custom_scheduling", false } });
        });
        dialog->open();
        return true;
    });
    list->addView(customSchedulingCell);
    help(t("custom_scheduling"), "custom_scheduling");
    // (their rows are in several sections)
    deck      = options["deck"];
    rwkvModel = options["rwkv_model"];
    showDeckValues();
    // A name too long beside its value ends in "..." (and scrolls while
    // focused) instead of running into it: some translations are. (borealis
    // lays out 300 for a value, and draws a longer one over the name)
    std::vector<brls::ScrollingFrame*> pages = sections;
    pages.push_back(morePage);
    for (brls::ScrollingFrame* page : pages)
        for (brls::View* row : dynamic_cast<brls::Box*>(page->getChildren()[0])->getChildren())
            if (auto* cell = dynamic_cast<brls::DetailCell*>(row))
            {
                cell->title->setShrink(1);
                cell->detail->setMaxWidth(VALUE_W);
            }
    showSchedulerRows();
    // The sections arrive after the screen did: focus the first (it shows).
    sidebar->getItem(0)->setActive(true);
    if (brls::Application::getActivitiesStack().back() == this)
        brls::Application::giveFocus(sidebar);
}

// The desktop fork's wording (the backend's `labels`, from its translations),
// else AnkiNX's own.
std::string DeckOptionsActivity::label(const std::string& key, const std::string& fallback) const
{
    return labels.is_object() && labels[key].is_string() && !labels[key].get<std::string>().empty()
               ? labels[key].get<std::string>()
               : fallback;
}

// An option of the whole collection, as " · This deck" says it for a deck's.
std::string DeckOptionsActivity::allDecks(const std::string& title) const { return title + " · " + t("all_decks"); }

brls::Label* DeckOptionsActivity::note(const std::string& text)
{
    // The fork's texts keep the line breaks of its translation files, which
    // its web page ignores: join lines, keep blank lines as paragraphs.
    std::string flowed;
    for (size_t i = 0; i < text.size(); i++)
    {
        if (text[i] != '\n')
            flowed += text[i];
        else if (i + 1 < text.size() && text[i + 1] == '\n')
        {
            flowed += "\n\n";
            while (i + 1 < text.size() && text[i + 1] == '\n')
                i++;
        }
        else
            flowed += ' ';
    }
    auto* note = new brls::Label();
    note->setText(flowed);
    note->setFontSize(16);
    note->setMarginLeft(16);
    note->setMarginRight(16);
    // (clear of the highlight border of a row right below)
    note->setMarginBottom(14);
    // (under a row that takes focus: clear of its highlight border)
    if (!list->getChildren().empty() && list->getChildren().back()->isFocusable())
        note->setMarginTop(10);
    // (the full row width: some notes wrapped at their first measure)
    note->setWidth(COLUMN_W - 32);
    // (nor the share of its parent borealis allows: that is none while its
    // section is hidden, and it wrapped at every letter)
    note->setMaxWidth(COLUMN_W - 32);
    // (readable in both themes)
    note->setTextColor(brls::Application::getTheme()["brls/header/subtitle"]);
    list->addView(note);
    return note;
}

// The Review scheduler's entry for what is saved: "SM-2" while FSRS is off.
int DeckOptionsActivity::schedulerIndex() const
{
    std::string current = fsrs ? values.value("scheduler", "fsrs-7") : "sm2";
    for (size_t i = 0; i < schedulerOptions.size(); i++)
        if (schedulerOptions[i] == current)
            return (int)i;
    return 0;
}

// A heading inside a section (the desktop cards' h2: "RWKV-Instant",
// "Same-Day Repeats"...), between a section header and a note.
brls::Label* DeckOptionsActivity::subheading(const std::string& text)
{
    auto* label = new brls::Label();
    label->setText(text);
    // (below a section header in size: a part of the section)
    label->setFontSize(17);
    label->setMarginTop(12);
    label->setMarginLeft(16);
    // (clear of the highlight border of a row right below)
    label->setMarginBottom(10);
    list->addView(label);
    return label;
}

// The rows added since `from`, into `rows` (for showing them together).
void DeckOptionsActivity::collect(size_t from, std::vector<brls::View*>& rows)
{
    for (size_t i = from; i < list->getChildren().size(); i++)
        rows.push_back(list->getChildren()[i]);
}

// As the desktop deck options' Scheduler section, then its RWKV and FSRS
// sections (ts/routes/deck-options: FsrsOptionsOuter, SchedulerOptions,
// RwkvOptions, FsrsOptions), with the desktop's wording: all rows exist, and
// showSchedulerRows() shows those the chosen schedulers use.
void DeckOptionsActivity::fillScheduler(const anki::json& options)
{
    labels = options["labels"];
    section(label("scheduler", "Scheduler"));

    // The Review scheduler is the choice: picking one turns FSRS (Anki's
    // collection-wide switch) on, as the desktop's selector does, so there is
    // no separate on/off row. A collection still on SM-2 shows "SM-2" as the
    // current entry. FSRS-5 and FSRS-4 only for a preset that already uses
    // one, as on the desktop.
    std::string recommended = label("recommended", "");
    auto withBadge = [&recommended](const std::string& name) {
        return recommended.empty() ? name : name + " (" + recommended + ")";
    };
    schedulerOptions = { "fsrs-6", "fsrs-7", "rwkv-curve", "rwkv-instant" };
    std::vector<std::string> schedulerNames = { "FSRS-6", "FSRS-7", "RWKV-Curve", withBadge("RWKV-Instant") };
    std::string current = values.value("scheduler", "fsrs-7");
    if (current == "fsrs-5" || current == "fsrs-4")
    {
        schedulerOptions.insert(schedulerOptions.begin(), current);
        schedulerNames.insert(schedulerNames.begin(), current == "fsrs-5" ? "FSRS-5" : "FSRS-4");
    }
    if (!fsrs)
    {
        schedulerOptions.insert(schedulerOptions.begin(), "sm2");
        schedulerNames.insert(schedulerNames.begin(), "SM-2");
    }
    schedulerCell = new brls::SelectorCell();
    schedulerCell->init(label("review_scheduler", t("fsrs_version")), schedulerNames, schedulerIndex(),
                        [this](int index) {
                            if (index < 0 || index >= (int)schedulerOptions.size())
                                return;
                            const std::string& choice = schedulerOptions[index];
                            if (choice == "sm2")
                                apply({ { "fsrs", false } });
                            else
                                apply({ { "values", { { "scheduler", choice } } } });
                        });
    list->addView(schedulerCell);
    help(label("review_scheduler", t("fsrs_version")), "scheduler");
    size_t from = list->getChildren().size();
    note(label("scheduler_disabled", ""));
    // (SM-2's values: in Advanced on the desktop, whose sections are all on
    // one page; here they would change out of sight)
    for (const char* key : { "starting_ease", "easy_bonus", "interval_modifier", "hard_interval", "new_interval" })
        number(t(key), key, true);
    collect(from, sm2Rows);

    // With RWKV-Instant, the "Fallback" (due dates for syncing with clients
    // without RWKV); RWKV-Curve is the recommended one.
    from = list->getChildren().size();
    choice(label("due_dates", "Due dates"), "due_dates", { "fsrs-6", "fsrs-7", "rwkv-curve" },
           { "FSRS-6", "FSRS-7", withBadge("RWKV-Curve") });
    note(label("due_dates_description", ""));
    collect(from, dueDateRows);

    // Desired retention: the preset's ("Shared preset") and this deck's own
    // ("Deck only"), the desktop's two tabs.
    from = list->getChildren().size();
    number(label("desired_retention", t("desired_retention")) + " · " + label("shared_preset", "Shared preset"),
           "desired_retention", true);
    deckRetentionCell = new brls::DetailCell();
    deckRetentionCell->setText(label("desired_retention", t("desired_retention")) + " · " +
                               label("deck_only", "Deck only"));
    deckRetentionCell->registerClickAction([this](brls::View*) {
        // Starts from the preset's while the deck has none of its own.
        bool own              = deck.is_object() && deck["desired_retention"].is_number();
        const anki::json& now = own ? deck["desired_retention"] : values["desired_retention"];
        if (!now.is_number())
            return true;
        double current = now.get<double>();
        NumberInput::Extra preset;
        if (own)
            preset = { t("deck_retention_preset"), [this, token = alive] {
                          if (*token)
                              apply({ { "deck", { { "desired_retention", nullptr } } } });
                      } };
        NumberInput::open(label("desired_retention", t("desired_retention")) + " · " + label("deck_only", "Deck only"),
                          numberSpec("desired_retention", true), current,
                          [this, current, token = alive](double number) {
                              if (*token && !number_value::same(number, current))
                                  apply({ { "deck", { { "desired_retention", number } } } });
                          },
                          preset);
        return true;
    });
    list->addView(deckRetentionCell);
    help(label("desired_retention", t("desired_retention")), "desired_retention");
    collect(from, retentionRows);

    fillRwkv();
    fillFsrs(options);
}

// Shown with FSRS on, in a section with SM-2 rows it hides.
void DeckOptionsActivity::unusedNote(const std::vector<std::string>& names)
{
    std::string joined;
    for (const std::string& name : names)
        joined += (joined.empty() ? "" : " · ") + name;
    fsrsOnRows.push_back(note(brls::getStr("ankinx/options/fsrs_unused", joined)));
}

// The desktop's RWKV section: RWKV-Instant's and RWKV-Curve's options, then
// Advanced (the model, this console's; RWKV-Instant's queue updates).
void DeckOptionsActivity::fillRwkv()
{
    size_t start = list->getChildren().size();
    list->addView(header("RWKV"));

    auto titled = [this](const std::string& name, const std::string& subtitle) {
        return subtitle.empty() ? name : name + "  ·  " + subtitle;
    };
    size_t from = list->getChildren().size();
    subheading(titled("RWKV-Instant", label("rwkv_instant_subtitle", "")));
    note(label("rwkv_instant_description", ""));
    subheading(label("rwkv_same_day_repeats", "Same-Day Repeats"));
    number(label("rwkv_min_intervening_reviews", "Reviews between repeats"), "rwkv_min_intervening_reviews", false);
    number(label("rwkv_min_elapsed_secs", "Seconds between repeats"), "rwkv_min_elapsed_secs", false);
    collect(from, instantRows);

    from = list->getChildren().size();
    subheading(titled("RWKV-Curve", label("rwkv_curve_subtitle", "")));
    note(label("rwkv_curve_description", ""));
    toggle(label("rwkv_enforce_grade_order", "Keep answer buttons in order"), "rwkv_enforce_grade_order");
    collect(from, curveRows);

    // The rest is set once, if at all: on a page of its own.
    moreCell = new brls::DetailCell();
    moreCell->setText(t("rwkv_more"));
    moreCell->registerClickAction([this](brls::View*) {
        openMore();
        return true;
    });
    list->addView(moreCell);
    collect(start, rwkvRows);

    brls::Box* section = list;
    morePage           = page();
    morePage->registerAction("hints/back"_i18n, brls::BUTTON_B, [this](brls::View*) {
        showSection(shown);
        brls::Application::giveFocus(moreCell);
        return true;
    }, false, false, brls::SOUND_BACK);
    panes->addView(morePage);
    list->addView(header(t("rwkv_more")));
    // The model: this console's, as the desktop's is its profile's.
    rwkvSizeCell = new brls::SelectorCell();
    rwkvSizeCell->init(label("rwkv_model", "Model"), { label("rwkv_model_small", "Small"), label("rwkv_model_tiny", "Tiny") },
                       0, [this](int index) {
                           if (index < 0 || index > 1)
                               return;
                           std::string size = index == 1 ? "tiny" : "small";
                           settings::set("rwkv_size", size);
                           setRwkvModel({ { "size", size } });
                       });
    list->addView(rwkvSizeCell);
    singleModelCell = new brls::BooleanCell();
    singleModelCell->init(label("rwkv_single_model", "Use one model for both schedulers"), false, [this](bool on) {
        settings::set("rwkv_single_model", on);
        setRwkvModel({ { "single_model", on } });
    });
    list->addView(singleModelCell);
    help(label("rwkv_single_model", "Use one model for both schedulers"), "rwkv_single_model");
    // (the desktop's scope note speaks of "this computer" and a rebuild prompt)
    note(t("rwkv_model_scope"));
    from = list->getChildren().size();
    subheading("RWKV-Instant");
    toggle(label("rwkv_precompute_next_card", "Precompute next card"), "rwkv_precompute_next_card");
    toggle(label("rwkv_candidate_refresh", "Faster, approximate queue updates"), "rwkv_candidate_refresh");
    number(label("rwkv_refresh_interval", "Update the RWKV queue every"), "rwkv_refresh_interval", false);
    collect(from, instantRows);
    list = section;
}

// Daily Limits' RWKV-Instant rows (shown with RWKV-Instant only), where the
// desktop has them since build 118: the minimum of reviews, new cards before
// the reviews it pulls forward, and the subdecks' minimums.
void DeckOptionsActivity::fillRwkvLimits()
{
    size_t from = list->getChildren().size();
    limit(label("rwkv_minimum_reviews_per_day", "Minimum reviews per day"), "rwkv_minimum_reviews_per_day");
    toggle(label("rwkv_new_cards_ignore_minimum", "New cards ignore minimum reviews"), "rwkv_new_cards_ignore_minimum");
    respectSubdeckCell = new brls::BooleanCell();
    respectSubdeckCell->init(label("rwkv_respect_subdeck_minimums", "Also honor subdeck minimums") + " · " + limitScope(1), false, [this](bool on) {
        apply({ { "deck", { { "rwkv_respect_subdeck_minimums", on } } } });
    });
    list->addView(respectSubdeckCell);
    help(label("rwkv_respect_subdeck_minimums", "Also honor subdeck minimums"), "rwkv_respect_subdeck_minimums");
    // The desktop applies the switch to the subdecks when saving; here,
    // where each change saves at once, it is an action: asked, then done,
    // and only for a deck that has subdecks.
    applySubdecksCell = new brls::DetailCell();
    applySubdecksCell->setText(t("rwkv_apply_subdecks"));
    applySubdecksCell->registerClickAction([this](brls::View*) {
        bool on      = deck.value("rwkv_respect_subdeck_minimums", false);
        auto* dialog = new brls::Dialog(t(on ? "rwkv_apply_subdecks_on" : "rwkv_apply_subdecks_off"));
        dialog->addButton("hints/cancel"_i18n, [] {});
        dialog->addButton(t("rwkv_apply_subdecks_confirm"), [this, on, token = alive] {
            if (!*token)
                return;
            apply({ { "deck",
                      { { "rwkv_respect_subdeck_minimums", on },
                        { "rwkv_apply_respect_subdeck_minimums_to_children", true } } } },
                  t("rwkv_apply_subdecks_done"));
        });
        dialog->open();
        return true;
    });
    list->addView(applySubdecksCell);
    collect(from, instantRows);
}

// The desktop's FSRS section: parameters (optimized on the console), the
// FSRS-7 options, and the fork's same-day options.
void DeckOptionsActivity::fillFsrs(const anki::json& options)
{
    size_t start = list->getChildren().size();
    list->addView(header("FSRS"));
    paramsRow();
    auto* optimizeCell = new brls::DetailCell();
    optimizeCell->setText(label("optimize", t("optimize")));
    optimizeCell->registerClickAction([this](brls::View*) {
        optimize();
        return true;
    });
    list->addView(optimizeCell);
    help(label("optimize", t("optimize")), "optimize");
    // FSRS-7's optimizer options, per preset (as in the fork's deck options).
    for (const char* key : { "fsrs_include_same_day", "fsrs_scheduling_penalties" })
    {
        toggle(t(key), key);
        fsrs7Rows.push_back(list->getChildren().back());
    }
    // Dynamic desired retention (FSRS-7): Anki can't schedule with it on
    // before an optimization has calibrated it, so turning it on without a
    // calibration offers that optimization (which turns it on).
    auto* dynamicCell = new brls::BooleanCell();
    dynamicCell->init(t("fsrs_dynamic_retention"), values.value("fsrs_dynamic_retention", false), [this](bool on) {
        if (on && !values.value("fsrs_dynamic_retention_calibrated", false))
        {
            toggles["fsrs_dynamic_retention"]->setOn(false, false);
            auto* dialog = new brls::Dialog(t("fsrs_dynamic_retention_calibrate"));
            dialog->addButton("hints/cancel"_i18n, [] {});
            dialog->addButton(label("optimize", t("optimize")), [this, token = alive] {
                brls::sync([this, token] {
                    if (*token)
                        optimize(true);
                });
            });
            dialog->open();
            return;
        }
        apply({ { "values", { { "fsrs_dynamic_retention", on } } } });
    });
    toggles["fsrs_dynamic_retention"] = dynamicCell;
    list->addView(dynamicCell);
    fsrs7Rows.push_back(dynamicCell);
    toggle(t("fsrs_dynamic_retention_clamp"), "fsrs_dynamic_retention_clamp");
    dynamicRows.push_back(list->getChildren().back());
    // The searches the optimizer uses (empty: the preset's cards).
    search(t("param_search"), "param_search");
    search(t("evaluation_search"), "evaluation_search");
    // As the desktop's: for the changes made here, not kept.
    auto* rescheduleCell = new brls::BooleanCell();
    rescheduleCell->init(label("reschedule", t("reschedule")), false, [this](bool on) {
        reschedule = on;
        rescheduleWarning->setVisibility(on ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
        showEasyDaysNotes();
    });
    list->addView(rescheduleCell);
    help(label("reschedule", t("reschedule")), "reschedule");
    rescheduleWarning = note(label("reschedule_warning", ""));
    rescheduleWarning->setVisibility(brls::Visibility::GONE);
    collectionToggle(label("health_check", t("health_check")), "fsrs_health_check",
                     options.value("fsrs_health_check", false));
    collect(start, fsrsSectionRows);
    fsrsParams = options.value("fsrs_params", 0);
    showParams();
}

// The presets (the desktop's list: by name, with how many decks use each),
// the deck's selected, and the shared note.
void DeckOptionsActivity::showPresets(const anki::json& options)
{
    presetId      = options.value("preset_id", (int64_t)0);
    presetName    = options.value("preset", "");
    removeConfirm = options.value("remove_preset_confirm", "");
    std::vector<std::string> names;
    presetIds.clear();
    int selected = 0;
    if (options["presets"].is_array())
        for (const auto& entry : options["presets"])
        {
            if (entry.value("id", (int64_t)0) == presetId)
                selected = (int)names.size();
            presetIds.push_back(entry.value("id", (int64_t)0));
            names.push_back(entry.value("label", entry.value("name", "")));
        }
    if (names.empty())
        names.push_back(presetName);
    // What a change does, where it can be seen from every section.
    presetDecks = options.value("deck_count", 1);
    auto theme  = brls::Application::getTheme();
    presetLabel->setText(presetDecks > 1 ? brls::getStr("ankinx/options/changes_shared", std::to_string(presetDecks))
                                         : t("preset_short") + ": " + presetName);
    presetLabel->setTextColor(presetDecks > 1 ? theme["ankinx/notice"] : theme["brls/header/subtitle"]);
    presetCell->setData(names);
    presetCell->setSelection(selected, true);
    sharedNote->setText(brls::getStr("ankinx/options/shared", std::to_string(presetDecks)));
    sharedNote->setVisibility(presetDecks > 1 ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
}

// The desktop's Save menu, for presets: each action saves at once.
void DeckOptionsActivity::presetActions()
{
    bool subdecks = deck.is_object() && deck.value("subdecks", 0) > 0;
    std::vector<std::string> names = { label("add_preset", "Add Preset"), label("clone_preset", "Clone Preset"),
                                       label("rename_preset", "Rename Preset"),
                                       label("remove_preset", "Remove Preset") };
    if (subdecks)
        names.push_back(label("save_to_all_subdecks", "Save to All Subdecks"));
    auto* dropdown = new brls::Dropdown(t("preset_menu"), names, [this, token = alive](int choice) {
        // (after the menu has closed: the next step opens a keyboard or dialog)
        brls::sync([this, token, choice] {
            if (!*token)
                return;
            std::string prompt = label("preset_name_prompt", "Name");
            auto named         = [this, prompt](const std::string& title, const std::string& action,
                                        const std::string& initial) {
                keyboard::text(title + " · " + prompt, initial, 60, [this, action](const std::string& text) {
                    if (text.find_first_not_of(' ') == std::string::npos)
                        return;
                    apply({ { "preset", { { action, text } } } });
                });
            };
            switch (choice)
            {
                case 0:
                    named(label("add_preset", "Add Preset"), "add", "");
                    break;
                case 1:
                    named(label("clone_preset", "Clone Preset"), "clone", presetName);
                    break;
                case 2:
                    named(label("rename_preset", "Rename Preset"), "rename", presetName);
                    break;
                case 3:
                {
                    if (presetId == 1)
                    {
                        sync_flow::showMessage(label("default_preset_cant_be_removed", ""));
                        break;
                    }
                    // As the desktop asks: removing a preset needs a one-way sync.
                    std::string text = label("will_require_full_sync", "") + "\n\n" + removeConfirm;
                    auto* dialog     = new brls::Dialog(text);
                    dialog->addButton("hints/cancel"_i18n, [] {});
                    dialog->addButton(label("remove_preset", "Remove Preset"), [this, token] {
                        if (*token)
                            apply({ { "preset", { { "remove", true } } } });
                    });
                    dialog->open();
                    break;
                }
                case 4:
                    apply({ { "preset", { { "apply_to_subdecks", true } } } }, t("preset_saved_to_subdecks"));
                    break;
            }
        });
    }, -1); // (actions: none ticked)
    brls::Application::pushActivity(new brls::Activity(app::withoutStatus(dropdown)));
}

// The desktop's Display Order (DisplayOrder.svelte): its six choices, in its
// order and words (the backend's choices: the sort orders the gather order
// allows, the review orders FSRS has).
void DeckOptionsActivity::fillDisplayOrder(const anki::json& options)
{
    section(label("display_order", "Display Order"));
    for (const char* key : { "new_gather_order", "new_gather_field", "new_sort_order", "new_mix",
                             "interday_learning_mix", "intraday_learning_mix", "review_order" })
        orderChoice(key);
}

void DeckOptionsActivity::orderChoice(const std::string& key)
{
    auto* cell = new brls::SelectorCell();
    cell->init(label(key, key), { "" }, 0, [this, key](int index) {
        const std::vector<anki::json>& options = orderChoices[key].second;
        if (index >= 0 && index < (int)options.size() && options[index] != values[key])
            apply({ { "values", { { key, options[index] } } } });
    });
    orderChoices[key] = { cell, {} };
    list->addView(cell);
    help(label(key, key), key);
    showOrderChoices();
}

// Each choice row's entries and the saved one (the entries can change: the
// sort orders follow the gather order). As the desktop: gathering by a note
// field shows the field instead of the sort order, and the suspended card
// order shows only while suspended cards fill new-card slots.
void DeckOptionsActivity::showOrderChoices()
{
    for (auto& [key, row] : orderChoices)
    {
        std::vector<std::string> names;
        row.second.clear();
        int selected = 0;
        if (orderChoicesJson.is_object() && orderChoicesJson[key].is_array())
            for (const auto& entry : orderChoicesJson[key])
            {
                anki::json value = entry.contains("value") ? entry["value"] : anki::json(0);
                if (value == values[key])
                    selected = (int)names.size();
                row.second.push_back(value);
                names.push_back(entry.value("label", ""));
            }
        if (names.empty())
            continue;
        row.first->setData(names);
        row.first->setSelection(selected, true);
    }
    int gather   = values.value("new_gather_order", 0);
    bool byField = gather == 8 || gather == 9;  // NOTE_FIELD_ASCENDING, NOTE_FIELD_DESCENDING
    auto visible = [this](const char* key, bool on) {
        auto row = orderChoices.find(key);
        if (row != orderChoices.end())
            row->second.first->setVisibility(on ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
    };
    visible("new_gather_field", byField);
    visible("new_sort_order", !byField);
    visible("suspended_order", values.value("include_suspended", false));
}

// The desktop's Easy Days (EasyDays.svelte): the load balancer and review
// fuzz switches (collection-wide), each weekday's reviews (the desktop's
// slider: 0 to 100% in 25% steps), the fuzz numbers and their preview,
// and the desktop's two warnings.
void DeckOptionsActivity::fillEasyDays(const anki::json& options)
{
    section(label("easy_days", "Easy Days"));
    collectionToggle(label("load_balancer", "Enable load balancer"), "load_balancer",
                     options.value("load_balancer", false));
    collectionToggle(label("review_fuzz_enabled", "Enable review fuzz"), "review_fuzz_enabled",
                     options.value("review_fuzz_enabled", true));
    fillWeek();
    subheading(allDecks(label("review_fuzz", "Review fuzz")));
    collectionNumber(label("review_fuzz_base", "Base fuzz (days)"), "review_fuzz_base", false);
    collectionNumber(label("review_fuzz_factor_short", "Fuzz factor (2.5-7 days)"), "review_fuzz_factor_short", true);
    collectionNumber(label("review_fuzz_factor_mid", "Fuzz factor (7-20 days)"), "review_fuzz_factor_mid", true);
    collectionNumber(label("review_fuzz_factor_long", "Fuzz factor (20+ days)"), "review_fuzz_factor_long", true);
    subheading(label("review_fuzz_preview", "Review fuzz preview"));
    // The desktop's table: interval, Default fuzz, Current fuzz (as when this
    // screen opened) and Selected fuzz (as saved now: changes save at once).
    // A header row and one row per interval, cells filled by showEasyDays.
    fuzzAtOpen = options["fuzz_preview"];
    auto* table = new brls::Box(brls::Axis::COLUMN);
    table->setMarginLeft(16);
    table->setMarginRight(16);
    table->setMarginBottom(8);
    size_t rows = fuzzAtOpen.is_array() ? fuzzAtOpen.size() : 0;
    for (size_t r = 0; r <= rows; r++)
    {
        auto* line = new brls::Box(brls::Axis::ROW);
        line->setPaddingTop(4);
        line->setPaddingBottom(4);
        std::vector<brls::Label*> cells;
        for (int c = 0; c < 4; c++)
        {
            auto* cell = new brls::Label();
            cell->setFontSize(16);
            cell->setSingleLine(true);
            // (the interval column narrower, the three ranges alike)
            cell->setWidthPercentage(c == 0 ? 16 : 28);
            if (r > 0)
                cell->setTextColor(brls::Application::getTheme()["brls/header/subtitle"]);
            line->addView(cell);
            cells.push_back(cell);
        }
        table->addView(line);
        fuzzCells.push_back(cells);
    }
    fuzzCells[0][1]->setText(label("default_fuzz", "Default fuzz"));
    fuzzCells[0][2]->setText(label("current_fuzz", "Current fuzz"));
    fuzzCells[0][3]->setText(label("selected_fuzz", "Selected fuzz"));
    list->addView(table);
    noNormalDayNote    = note(label("easy_days_no_normal_days", ""));
    easyDaysChangeNote = note(label("easy_days_change", ""));
    showEasyDays(options);
}

// The seven weekdays side by side: left and right go through them.
void DeckOptionsActivity::fillWeek()
{
    std::vector<std::string> named = { "Minimum", "Reduced", "Normal" };
    if (labels.is_object() && labels["easy_days_levels"].is_array() && labels["easy_days_levels"].size() == 3)
        named = labels["easy_days_levels"].get<std::vector<std::string>>();
    std::vector<std::string> levels;
    for (int step = 0; step <= EASY_STEPS; step++)
    {
        std::string share = std::to_string(step * 100 / EASY_STEPS) + "%";
        levels.push_back(step * 2 % EASY_STEPS ? share : named[step * 2 / EASY_STEPS] + " (" + share + ")");
    }
    const char* weekdays[] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
    auto* week             = new brls::Box(brls::Axis::ROW);
    week->setMarginBottom(16);
    for (int day = 0; day < 7; day++)
    {
        std::string name = weekdays[day];
        if (labels.is_object() && labels["easy_days_weekdays"].is_array() && labels["easy_days_weekdays"].size() == 7)
            name = labels["easy_days_weekdays"][day].get<std::string>();
        auto* cell = new DayCell(name);
        cell->setWidth(COLUMN_W / 7);
        cell->registerClickAction([this, name, levels, day](brls::View*) {
            if (!values["easy_days"].is_array() || values["easy_days"].size() != 7)
                return true;
            // (the nearest level: other values come only from add-ons)
            double share   = std::clamp(values["easy_days"][day].get<double>(), 0.0, 1.0);
            auto* dropdown = new brls::Dropdown(name, levels, [this, day, token = alive](int index) {
                if (!*token || index < 0 || index > EASY_STEPS)
                    return;
                anki::json days = values["easy_days"];
                double chosen   = (double)index / EASY_STEPS;
                if (days[day].get<double>() == chosen)
                    return;
                days[day] = chosen;
                apply({ { "values", { { "easy_days", days } } } });
            }, (int)std::lround(share * EASY_STEPS));
            brls::Application::pushActivity(new brls::Activity(app::withoutStatus(dropdown)));
            return true;
        });
        easyDayCells.push_back(cell);
        week->addView(cell);
    }
    list->addView(week);
    note(t("easy_days_note"));
}

void DeckOptionsActivity::showEasyDays(const anki::json& options)
{
    bool normalDay = false;
    if (values["easy_days"].is_array() && values["easy_days"].size() == 7)
        for (size_t day = 0; day < 7 && day < easyDayCells.size(); day++)
        {
            double share = values["easy_days"][day].get<double>();
            normalDay    = normalDay || share == 1.0;
            easyDayCells[day]->setShare(share);
        }
    collectionValues = options;
    for (auto& [arg, row] : collectionNumbers)
        row.first->setDetailText(collectionNumberText(arg) + (row.second ? "%" : ""));
    // Each interval's ranges: by default, when the screen opened, as saved.
    const anki::json& now = options["fuzz_preview"];
    for (size_t r = 1; r < fuzzCells.size(); r++)
    {
        size_t i = r - 1;
        if (!now.is_array() || i >= now.size() || !fuzzAtOpen.is_array() || i >= fuzzAtOpen.size())
            continue;
        fuzzCells[r][0]->setText(now[i].value("interval", ""));
        fuzzCells[r][1]->setText(now[i].value("default", ""));
        fuzzCells[r][2]->setText(fuzzAtOpen[i].value("current", ""));
        fuzzCells[r][3]->setText(now[i].value("current", ""));
    }
    noNormalDayNote->setVisibility(normalDay ? brls::Visibility::GONE : brls::Visibility::VISIBLE);
    showEasyDaysNotes();
}

void DeckOptionsActivity::showEasyDaysNotes()
{
    if (easyDaysChangeNote)
        easyDaysChangeNote->setVisibility(easyDaysChanged && !(fsrs && reschedule) ? brls::Visibility::VISIBLE
                                                                                   : brls::Visibility::GONE);
}

void DeckOptionsActivity::collectionNumber(const std::string& title, const std::string& arg, bool percent)
{
    auto* cell = new brls::DetailCell();
    cell->setText(title);
    cell->registerClickAction([this, title, arg, percent](brls::View*) {
        double current = (collectionValues.is_object() ? collectionValues.value(arg, 0.0) : 0.0) * (percent ? 100 : 1);
        NumberInput::open(title + (percent ? " (%)" : ""), numberSpec(arg, !percent), current,
                          [this, arg, percent, current, token = alive](double number) {
                              if (*token && !number_value::same(number, current))
                                  apply({ { arg, percent ? number / 100 : number } });
                          });
        return true;
    });
    collectionNumbers[arg] = { cell, percent };
    list->addView(cell);
}

// A collection-wide number as saved: "0.5", or "15" for a percent.
std::string DeckOptionsActivity::collectionNumberText(const std::string& arg) const
{
    auto row     = collectionNumbers.find(arg);
    bool percent = row != collectionNumbers.end() && row->second.second;
    double value = collectionValues.is_object() ? collectionValues.value(arg, 0.0) : 0.0;
    char text[32];
    std::snprintf(text, sizeof text, "%g", percent ? std::round(value * 1000) / 10 : std::round(value * 100) / 100);
    return text;
}

std::string DeckOptionsActivity::deckRetentionText() const
{
    return deck.is_object() && deck["desired_retention"].is_number() ? formatValue(deck["desired_retention"], true) : "";
}

// The deck's own options and this console's model choice.
void DeckOptionsActivity::showDeckValues()
{
    std::string own = deckRetentionText();
    deckRetentionCell->setDetailText(own.empty() ? t("deck_retention_preset") : own);
    showLimits();
    respectSubdeckCell->setOn(deck.is_object() && deck.value("rwkv_respect_subdeck_minimums", false), false);
    if (rwkvModel.is_object())
    {
        rwkvSizeCell->setSelection(rwkvModel.value("size", "small") == "tiny" ? 1 : 0, true);
        singleModelCell->setOn(rwkvModel.value("single_model", false), false);
    }
}

// This console's RWKV model (Advanced): applied at once (RWKV reads the
// review history again for it).
void DeckOptionsActivity::setRwkvModel(anki::json args)
{
    brls::async([this, args, token = alive] {
        std::string error;
        try
        {
            anki::call("rwkv_set_model", args);
        }
        catch (const anki::Error& e)
        {
            error = e.what();
        }
        brls::sync([this, token, error] {
            if (error.empty())
                followRwkvLoad();
            if (!*token)
                return;
            if (!error.empty())
                brls::Application::notify(error);
            load();
        });
    });
}

// A daily limit: the number that counts now, and whose it is unless the
// preset's. A lists the three, the desktop's tabs, to change one: today's
// counts before the deck's, and that before the preset's.
void DeckOptionsActivity::limit(const std::string& title, const std::string& key)
{
    auto* cell = new brls::DetailCell();
    cell->setText(title);
    cell->registerClickAction([this, title, key](brls::View*) {
        if (!deck.is_object())
            return true;
        std::vector<std::string> names = {
            limitScope(0) + ": " + formatValue(values[key], false),
            limitScope(1) + ": " + (deck[key].is_number() ? formatValue(deck[key], false) : t("deck_retention_preset")),
            limitScope(2) + ": " + (deck[key + "_today"].is_number() ? formatValue(deck[key + "_today"], false) : t("today_unset")),
        };
        auto* dropdown = new brls::Dropdown(title, names, [this, title, key, token = alive](int scope) {
            // (after the menu has closed: a window opens)
            brls::sync([this, title, key, scope, token] {
                if (*token && scope >= 0 && scope < 3)
                    changeLimit(title, key, scope);
            });
        }, limitInUse(key));
        brls::Application::pushActivity(new brls::Activity(app::withoutStatus(dropdown)));
        return true;
    });
    limits[key] = cell;
    list->addView(cell);
    help(title, key);
}

std::string DeckOptionsActivity::limitScope(int scope) const
{
    return scope == 0   ? label("shared_preset", "Preset")
           : scope == 1 ? label("deck_only", "This deck")
                        : label("today_only", "Today only");
}

// 0: the preset's, 1: this deck's, 2: today's.
int DeckOptionsActivity::limitInUse(const std::string& key)
{
    if (!deck.is_object())
        return 0;
    return deck[key + "_today"].is_number() ? 2 : deck[key].is_number() ? 1 : 0;
}

void DeckOptionsActivity::changeLimit(const std::string& title, const std::string& key, int scope)
{
    std::string name = scope == 2 ? key + "_today" : key;
    auto save        = [this, name, scope, token = alive](anki::json value) {
        if (*token)
            apply({ { scope == 0 ? "values" : "deck", { { name, value } } } });
    };
    // Without its own, it starts from the one that counts instead.
    bool own               = scope == 0 || deck[name].is_number();
    const anki::json& from = scope == 0               ? values[key]
                             : own                    ? deck[name]
                             : deck[key].is_number()  ? deck[key]
                                                      : values[key];
    double current = from.is_number() ? from.get<double>() : 0;
    NumberInput::Extra none;
    if (own && scope != 0)
        none = { t(scope == 1 ? "deck_retention_preset" : "today_unset"), [save] { save(nullptr); } };
    // (its own is saved even if the same: it stays when the other one changes)
    NumberInput::open(title + " · " + limitScope(scope), numberSpec(key, false), current,
                      [save, own, current](double number) {
                          if (!own || !number_value::same(number, current))
                              save((int64_t)std::llround(number));
                      },
                      none);
}

void DeckOptionsActivity::showLimits()
{
    for (auto& [key, cell] : limits)
    {
        int scope              = limitInUse(key);
        const anki::json& used = scope == 2 ? deck[key + "_today"] : scope == 1 ? deck[key] : values[key];
        cell->setDetailText(formatValue(used, false) + (scope == 0 ? "" : " · " + limitScope(scope)));
    }
}

void DeckOptionsActivity::number(const std::string& title, const std::string& key, bool decimal)
{
    auto* cell = new brls::DetailCell();
    cell->setText(title);
    cell->setDetailText(formatValue(values[key], decimal));
    cell->registerClickAction([this, title, key, decimal](brls::View*) {
        if (!values[key].is_number())
            return true;
        double current = values[key].get<double>();
        NumberInput::open(title, numberSpec(key, decimal), current,
                          [this, key, decimal, current, token = alive](double number) {
                              if (!*token || number_value::same(number, current))
                                  return;
                              anki::json value =
                                  decimal ? anki::json(number) : anki::json((int64_t)std::llround(number));
                              apply({ { "values", { { key, value } } } });
                          });
        return true;
    });
    details[key] = { cell, decimal };
    list->addView(cell);
    help(title, key);
}

void DeckOptionsActivity::steps(const std::string& title, const std::string& key, bool single)
{
    auto* cell = new brls::DetailCell();
    cell->setText(title);
    cell->setDetailText(values.value(key, ""));
    cell->registerClickAction([this, title, key, single](brls::View*) {
        std::string current = values.value(key, "");
        StepsInput::open(title, current, single, [this, key, current, token = alive](const std::string& text) {
            if (*token && text != current)
                apply({ { "values", { { key, text } } } });
        });
        return true;
    });
    details[key] = { cell, false };
    list->addView(cell);
    help(title, key);
}

// A search of Anki's (empty: the default).
void DeckOptionsActivity::search(const std::string& title, const std::string& key)
{
    auto* cell = new brls::DetailCell();
    cell->setText(title);
    cell->setDetailText(values.value(key, ""));
    cell->registerClickAction([this, title, key](brls::View*) {
        keyboard::text(title, values.value(key, ""), 200, [this, key](const std::string& text) {
            apply({ { "values", { { key, text } } } });
        });
        return true;
    });
    details[key] = { cell, false };
    list->addView(cell);
    help(title, key);
}

void DeckOptionsActivity::choice(const std::string& title, const std::string& key,
                                 const std::vector<std::string>& options, const std::vector<std::string>& names)
{
    int selected = 0;
    for (size_t i = 0; i < options.size(); i++)
        if (values.value(key, "") == options[i])
            selected = (int)i;
    auto* cell = new brls::SelectorCell();
    cell->init(title, names, selected, [this, key, options](int index) {
        if (index >= 0 && index < (int)options.size())
            apply({ { "values", { { key, options[index] } } } });
    });
    choices[key] = { cell, options };
    list->addView(cell);
    help(title, key);
}

void DeckOptionsActivity::toggle(const std::string& title, const std::string& key, const std::string& helpKey)
{
    auto* cell = new brls::BooleanCell();
    bool other = inverted.count(key) > 0;
    cell->init(title, values.value(key, false) != other,
               [this, key, other](bool on) { apply({ { "values", { { key, on != other } } } }); });
    toggles[key] = cell;
    list->addView(cell);
    help(title, helpKey.empty() ? key : helpKey);
}

// X on the row just added: what the option does, if there is a text for it.
void DeckOptionsActivity::help(const std::string& title, const std::string& key)
{
    if (!helps.is_object() || !helps[key].is_string() || helps[key].get<std::string>().empty())
        return;
    list->getChildren().back()->registerAction(t("help"), brls::BUTTON_X, [this, title, key](brls::View*) {
        HelpWindow::open(title, helps[key].get<std::string>());
        return true;
    });
}

brls::BooleanCell* DeckOptionsActivity::collectionToggle(const std::string& title, const std::string& arg, bool on)
{
    auto* cell = new brls::BooleanCell();
    cell->init(allDecks(title), on, [this, arg](bool on) { apply({ { arg, on } }); });
    collectionToggles[arg] = cell;
    list->addView(cell);
    help(title, arg);
    return cell;
}

void DeckOptionsActivity::paramsRow()
{
    paramsCell = new brls::DetailCell();
    paramsCell->setText(t("fsrs_params"));
    paramsCell->registerClickAction([this](brls::View*) {
        if (fsrsParams == 0)
        {
            brls::Application::notify(
                brls::getStr("ankinx/options/fsrs_params_note", label("optimize", t("optimize"))));
            return true;
        }
        auto* dialog = new brls::Dialog(t("fsrs_params_reset_confirm"));
        dialog->addButton("hints/cancel"_i18n, [] {});
        dialog->addButton(t("fsrs_params_reset"), [this, token = alive] {
            if (*token)
                apply({ { "reset_fsrs_params", true } });
        });
        dialog->open();
        return true;
    });
    list->addView(paramsCell);
    help(t("fsrs_params"), "fsrs_params");
}

// The parameters row and the RWKV note follow the preset's values.
void DeckOptionsActivity::showParams()
{
    paramsCell->setDetailText(t(fsrsParams == 0 ? "fsrs_params_default" : "fsrs_params_optimized"));
}

// Off in the switches' grey, as theirs.
void DeckOptionsActivity::showCustomScheduling()
{
    auto theme = brls::Application::getTheme();
    customSchedulingCell->setDetailText(customScheduling ? "hints/on"_i18n : "hints/off"_i18n);
    customSchedulingCell->setDetailTextColor(customScheduling ? theme["brls/list/listItem_value_color"]
                                                              : theme["brls/text_disabled"]);
}

// As the desktop shows them: Due dates with RWKV-Instant; desired retention
// and the FSRS section with FSRS on or RWKV-Curve (it writes S90 with FSRS's
// parameters); the RWKV section for presets using RWKV, its Instant and Curve
// parts as used; SM-2's values without FSRS.
void DeckOptionsActivity::showSchedulerRows()
{
    bool instant = values.value("scheduler", "") == "rwkv-instant";
    // (`due_dates`: what writes the intervals, the review scheduler itself
    // unless that is RWKV-Instant, whose Fallback it is)
    std::string dueDates = values.value("due_dates", "");
    bool curve           = dueDates == "rwkv-curve";
    // The FSRS section only when FSRS is the scheduler or the Fallback.
    bool usesFsrs = fsrs && dueDates.rfind("fsrs-", 0) == 0;
    bool seven    = usesFsrs && values.value("fsrs_version", "7") == "7";
    auto show    = [](std::vector<brls::View*>& rows, bool on) {
        for (brls::View* row : rows)
            row->setVisibility(on ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
    };
    show(sm2Rows, !fsrs);
    show(fsrsOnRows, fsrs);
    show(sameDayRows, fsrs || instant);
    show(dueDateRows, instant);
    show(retentionRows, fsrs || curve);
    show(rwkvRows, instant || curve);
    show(instantRows, instant);
    if (applySubdecksCell)
        applySubdecksCell->setVisibility(instant && deck.is_object() && deck.value("subdecks", 0) > 0
                                             ? brls::Visibility::VISIBLE
                                             : brls::Visibility::GONE);
    show(curveRows, curve);
    show(fsrsSectionRows, usesFsrs);
    show(fsrs7Rows, seven);
    show(dynamicRows, seven && values.value("fsrs_dynamic_retention", false));
    // (in the FSRS section, but only while its switch is on)
    if (rescheduleWarning)
        rescheduleWarning->setVisibility(usesFsrs && reschedule ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
}

// Every row shows what the backend saved (a refused change goes back too);
// rows are updated, not rebuilt, so the focused one stays.
void DeckOptionsActivity::refresh(const anki::json& options)
{
    values = options["values"];
    fsrs   = options.value("fsrs", false);
    for (auto& [key, row] : details)
        row.first->setDetailText(formatValue(values[key], row.second));
    for (auto& [key, cell] : toggles)
        cell->setOn(values.value(key, false) != (inverted.count(key) > 0), false);
    for (auto& [key, choice] : choices)
        for (size_t i = 0; i < choice.second.size(); i++)
            if (values.value(key, "") == choice.second[i])
                choice.first->setSelection((int)i, true);
    schedulerCell->setSelection(schedulerIndex(), true);
    for (auto& [arg, cell] : collectionToggles)
        cell->setOn(options.value(arg, false), false);
    orderChoicesJson = options["choices"];
    showOrderChoices();
    showEasyDays(options);
    showPresets(options);
    fsrsParams = options.value("fsrs_params", 0);
    showParams();
    deck      = options["deck"];
    rwkvModel = options["rwkv_model"];
    showDeckValues();
    customScheduling = options.value("custom_scheduling", false);
    showCustomScheduling();
    showSchedulerRows();
}

void DeckOptionsActivity::optimize(bool calibrate)
{
    try
    {
        anki::call("optimize", { { "deck_id", deckId }, { "calibrate_dynamic_retention", calibrate } });
    }
    catch (const anki::Error& e)
    {
        // Both report through the collection's one progress.
        sync_flow::showMessage(e.kind == "media_sync" ? t("optimize_wait_media") : std::string(e.what()));
        return;
    }
    auto run   = std::make_shared<OptimizeRun>();
    auto* text = dialogText(t("optimizing"), &run->label);
    run->dialog = new StayingDialog(text, "hints/cancel"_i18n, [run] {
        if (run->cancelling)
            return;
        run->cancelling = true;
        run->label->setText(t("optimize_stopping"));
        try
        {
            anki::call("optimize_cancel");
        }
        catch (const anki::Error&)
        {
        }
    });
    run->dialog->open();
    // It can take minutes: don't dim the screen meanwhile.
    brls::Application::getPlatform()->disableScreenDimming(true, "optimize", "AnkiNX");
    watchOptimize(run, [this, token = alive](const anki::json& result) {
        if (*token)
            showOptimized(result);
    });
}

void DeckOptionsActivity::showOptimized(const anki::json& result)
{
    std::string outcome = result.value("outcome", "");
    if (outcome == "cancelled")
        return;
    if (outcome != "changed")
    {
        // "Already optimal", "no reviews" (Anki's texts), or an error. An
        // optimal one may have saved a calibration of dynamic retention.
        sync_flow::showMessage(result.value("message", ""));
        load();
        return;
    }
    auto fit = [&result](const char* side, const char* key) {
        return result.contains(side) && result[side].is_object() ? result[side].value(key, "") : std::string();
    };
    std::string text = brls::getStr("ankinx/options/optimize_compare", fit("current", "log_loss"),
                                    fit("optimized", "log_loss"), fit("current", "rmse"), fit("optimized", "rmse"));
    text += "\n\n" + result.value("note", "");
    if (result["health"].is_string())
        text += "\n\n" + result["health"].get<std::string>();
    auto* dialog = new brls::Dialog(text);
    dialog->addButton(t("optimize_keep"), [] {});
    dialog->addButton(t("optimize_use"), [this, token = alive] {
        // (after the dialog has gone: another one opens)
        brls::sync([this, token] {
            if (*token)
                applyOptimized();
        });
    });
    dialog->open();
}

// Saving updates the memory state of the preset's cards: it can take a while.
void DeckOptionsActivity::applyOptimized()
{
    sync_flow::blocking(
        t("optimize_saving"),
        [id = deckId, reschedule = reschedule] {
            return anki::call("set_deck_options",
                              { { "deck_id", id }, { "apply_optimized", true }, { "reschedule", reschedule } });
        },
        [this, token = alive](const anki::json*, const anki::Error* error) {
            if (!*token)
                return;
            if (error)
                sync_flow::showMessage(error->what());
            else
                brls::Application::notify(t("optimize_saved"));
            load();
        });
}

// Rows show the backend's values: after a change, the saved values are shown
// again (a refused change rebuilds the list, so switches go back too).
void DeckOptionsActivity::apply(anki::json args, std::string done)
{
    if (args.contains("values") && presetDecks > 1)
    {
        anki::json known = settings::get("shared_presets");
        if (!known.is_array() || std::find(known.begin(), known.end(), anki::json(presetId)) == known.end())
            return askShared(args, done);
    }
    save(std::vector<anki::json>(1, args), done);
}

void DeckOptionsActivity::askShared(anki::json args, std::string done)
{
    // (after the menu or window the change came from has closed)
    brls::sync([this, args, done, token = alive] {
        if (!*token)
            return;
        std::string decks = std::to_string(presetDecks);
        // RWKV predicts with each card's preset: another one for this deck
        // makes it read the review history again.
        std::string rwkv;
        try
        {
            std::string state = anki::call("rwkv_status").value("state", "");
            if (state == "ready" || state == "loading")
                rwkv = " " + t("shared_ask_rwkv");
        }
        catch (const anki::Error&)
        {
        }
        auto* dialog = new brls::Dialog(brls::getStr("ankinx/options/shared_ask", decks) + rwkv);
        dialog->addButton(brls::getStr("ankinx/options/shared_all", decks), [this, args, done, token] {
            if (!*token)
                return;
            // Asked once for each preset.
            anki::json known = settings::get("shared_presets");
            if (!known.is_array())
                known = anki::json::array();
            known.push_back(presetId);
            settings::set("shared_presets", known);
            save(std::vector<anki::json>(1, args), done);
        });
        dialog->addButton(t("shared_one"), [this, args, token] {
            if (!*token)
                return;
            size_t parent    = deckName.rfind("::");
            std::string name = parent == std::string::npos ? deckName : deckName.substr(parent + 2);
            anki::json own;
            own["preset"]["clone"] = name.empty() ? presetName : name;
            std::vector<anki::json> steps(1, own);
            steps.push_back(args);
            save(steps, t("shared_own"));
        });
        // B: not changed, and the row shows that again.
        dialog->getAppletFrame()->registerAction("hints/back"_i18n, brls::BUTTON_B, [this, dialog, token](brls::View*) {
            dialog->close([this, token] {
                if (*token)
                    load();
            });
            return true;
        }, false, false, brls::SOUND_BACK);
        dialog->open();
    });
}

// Each of `steps` in turn (until one fails), then what was saved is shown.
void DeckOptionsActivity::save(std::vector<anki::json> steps, std::string done)
{
    for (anki::json& args : steps)
    {
        args["deck_id"] = deckId;
        if (reschedule)
            args["reschedule"] = true;
        // Easy days or review fuzz changed here: existing reviews keep their
        // dates without rescheduling, as the desktop warns.
        if ((args.contains("values") && args["values"].contains("easy_days")) || args.contains("review_fuzz_enabled") ||
            args.contains("review_fuzz_base") || args.contains("review_fuzz_factor_short") ||
            args.contains("review_fuzz_factor_mid") || args.contains("review_fuzz_factor_long"))
            easyDaysChanged = true;
    }
    brls::async([this, steps, done, token = alive] {
        std::string error, rwkv;
        try
        {
            for (const anki::json& args : steps)
            {
                anki::call("set_deck_options", args);
                // An RWKV scheduler chosen: it starts at once, if it can.
                for (const char* key : { "scheduler", "due_dates" })
                    if (args.contains("values") && args["values"].contains(key) &&
                        args["values"][key].get<std::string>().rfind("rwkv", 0) == 0)
                    {
                        anki::json status = anki::call("rwkv_status");
                        rwkv = status.value("state", "") == "off" ? status.value("reason", "") : status.value("state", "");
                    }
            }
        }
        catch (const anki::Error& e)
        {
            error = e.kind == "args" ? t("invalid") : std::string(e.what());
        }
        brls::sync([this, token, error, done, rwkv] {
            if (rwkv == "loading")
                followRwkvLoad();
            if (!*token)
                return;
            if (error.empty() && (rwkv == "memory" || rwkv == "failed"))
                app::notify(rwkv == "memory" ? "ankinx/decks/rwkv_off_memory"_i18n : "ankinx/decks/rwkv_off"_i18n);
            if (!error.empty())
                brls::Application::notify(error);
            else if (!done.empty())
                brls::Application::notify(done);
            load();
        });
    });
}
