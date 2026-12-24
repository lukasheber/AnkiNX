#include "activity/deck_overview.hpp"

#include "activity/browser.hpp"
#include "activity/deck_options.hpp"
#include "activity/reviewer.hpp"
#include "activity/stats.hpp"
#include "anki/api.hpp"
#include "app.hpp"
#include "view/number_input.hpp"

#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

using namespace brls::literals;

namespace
{

const char* DESCRIPTION_CSS = R"CSS(
body { margin: 4px 0; font-size: 16px; line-height: 1.35; text-align: center; color: #666666; }
.nightMode { color: #b9b9b9; }
a { color: #3b82f6; }
.nightMode a { color: #8ab4f8; }
img { max-width: 100%; height: auto; }
)CSS";

bool nightMode() { return brls::Application::getThemeVariant() == brls::ThemeVariant::DARK; }

} // namespace

DeckOverviewActivity::DeckOverviewActivity(int64_t deckId, bool filtered)
    : deckId(deckId)
    , filtered(filtered)
{
}

DeckOverviewActivity::~DeckOverviewActivity() { *alive = false; }

void DeckOverviewActivity::onContentAvailable()
{
    app::hideStatus(frame);
    // Study now holds the focus (its ring says A studies); the description
    // only scrolls by touch, so the focus can't get lost in it.
    description->setFocusable(false);
    // Theme colours: a panel a step off the background, muted totals, and
    // outlined secondary buttons.
    bool night         = nightMode();
    NVGcolor muted     = night ? nvgRGB(185, 185, 185) : nvgRGB(110, 110, 110);
    NVGcolor line      = night ? nvgRGB(95, 95, 95) : nvgRGB(200, 200, 200);
    panel->setBackgroundColor(night ? nvgRGB(58, 58, 58) : nvgRGB(250, 250, 250));
    divider->setBackgroundColor(line);
    for (brls::Label* label : std::initializer_list<brls::Label*> { totalNewCaption, totalCaption, totalNewCount, totalCount })
        label->setTextColor(muted);
    for (brls::Box* button : std::initializer_list<brls::Box*> { customButton, optionsButton, rebuildButton, emptyButton,
                                                                 deleteButton, browseButton, statsButton })
        button->setBorderColor(night ? nvgRGB(120, 120, 120) : nvgRGB(160, 160, 160));
    // In the first frame with the others, not once the deck has loaded (filtered decks have
    // their own: the deck list said which this is).
    optionsButton->setVisibility(filtered ? brls::Visibility::GONE : brls::Visibility::VISIBLE);
    customButton->setVisibility(filtered ? brls::Visibility::GONE : brls::Visibility::VISIBLE);
    for (brls::Box* button : std::initializer_list<brls::Box*> { rebuildButton, emptyButton, deleteButton })
        button->setVisibility(filtered ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
    newCaption->setText("ankinx/overview/new"_i18n);
    learnCaption->setText("ankinx/overview/learning"_i18n);
    reviewCaption->setText("ankinx/overview/to_review"_i18n);
    totalNewCaption->setText("ankinx/overview/total_new"_i18n);
    totalCaption->setText("ankinx/overview/total_cards"_i18n);
    // The deck's name centred in the header, as AnkiDroid shows it.
    if (auto* header = dynamic_cast<brls::Box*>(frame->getView("brls/applet_frame/header")))
        header->setJustifyContent(brls::JustifyContent::CENTER);
    studyLabel->setText(brls::Hint::getKeyIcon(brls::BUTTON_A, true) + "  " + "ankinx/overview/study_now"_i18n);
    studyButton->addGestureRecognizer(new brls::TapGestureRecognizer(studyButton, [this] { study(); }));
    frame->registerAction("ankinx/overview/study_now"_i18n, brls::BUTTON_A, [this](brls::View*) {
        study();
        return true;
    }, true);
    // Each action on its pill (touch) and its button, with the button's icon.
    auto action = [this](brls::Box* button, brls::Label* label, brls::ControllerButton key, const std::string& text,
                         std::function<void()> run) {
        label->setText(brls::Hint::getKeyIcon(key, true) + "  " + text);
        button->addGestureRecognizer(new brls::TapGestureRecognizer(button, run));
        frame->registerAction(text, key, [run](brls::View*) {
            run();
            return true;
        }, true);
    };
    if (filtered)
    {
        action(rebuildButton, rebuildLabel, brls::BUTTON_X, "ankinx/overview/rebuild"_i18n,
               [this] { filteredAction("rebuild"); });
        action(emptyButton, emptyLabel, brls::BUTTON_Y, "ankinx/overview/empty"_i18n,
               [this] { filteredAction("empty"); });
        action(deleteButton, deleteLabel, brls::BUTTON_BACK, "ankinx/overview/delete"_i18n,
               [this] { filteredAction("delete"); });
    }
    else
    {
        action(customButton, customLabel, brls::BUTTON_X, "ankinx/overview/custom_study"_i18n,
               [this] { openCustomStudy(); });
        action(optionsButton, optionsLabel, brls::BUTTON_Y, "ankinx/overview/options"_i18n, [this] { openOptions(); });
    }
    // L: browse this deck's cards (read-only).
    auto openBrowser = [this] {
        if (!loaded || working)
            return;
        std::string name;
        for (char c : deckName) // escaped for Anki's search syntax
        {
            if (c == '"' || c == '\\' || c == '*' || c == '_')
                name += '\\';
            name += c;
        }
        brls::Application::pushActivity(new BrowserActivity("deck:\"" + name + "\""));
    };
    browseLabel->setText(brls::Hint::getKeyIcon(brls::BUTTON_LB, true) + "  " + "ankinx/browser/title"_i18n);
    browseButton->addGestureRecognizer(new brls::TapGestureRecognizer(browseButton, openBrowser));
    frame->registerAction("ankinx/browser/title"_i18n, brls::BUTTON_LB, [openBrowser](brls::View*) {
        openBrowser();
        return true;
    }, true);
    // R: this deck's statistics (R opened this screen from the deck list too).
    auto openStats = [this] {
        if (loaded && !working)
            brls::Application::pushActivity(new StatsActivity(deckId, deckName));
    };
    statsLabel->setText(brls::Hint::getKeyIcon(brls::BUTTON_RB, true) + "  " + "ankinx/stats/title"_i18n);
    statsButton->addGestureRecognizer(new brls::TapGestureRecognizer(statsButton, openStats));
    frame->registerAction("ankinx/stats/title"_i18n, brls::BUTTON_RB, [openStats](brls::View*) {
        openStats();
        return true;
    }, true);
    load();
}

void DeckOverviewActivity::openCustomStudy()
{
    if (!loaded || filtered)
        return;
    brls::async([this, token = alive, id = deckId] {
        try
        {
            anki::json defaults = anki::call("custom_study_defaults", { { "deck_id", id } });
            brls::sync([this, token, defaults] {
                // (nor over another screen opened, or this one left, meanwhile)
                if (!*token || !app::onTop(this))
                    return;
                auto t = [](const char* key) { return brls::getStr(std::string("ankinx/custom_study/") + key); };
                std::vector<std::string> choices = { t("new_limit"), t("review_limit"), t("forgot"),
                                                     t("ahead"),     t("preview"),      t("cram") };
                auto* dropdown = new brls::Dropdown(
                    "ankinx/overview/custom_study"_i18n, choices, [this, token, defaults, t](int choice) {
                        // After the menu has closed: the next step opens another.
                        brls::sync([this, token, defaults, choice, t] {
                            if (!*token)
                                return;
                            int availableNew    = defaults.value("available_new", 0);
                            int availableReview = defaults.value("available_review", 0);
                            switch (choice)
                            {
                                case 0:
                                    askNumber(brls::getStr("ankinx/custom_study/new_limit_prompt",
                                                           std::to_string(availableNew)),
                                              defaults.value("extend_new", 10), "new_limit", anki::json::array());
                                    break;
                                case 1:
                                    askNumber(brls::getStr("ankinx/custom_study/review_limit_prompt",
                                                           std::to_string(availableReview)),
                                              defaults.value("extend_review", 50), "review_limit",
                                              anki::json::array());
                                    break;
                                case 2: askNumber(t("forgot_prompt"), 1, "forgot", anki::json::array()); break;
                                case 3: askNumber(t("ahead_prompt"), 1, "ahead", anki::json::array()); break;
                                case 4: askNumber(t("preview_prompt"), 1, "preview", anki::json::array()); break;
                                case 5: chooseCram(defaults); break;
                                default: break;
                            }
                        });
                    },
                    -1); // (choices, none current: none ticked)
                brls::Application::pushActivity(new brls::Activity(app::withoutStatus(dropdown)));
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

// "Study by card state or tag": which cards, then optionally one tag.
void DeckOverviewActivity::chooseCram(const anki::json& defaults)
{
    auto t = [](const char* key) { return brls::getStr(std::string("ankinx/custom_study/") + key); };
    static const char* KINDS[4] = { "cram_new", "cram_due", "cram_review", "cram_all" };
    std::vector<std::string> states = { t("cram_new"), t("cram_due"), t("cram_review"), t("cram_all") };
    auto* dropdown = new brls::Dropdown(t("cram"), states, [this, token = alive, defaults, t](int state) {
        if (state < 0 || state > 3)
            return;
        brls::sync([this, token, defaults, state, t] {
            if (!*token)
                return;
            std::vector<std::string> tags = { t("all_tags") };
            for (const auto& tag : defaults.value("tags", anki::json::array()))
                tags.push_back(tag.get<std::string>());
            auto* tagMenu = new brls::Dropdown(t("tag"), tags, [this, token, state, tags, t](int tag) {
                if (tag < 0)
                    return;
                anki::json include = anki::json::array();
                if (tag > 0)
                    include.push_back(tags[tag]);
                brls::sync([this, token, state, include, t] {
                    if (*token)
                        askNumber(t("cram_prompt"), 100, KINDS[state], include);
                });
            }, -1);
            brls::Application::pushActivity(new brls::Activity(app::withoutStatus(tagMenu)));
        });
    }, -1); // (choices, none current: none ticked)
    brls::Application::pushActivity(new brls::Activity(app::withoutStatus(dropdown)));
}

void DeckOverviewActivity::askNumber(const std::string& prompt, int initial, const std::string& kind, anki::json tags)
{
    // Days, or cards (new ones come in smaller numbers than reviews).
    NumberSpec spec { 1, 9999, 10, 50 };
    if (kind == "forgot" || kind == "ahead" || kind == "preview")
        spec = { 1, 9999, 1, 7 };
    else if (kind == "new_limit")
        spec = { 1, 9999, 1, 10 };
    NumberInput::open(prompt, spec, initial, [this, kind, tags, token = alive](double value) {
        if (*token)
            runCustomStudy(kind, (int)value, tags);
    });
}

// Raising a limit stays here (the counts change); the other kinds build the
// "Custom Study Session" filtered deck, which is studied at once.
void DeckOverviewActivity::runCustomStudy(const std::string& kind, int value, anki::json tags)
{
    anki::json args = { { "deck_id", deckId }, { "kind", kind }, { "value", value }, { "tags", tags } };
    brls::async([this, args, kind, token = alive] {
        try
        {
            anki::json result = anki::call("custom_study", args);
            brls::sync([this, token, result, kind] {
                if (!*token)
                    return;
                if (kind.size() > 6 && kind.compare(kind.size() - 6, 6, "_limit") == 0)
                {
                    brls::Application::notify("ankinx/custom_study/limit_raised"_i18n);
                    load();
                    return;
                }
                if (!app::onTop(this))
                    return;
                brls::Application::pushActivity(
                    new ReviewerActivity(result["deck_id"].get<int64_t>(), result.value("name", "")));
            });
        }
        catch (const anki::Error& e)
        {
            // e.g. "No cards matched the criteria you provided."
            std::string text = e.what();
            brls::sync([token, text] {
                if (*token)
                    brls::Application::notify(text);
            });
        }
    });
}

// Filtered decks have no options of their own (Anki shows their search instead).
void DeckOverviewActivity::openOptions()
{
    if (loaded && !filtered)
        brls::Application::pushActivity(new DeckOptionsActivity(deckId, deckName));
}

// Back from studying: the counts have changed.
void DeckOverviewActivity::onResume()
{
    if (loaded)
        load();
}

void DeckOverviewActivity::load()
{
    brls::async([this, token = alive, id = deckId] {
        try
        {
            anki::json overview = anki::call("deck_overview", { { "deck_id", id } });
            brls::sync([this, token, overview] {
                if (!*token)
                    return;
                loaded   = true;
                deckName = overview.value("name", "");
                filtered = overview.value("filtered", false);
                optionsButton->setVisibility(filtered ? brls::Visibility::GONE : brls::Visibility::VISIBLE);
                customButton->setVisibility(filtered ? brls::Visibility::GONE : brls::Visibility::VISIBLE);
                frame->setTitle(deckName);
                // (the deck list's colours, which suit the light theme too)
                app::setCount(newCount, overview.value("new", 0), app::CountQueue::New);
                app::setCount(learnCount, overview.value("learn", 0), app::CountQueue::Learn);
                app::setCount(reviewCount, overview.value("review", 0), app::CountQueue::Review);
                totalNewCount->setText(std::to_string(overview.value("total_new", 0)));
                totalCount->setText(std::to_string(overview.value("total_cards", 0)));
                std::string text = overview.value("description", "");
                // (its room kept either way: the group stays where it opened)
                description->setVisibility(text.empty() ? brls::Visibility::INVISIBLE : brls::Visibility::VISIBLE);
                std::string html = std::string("<html><head><style>") + DESCRIPTION_CSS + "</style></head><body" +
                                   (nightMode() ? " class=\"nightMode\"" : "") + ">" + text + "</body></html>";
                description->setHtml(html, true);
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

// As Anki's overview: no question asked (the cards go back to their decks
// either way; only the filter's search is lost with the deck).
void DeckOverviewActivity::filteredAction(const std::string& action)
{
    if (!loaded || !filtered || working)
        return;
    working = true;
    brls::async([this, action, token = alive, id = deckId] {
        try
        {
            anki::json result = anki::call("filtered_deck", { { "deck_id", id }, { "action", action } });
            int count         = result.value("count", 0);
            brls::sync([this, token, action, count] {
                if (!*token)
                    return;
                working          = false;
                std::string key  = "ankinx/overview/" + action + (count == 1 ? "_done_one" : "_done_other");
                brls::Application::notify(brls::getStr(key, std::to_string(count)));
                if (action != "delete")
                    load();
                else if (app::onTop(this)) // (else left with B a moment ago)
                    brls::Application::popActivity();
            });
        }
        catch (const anki::Error& e)
        {
            // e.g. rebuilding when the search finds no cards
            std::string text = e.what();
            brls::sync([this, token, text] {
                if (!*token)
                    return;
                working = false;
                brls::Application::notify(text);
            });
        }
    });
}

void DeckOverviewActivity::study()
{
    // (nor while the filtered deck is being rebuilt, emptied or deleted)
    if (!loaded || working)
        return;
    brls::Application::pushActivity(new ReviewerActivity(deckId, deckName));
}
