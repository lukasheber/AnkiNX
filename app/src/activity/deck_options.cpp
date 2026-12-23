#include "activity/deck_options.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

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
// The desktop's slider for a weekday: Minimum, Reduced, Normal.
constexpr int EASY_STEPS = 2;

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
    list = new brls::Box(brls::Axis::COLUMN);
    list->setPadding(20, SIDE, 30, SIDE);
    auto* page = new brls::ScrollingFrame();
    page->setContentView(list);
    page->setGrow(1.0f);
    page->setVisibility(brls::Visibility::GONE);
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
}

// Its rows are all built once and stay (a change updates them in place):
// only one section's show.
void DeckOptionsActivity::showSection(int index)
{
    shown = index;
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
    deck             = options["deck"];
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
    fillFsrs(options);

    section(t("daily_limits"));
    limit(t("new_per_day"), "new_per_day");
    limit(t("reviews_per_day"), "reviews_per_day");
    // (collection-wide, both)
    for (const char* key : { "new_cards_ignore_review_limit", "apply_all_parent_limits" })
        collectionToggle(label(key, key), key, options.value(key, false));
    showLimits();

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
    number(t("minimum_interval"), "minimum_lapse_interval", false);
    sm2Rows.push_back(list->getChildren().back());
    number(t("leech_threshold"), "leech_threshold", false);
    choice(t("leech_action"), "leech_action", { "suspend", "tag" }, { t("leech_suspend"), t("leech_tag") });
    unusedNote({ t("minimum_interval") });

    fillDisplayOrder();
    fillEasyDays();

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
    // A name too long beside its value ends in "..." (and scrolls while
    // focused) instead of running into it: some translations are. (borealis
    // lays out 300 for a value, and draws a longer one over the name)
    for (brls::ScrollingFrame* page : sections)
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

// The desktop's wording (the backend's `labels`, from Anki's translations),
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
    // Anki's texts keep the line breaks of its translation files, which its
    // web page ignores: join lines, keep blank lines as paragraphs.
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

// The desktop's FSRS section. FSRS is collection-wide in Anki; turning it on
// computes memory states. Its rows exist either way and show with it on
// (rebuilding the list would delete the focused row).
void DeckOptionsActivity::fillFsrs(const anki::json& options)
{
    section(t("scheduler"));
    fsrsCell = new brls::BooleanCell();
    fsrsCell->init(allDecks(t("fsrs")), fsrs, [this](bool on) { apply({ { "fsrs", on } }); });
    list->addView(fsrsCell);
    help(t("fsrs"), "fsrs");
    size_t start = list->getChildren().size();
    number(t("desired_retention"), "desired_retention", true);
    // The preset's parameters: optimized, or the defaults (selecting the row
    // offers to go back to them, as the desktop's reset).
    paramsCell = new brls::DetailCell();
    paramsCell->setText(label("fsrs_params", t("fsrs_params")));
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
    help(label("fsrs_params", t("fsrs_params")), "fsrs_params");
    // The cards the optimizer learns from (empty: the preset's).
    defaultParamSearch = options.value("default_param_search", "");
    search(t("param_search"), "param_search");
    // As the desktop's: for the changes made here, not kept.
    auto* rescheduleCell = new brls::BooleanCell();
    rescheduleCell->init(label("reschedule", t("reschedule")), false, [this](bool on) {
        reschedule = on;
        rescheduleWarning->setVisibility(on ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
        showEasyDays(); // (its note depends on this)
    });
    list->addView(rescheduleCell);
    help(label("reschedule", t("reschedule")), "reschedule");
    // Shown while Reschedule is on (not one of the rows FSRS shows).
    rescheduleWarning = note(label("reschedule_warning", ""));
    rescheduleWarning->setVisibility(brls::Visibility::GONE);
    collectionToggle(label("health_check", t("health_check")), "fsrs_health_check",
                     options.value("fsrs_health_check", false));
    auto* optimizeCell = new brls::DetailCell();
    optimizeCell->setText(label("optimize", t("optimize")));
    optimizeCell->registerClickAction([this](brls::View*) {
        optimize();
        return true;
    });
    list->addView(optimizeCell);
    help(label("optimize", t("optimize")), "optimize");
    for (size_t i = start; i < list->getChildren().size(); i++)
        if (list->getChildren()[i] != rescheduleWarning)
            fsrsRows.push_back(list->getChildren()[i]);
    fsrsParams = options.value("fsrs_params", 0);
    showParams();
    // SM-2's values take FSRS's place without it (in Advanced on the desktop,
    // whose sections are all on one page: here they would change out of sight).
    for (const char* key : { "starting_ease", "easy_bonus", "interval_modifier", "hard_interval", "new_interval" })
    {
        number(t(key), key, true);
        sm2Rows.push_back(list->getChildren().back());
    }
}

// Shown with FSRS on, in a section with rows it hides.
void DeckOptionsActivity::unusedNote(const std::vector<std::string>& names)
{
    std::string joined;
    for (const std::string& name : names)
        joined += (joined.empty() ? "" : " · ") + name;
    fsrsRows.push_back(note(brls::getStr("ankinx/options/fsrs_unused", joined)));
}

void DeckOptionsActivity::showParams()
{
    paramsCell->setDetailText(t(fsrsParams == 0 ? "fsrs_params_default" : "fsrs_params_optimized"));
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
    std::vector<std::string> names = { label("add_preset", "Add Preset"), label("clone_preset", "Clone Preset"),
                                       label("rename_preset", "Rename Preset"),
                                       label("remove_preset", "Remove Preset"),
                                       label("save_to_all_subdecks", "Save to All Subdecks") };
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

// The desktop's Display Order (DisplayOrder.svelte): its choices, in its
// order and words (the backend's choices: the sort orders the gather order
// allows, the review orders FSRS has).
void DeckOptionsActivity::fillDisplayOrder()
{
    section(label("display_order", "Display Order"));
    for (const char* key : { "new_gather_order", "new_sort_order", "new_mix", "interday_learning_mix", "review_order" })
        orderChoice(key);
}

void DeckOptionsActivity::orderChoice(const std::string& key)
{
    auto* cell = new brls::SelectorCell();
    cell->init(label(key, key), { "" }, 0, [this, key](int index) {
        const std::vector<int>& options = orderChoices[key].second;
        if (index >= 0 && index < (int)options.size() && options[index] != values.value(key, -1))
            apply({ { "values", { { key, options[index] } } } });
    });
    orderChoices[key] = { cell, {} };
    list->addView(cell);
    help(label(key, key), key);
    showOrderChoices();
}

// Each choice row's entries and the saved one (the entries can change: the
// sort orders follow the gather order).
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
                int value = entry.value("value", 0);
                if (value == values.value(key, 0))
                    selected = (int)names.size();
                row.second.push_back(value);
                names.push_back(entry.value("label", ""));
            }
        if (names.empty())
            continue;
        row.first->setData(names);
        row.first->setSelection(selected, true);
    }
}

// The desktop's Easy Days (EasyDays.svelte): each weekday's reviews (its
// slider: Minimum, Reduced, Normal), the week in one row, and its two warnings.
void DeckOptionsActivity::fillEasyDays()
{
    section(label("easy_days", "Easy Days"));
    fillWeek();
    noNormalDayNote    = note(label("easy_days_no_normal_days", ""));
    easyDaysChangeNote = note(label("easy_days_change", ""));
    showEasyDays();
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
            // (the nearest level: other values come only from older versions)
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

void DeckOptionsActivity::showEasyDays()
{
    bool normalDay = false;
    if (values["easy_days"].is_array() && values["easy_days"].size() == 7)
        for (size_t day = 0; day < 7 && day < easyDayCells.size(); day++)
        {
            double share = values["easy_days"][day].get<double>();
            normalDay    = normalDay || share == 1.0;
            easyDayCells[day]->setShare(share);
        }
    noNormalDayNote->setVisibility(normalDay ? brls::Visibility::GONE : brls::Visibility::VISIBLE);
    // (as the desktop: not when the change reschedules them)
    easyDaysChangeNote->setVisibility(easyDaysChanged && !(fsrs && reschedule) ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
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

void DeckOptionsActivity::steps(const std::string& title, const std::string& key)
{
    auto* cell = new brls::DetailCell();
    cell->setText(title);
    cell->setDetailText(values.value(key, ""));
    cell->registerClickAction([this, title, key](brls::View*) {
        std::string current = values.value(key, "");
        StepsInput::open(title, current, false, [this, key, current, token = alive](const std::string& text) {
            if (*token && text != current)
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

brls::BooleanCell* DeckOptionsActivity::collectionToggle(const std::string& title, const std::string& arg, bool on)
{
    auto* cell = new brls::BooleanCell();
    cell->init(allDecks(title), on, [this, arg](bool on) { apply({ { arg, on } }); });
    collectionToggles[arg] = cell;
    list->addView(cell);
    help(title, arg);
    return cell;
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

void DeckOptionsActivity::search(const std::string& title, const std::string& key)
{
    searchCell = new brls::DetailCell();
    searchCell->setText(title);
    auto shown = [this, key] {
        std::string value = values.value(key, "");
        return value.empty() ? defaultParamSearch : value;
    };
    showSearch();
    searchCell->registerClickAction([this, title, key, shown](brls::View*) {
        keyboard::text(title, shown(), 200, [this, key](const std::string& text) {
            // (the default search typed back: none of its own)
            apply({ { "values", { { key, text == defaultParamSearch ? "" : text } } } });
        });
        return true;
    });
    list->addView(searchCell);
    help(title, key);
}

// The preset's own search, or the default one greyed (the desktop's
// placeholder), as values that are off.
void DeckOptionsActivity::showSearch()
{
    std::string own = values.value("param_search", "");
    auto theme = brls::Application::getTheme();
    searchCell->setDetailText(own.empty() ? defaultParamSearch : own);
    searchCell->setDetailTextColor(own.empty() ? theme["brls/text_disabled"] : theme["brls/list/listItem_value_color"]);
}

// Off in the switches' grey, as theirs.
void DeckOptionsActivity::showCustomScheduling()
{
    auto theme = brls::Application::getTheme();
    customSchedulingCell->setDetailText(customScheduling ? "hints/on"_i18n : "hints/off"_i18n);
    customSchedulingCell->setDetailTextColor(customScheduling ? theme["brls/list/listItem_value_color"]
                                                              : theme["brls/text_disabled"]);
}

void DeckOptionsActivity::showSchedulerRows()
{
    for (brls::View* row : fsrsRows)
        row->setVisibility(fsrs ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
    for (brls::View* row : sm2Rows)
        row->setVisibility(fsrs ? brls::Visibility::GONE : brls::Visibility::VISIBLE);
    rescheduleWarning->setVisibility(fsrs && reschedule ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
}

// Every row shows what the backend saved (a refused change goes back too);
// rows are updated, not rebuilt, so the focused one stays.
void DeckOptionsActivity::refresh(const anki::json& options)
{
    values = options["values"];
    fsrs   = options.value("fsrs", false);
    deck   = options["deck"];
    showLimits();
    for (auto& [arg, cell] : collectionToggles)
        cell->setOn(options.value(arg, false), false);
    for (auto& [key, row] : details)
        row.first->setDetailText(formatValue(values[key], row.second));
    for (auto& [key, cell] : toggles)
        cell->setOn(values.value(key, false) != (inverted.count(key) > 0), false);
    for (auto& [key, choice] : choices)
        for (size_t i = 0; i < choice.second.size(); i++)
            if (values.value(key, "") == choice.second[i])
                choice.first->setSelection((int)i, true);
    fsrsCell->setOn(fsrs, false);
    fsrsParams         = options.value("fsrs_params", 0);
    defaultParamSearch = options.value("default_param_search", "");
    showSearch();
    showParams();
    labels           = options["labels"];
    orderChoicesJson = options["choices"];
    showOrderChoices();
    showEasyDays();
    showPresets(options);
    customScheduling = options.value("custom_scheduling", false);
    showCustomScheduling();
    showSchedulerRows();
}

void DeckOptionsActivity::optimize()
{
    try
    {
        anki::call("optimize", { { "deck_id", deckId } });
    }
    catch (const anki::Error& e)
    {
        // Both report through the collection's one progress.
        sync_flow::showMessage(e.kind == "media_sync" ? t("optimize_wait_media") : std::string(e.what()));
        return;
    }
    auto run    = std::make_shared<OptimizeRun>();
    auto* text  = dialogText(t("optimizing"), &run->label);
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
    // (only with an outcome of the optimizer: not with an error or no reviews)
    std::string health = result.contains("health") && result["health"].is_string() ? result["health"].get<std::string>() : "";
    if (outcome != "changed")
    {
        // "Already optimal", "no reviews" (Anki's texts), or an error; with
        // the health check's verdict when it ran, as the desktop adds it.
        std::string message = result.value("message", "");
        sync_flow::showMessage(health.empty() ? message : message + "\n\n" + health);
        return;
    }
    auto fit = [&result](const char* side, const char* key) {
        return result.contains(side) && result[side].is_object() ? result[side].value(key, "") : std::string();
    };
    std::string text = brls::getStr("ankinx/options/optimize_compare", fit("current", "log_loss"),
                                    fit("optimized", "log_loss"), fit("current", "rmse"), fit("optimized", "rmse"));
    text += "\n\n" + result.value("note", "");
    if (!health.empty())
        text += "\n\n" + health;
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
        auto* dialog      = new brls::Dialog(brls::getStr("ankinx/options/shared_ask", decks));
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
        // (existing reviews keep their dates: the desktop warns)
        if (args.contains("values") && args["values"].contains("easy_days"))
            easyDaysChanged = true;
    }
    brls::async([this, steps, done, token = alive] {
        std::string error;
        try
        {
            for (const anki::json& args : steps)
                anki::call("set_deck_options", args);
        }
        catch (const anki::Error& e)
        {
            error = e.kind == "args" ? t("invalid") : std::string(e.what());
        }
        brls::sync([this, token, error, done] {
            if (!*token)
                return;
            if (!error.empty())
                brls::Application::notify(error);
            else if (!done.empty())
                brls::Application::notify(done);
            load();
        });
    });
}
