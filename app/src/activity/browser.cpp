#include "activity/browser.hpp"

#include "app.hpp"
#include "util/audio.hpp"
#include "util/card_document.hpp"
#include "util/keyboard.hpp"
#include "util/occlusions.hpp"
#include "util/settings.hpp"
#include "view/card_page.hpp"
#include "view/card_view.hpp"

#include <cstdlib>
#include <vector>

using namespace brls::literals;

namespace
{

// The width a row has for its deck, flag and suspension.
constexpr float DECK_W = 460;

std::string flagName(int flag) { return brls::getStr("ankinx/review/flags/" + std::to_string(flag)); }

// What a row's right side says: deck, then flag and suspension if any.
std::string rowDetail(const anki::json& card)
{
    std::string detail = card.value("deck", "");
    int flag           = card.value("flag", 0);
    if (flag > 0 && flag <= 7)
        detail += "  ·  " + flagName(flag);
    if (card.value("suspended", false))
        detail += "  ·  " + "ankinx/browser/suspended"_i18n;
    return detail;
}

} // namespace

// ----- Browser ----------------------------------------------------------------

BrowserActivity::BrowserActivity(std::string search)
    : search(std::move(search))
{
}

BrowserActivity::~BrowserActivity() { *alive = false; }

brls::View* BrowserActivity::createContentView()
{
    auto* box = new brls::Box(brls::Axis::COLUMN);
    box->setPadding(20, 40, 30, 40);

    searchCell = new brls::DetailCell();
    searchCell->setText("ankinx/browser/search"_i18n);
    searchCell->registerClickAction([this](brls::View*) {
        keyboard::text("ankinx/browser/search_prompt"_i18n, search, 200, [this, token = alive](const std::string& text) {
            if (!*token)
                return;
            search = text;
            load();
        });
        return true;
    });
    box->addView(searchCell);

    countLabel = new brls::Label();
    countLabel->setFontSize(16);
    countLabel->setMarginLeft(16);
    countLabel->setMarginTop(8);
    countLabel->setMarginBottom(8);
    box->addView(countLabel);

    results = new brls::Box(brls::Axis::COLUMN);
    box->addView(results);

    auto* scroller = new brls::ScrollingFrame();
    scroller->setContentView(box);
    scroller->setGrow(1.0f);
    frame = new brls::AppletFrame(scroller);
    frame->setTitle("ankinx/browser/title"_i18n);
    return frame;
}

void BrowserActivity::onContentAvailable()
{
    app::hideStatus(frame);
    load();
}

// Back from a preview: flags or suspension may have changed.
void BrowserActivity::onResume()
{
    if (loaded)
        load();
}

// Another preview opened while the cards were read: its focus isn't taken, nor
// the rows deleted under it. They are read again on the way back.
bool BrowserActivity::onTop()
{
    loaded = true;
    return app::onTop(this);
}

void BrowserActivity::load()
{
    searchCell->setDetailText(search.empty() ? "ankinx/browser/everything"_i18n : search);
    brls::async([this, query = search, token = alive] {
        try
        {
            anki::json result = anki::call("browse", { { "search", query } });
            brls::sync([this, token, result] {
                if (*token && onTop())
                    fill(result);
            });
        }
        catch (const anki::Error& e)
        {
            // An invalid search: Anki's message says what is wrong.
            std::string text = e.what();
            brls::sync([this, token, text] {
                if (!*token || !onTop())
                    return;
                brls::Application::giveFocus(searchCell); // before deleting the rows
                results->clearViews();
                rowCards = anki::json::array();
                countLabel->setText(text);
            });
        }
    });
}

void BrowserActivity::fill(const anki::json& result)
{
    loaded      = true;
    int total   = result.value("total", 0);
    int shown   = (int)result["cards"].size();
    countLabel->setText(shown < total ? brls::getStr("ankinx/browser/count_some", std::to_string(shown),
                                                     std::to_string(total))
                                      : brls::getStr(total == 1 ? "ankinx/browser/count_one" : "ankinx/browser/count",
                                                     std::to_string(total)));
    // The same cards (back from a preview): update the rows in place. Deleting
    // them would delete the focused one, which borealis still points to.
    const anki::json& cards = result["cards"];
    bool same               = cards.size() == rowCards.size();
    for (size_t i = 0; same && i < cards.size(); i++)
        same = cards[i]["card_id"] == rowCards[i]["card_id"];
    rowCards = cards;
    if (same)
    {
        for (size_t i = 0; i < cards.size(); i++)
            ((brls::DetailCell*)results->getChildren()[i])->setDetailText(rowDetail(cards[i]));
        return;
    }
    brls::Application::giveFocus(searchCell);
    results->clearViews();
    for (size_t i = 0; i < cards.size(); i++)
    {
        auto* row = new brls::DetailCell();
        // (a long text ends in "..." instead of running into the deck)
        row->title->setShrink(1);
        row->detail->setMaxWidth(DECK_W);
        row->setText(cards[i].value("text", ""));
        row->setDetailText(rowDetail(cards[i]));
        // The preview starts from the row's current flag and suspension.
        row->registerClickAction([this, i](brls::View*) {
            const anki::json& card = rowCards[i];
            brls::Application::pushActivity(new PreviewActivity(card["card_id"].get<int64_t>(), card.value("flag", 0),
                                                                card.value("suspended", false)));
            return true;
        });
        results->addView(row);
    }
}

// ----- Preview ----------------------------------------------------------------

PreviewActivity::PreviewActivity(int64_t cardId, int flag, bool suspended)
    : cardId(cardId)
    , flag(flag)
    , suspended(suspended)
{
}

PreviewActivity::~PreviewActivity()
{
    *alive = false;
    audio::stop();
}

brls::View* PreviewActivity::createContentView()
{
    view = new CardView();
    view->setGrow(1.0f);
    view->setMarginLeft(24);
    view->setMarginRight(24);
    frame = new brls::AppletFrame(view);
    frame->setTitle("ankinx/browser/preview"_i18n);
    return frame;
}

void PreviewActivity::onContentAvailable()
{
    app::hideStatus(frame);
    view->setOnLink([this](const std::string& url) { followLink(url); });
    frame->registerAction("ankinx/review/flag"_i18n, brls::BUTTON_X, [this](brls::View*) {
        std::vector<std::string> names;
        for (int f = 0; f <= 7; f++)
            names.push_back(flagName(f));
        auto* dropdown = new brls::Dropdown(
            "ankinx/review/flag"_i18n, names,
            [this, token = alive](int chosen) {
                if (*token && chosen >= 0 && chosen <= 7)
                    act("flag", { { "flag", chosen } }, brls::getStr("ankinx/review/flag_set", flagName(chosen)));
            },
            flag);
        brls::Application::pushActivity(new brls::Activity(app::withoutStatus(dropdown)));
        return true;
    });
    updateHints();

    brls::async([this, token = alive, id = cardId] {
        try
        {
            std::string dir  = anki::call("status")["media_dir"].get<std::string>();
            anki::json card = anki::call("preview_card", { { "card_id", id }, { "night_mode", card_document::nightMode() } });
            brls::sync([this, token, dir, card] {
                if (!*token)
                    return;
                mediaDir = dir;
                answerAv = card["answer_av"];
                view->setMediaDir(dir);
                view->setOcclusions(occlusionsFor(card, "answer"));
                body      = card.value("answer", "");
                css       = card.value("css", "");
                bodyClass = card.value("body_class", "card");
                // Its scripts, as when studying (off in Settings > Study: none).
                std::string question = card.value("question", "");
                if (settings::cardScripts() && CardScript::wanted(question + body))
                {
                    page         = std::make_unique<CardPage>(view, css, dir);
                    page->onLink = [this](const std::string& url) { followLink(url); };
                    page->show(question, body, bodyClass);
                }
                else
                    view->setHtml(card_document::build(body, css, bodyClass));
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

void PreviewActivity::followLink(const std::string& url)
{
    if (url.rfind("anki-hint:", 0) == 0)
    {
        if (page)
            return page->revealHint(url.substr(10));
        card_document::revealHint(body, url.substr(10));
        view->setHtml(card_document::build(body, css, bodyClass), true);
        return;
    }
    // "playsound:a:0": the answer side's first sound.
    if (url.rfind("playsound:", 0) != 0)
        return;
    int index = std::atoi(url.c_str() + 12);
    if (index < 0 || index >= (int)answerAv.size() || answerAv[index].value("kind", "") != "sound")
        return;
    audio::play({ mediaDir + "/" + answerAv[index]["file"].get<std::string>() });
}

// Y suspends or unsuspends, so its hint says which.
void PreviewActivity::updateHints()
{
    if (suspendAction >= 0)
        frame->unregisterAction(suspendAction);
    suspendAction = frame->registerAction(suspended ? "ankinx/browser/unsuspend"_i18n : "ankinx/review/suspend_card"_i18n,
                          brls::BUTTON_Y, [this](brls::View*) {
                              if (suspended)
                                  act("unsuspend", anki::json::object(), "ankinx/browser/unsuspended"_i18n);
                              else
                                  act("suspend_card", anki::json::object(), "ankinx/review/suspended_card"_i18n);
                              return true;
                          });
    brls::Application::getGlobalHintsUpdateEvent()->fire();
}

void PreviewActivity::act(const std::string& action, anki::json args, const std::string& done)
{
    args["card_id"] = cardId;
    args["action"]  = action;
    brls::async([this, args, done, token = alive] {
        try
        {
            anki::call("card_action", args);
            brls::sync([this, token, args, done] {
                if (!*token)
                    return;
                if (args["action"] == "flag")
                    flag = args["flag"].get<int>();
                else
                {
                    suspended = args["action"] == "suspend_card";
                    updateHints();
                }
                brls::Application::notify(done);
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
