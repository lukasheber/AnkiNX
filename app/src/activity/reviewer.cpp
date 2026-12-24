#include "activity/reviewer.hpp"

#include "app.hpp"
#include "util/audio.hpp"
#include "util/card_document.hpp"
#include "util/controls.hpp"
#include "util/keyboard.hpp"
#include "util/occlusions.hpp"
#include "util/rumble.hpp"
#include "util/settings.hpp"
#include "util/update.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <memory>

#include <sys/stat.h>

using namespace brls::literals;

namespace
{

using card_document::nightMode;
using card_document::NIGHT_CSS;

std::string escapeHtml(const std::string& text)
{
    std::string out;
    for (char c : text)
    {
        switch (c)
        {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}

// Ease button glyphs from the Switch's shared symbol font (as in borealis hints).
const char* EASE_KEYS[4]   = { "ankinx/review/again", "ankinx/review/hard", "ankinx/review/good",
                               "ankinx/review/easy" };


// Material icons (resources/material): star, more_horiz. (The flag is a
// coloured dot: Material's flag codepoint is taken by the Switch symbol font.)
const char* ICON_STAR = "\xEE\xA0\xB8";
// brush, not gesture (U+E155): the Switch font has its own glyphs there.
const char* ICON_DRAW   = "\xEE\x8E\xAE"; // brush: drawing (whiteboard)
const char* ICON_CLEAR  = "\xEE\x94\xBC"; // layers_clear: clear the drawing

// Anki's flag colours, 1 (red) to 7 (purple).
NVGcolor flagColor(int flag)
{
    static const NVGcolor colors[8] = { nvgRGB(0, 0, 0),       nvgRGB(239, 83, 80),  nvgRGB(255, 167, 38),
                                        nvgRGB(102, 187, 106), nvgRGB(66, 165, 245), nvgRGB(240, 98, 146),
                                        nvgRGB(38, 198, 218),  nvgRGB(171, 71, 188) };
    return colors[std::clamp(flag, 0, 7)];
}

std::string flagName(int flag) { return brls::getStr("ankinx/review/flags/" + std::to_string(std::clamp(flag, 0, 7))); }

// Card info --------------------------------------------------------------

std::string date(int64_t secs)
{
    std::time_t t = (std::time_t)secs;
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d", std::localtime(&t));
    return buf;
}

// A time span as Anki writes it in card info: 45s, 12m, 3h, 21d, 2.5mo, 1.2y.
std::string span(double secs)
{
    char buf[32];
    if (secs < 60)
        std::snprintf(buf, sizeof buf, "%.0fs", secs);
    else if (secs < 3600)
        std::snprintf(buf, sizeof buf, "%.0fm", secs / 60);
    else if (secs < 86400)
        std::snprintf(buf, sizeof buf, "%.0fh", secs / 3600);
    else if (secs < 86400 * 30)
        std::snprintf(buf, sizeof buf, "%.0fd", secs / 86400);
    else if (secs < 86400 * 365)
        std::snprintf(buf, sizeof buf, "%.1fmo", secs / (86400 * 30.0));
    else
        std::snprintf(buf, sizeof buf, "%.1fy", secs / (86400 * 365.0));
    return buf;
}

std::string cardInfoHtml(const anki::json& info)
{
    auto t = [](const char* key) { return escapeHtml(brls::getStr(std::string("ankinx/card_info/") + key)); };
    std::string rows;
    auto row = [&](const char* key, const std::string& value) {
        if (!value.empty())
            rows += "<tr><th>" + t(key) + "</th><td>" + escapeHtml(value) + "</td></tr>";
    };
    auto when = [&](const char* field) { return info[field].is_number() ? date(info[field].get<int64_t>()) : ""; };
    row("added", when("added"));
    row("first_review", when("first_review"));
    row("latest_review", when("latest_review"));
    row("due", when("due_date"));
    if (info["due_position"].is_number())
        row("position", std::to_string(info["due_position"].get<int>()));
    if (info.value("interval", 0) > 0)
        row("interval", span(info["interval"].get<double>() * 86400));
    if (info.value("ease", 0) > 0)
        row("ease", std::to_string(info["ease"].get<int>() / 10) + "%");
    char buf[32];
    if (info["stability"].is_number())
    {
        row("stability", span(info["stability"].get<double>() * 86400));
        // FSRS difficulty runs 1-10; Anki shows it as a percentage.
        std::snprintf(buf, sizeof buf, "%.0f%%", (info["difficulty"].get<double>() - 1) / 9 * 100);
        row("difficulty", buf);
    }
    if (info["retrievability"].is_number())
    {
        std::snprintf(buf, sizeof buf, "%.0f%%", info["retrievability"].get<double>() * 100);
        row("retrievability", buf);
    }
    row("reviews", std::to_string(info.value("reviews", 0)));
    row("lapses", std::to_string(info.value("lapses", 0)));
    if (info.value("reviews", 0) > 0)
    {
        row("average_time", span(info.value("average_secs", 0.0)));
        row("total_time", span(info.value("total_secs", 0.0)));
    }
    row("card_type", info.value("card_type", ""));
    row("note_type", info.value("notetype", ""));
    row("deck", info.value("deck", ""));
    row("preset", info.value("preset", ""));
    row("card_id", std::to_string(info.value("card_id", (int64_t)0)));
    row("note_id", std::to_string(info.value("note_id", (int64_t)0)));

    std::string html = "<table class=\"facts\">" + rows + "</table>";
    const anki::json& revlog = info["revlog"];
    if (!revlog.is_array() || revlog.empty())
        return html + "<p>" + t("no_reviews") + "</p>";
    // Newest first, as in Anki.
    html += "<table class=\"revlog\"><tr><th>" + t("date") + "</th><th>" + t("type") + "</th><th>" + t("rating") +
            "</th><th>" + t("interval") + "</th><th>" + t("ease") + "</th><th>" + t("time") + "</th></tr>";
    static const char* RATING_COLORS[5] = { "inherit", "#e53935", "#757575", "#43a047", "#1e88e5" };
    for (const anki::json& r : revlog)
    {
        int kind   = std::clamp(r.value("kind", 0), 0, 5);
        int rating = std::clamp(r.value("rating", 0), 0, 4);
        int ease   = r.value("ease", 0);
        html += "<tr><td>" + date(r.value("time", (int64_t)0)) + "</td><td>" +
                t(("kinds/" + std::to_string(kind)).c_str()) + "</td><td style=\"color:" + RATING_COLORS[rating] +
                "\">" + (rating ? std::to_string(rating) : "") + "</td><td>" +
                (r.value("interval_secs", 0) > 0 ? span(r["interval_secs"].get<double>()) : "") + "</td><td>" +
                (ease > 0 ? std::to_string(ease / 10) + "%" : "") + "</td><td>" +
                span(r.value("taken_secs", 0.0)) + "</td></tr>";
    }
    return html + "</table>";
}

const char* CARD_INFO_CSS = R"CSS(
body { margin: 24px; font-size: 20px; }
table { border-collapse: collapse; margin: 0 auto 24px auto; }
th, td { padding: 6px 14px; text-align: left; }
.facts th { color: #888888; font-weight: normal; }
.revlog th { color: #888888; font-weight: normal; border-bottom: 1px solid #888888; }
.revlog td { border-bottom: 1px solid #dddddd; }
.nightMode .revlog td { border-bottom-color: #444444; }
p { text-align: center; color: #888888; }
)CSS";

} // namespace

ReviewerActivity::ReviewerActivity(int64_t deckId, std::string deckName)
    : deckId(deckId)
    , deckName(std::move(deckName))
{
    update::setStudying(true); // an update's download holds meanwhile
}

ReviewerActivity::~ReviewerActivity()
{
    *alive = false;
    if (screenSubscribed)
        brls::Application::getWindowSizeChangedEvent()->unsubscribe(screenChange);
    audio::stop();
    update::setStudying(false);
}

// Larger card text on a TV (Settings > Study), read from across the room;
// borealis resizes the window when the console is docked or undocked.
void ReviewerActivity::applyScreenScale()
{
    cardView->setScreenScale(app::isHandheld() ? 1.0f : settings::tvCardScale());
}

void ReviewerActivity::onUi(std::shared_ptr<bool> token, std::function<void()> f)
{
    brls::sync([token, f] {
        if (*token)
            f();
    });
}

void ReviewerActivity::onContentAvailable()
{
    frame->setTitle(deckName);
    app::hideStatus(frame); // no + to quit while studying (B goes back to the decks)
    // The card's own edge separates it from the header: no rule above it.
    if (auto* header = frame->getView("brls/applet_frame/header"))
        header->setLineBottom(0);
    // No footer, to give the card the room: the button hints go on the right
    // of the header, beside the deck name (tappable, as in the footer).
    if (auto* hintBox = dynamic_cast<brls::Box*>(frame->getView("brls/applet_frame/hint_box")))
    {
        hintBox->setMarginTop(0);
        hintBox->setAlignSelf(brls::AlignSelf::CENTER);
        hintBox->setAlignItems(brls::AlignItems::CENTER);
        auto* hints = new brls::Hints();
        hints->setAddUnableAButtonAction(false); // no greyed "A OK" when A does nothing
        hintBox->addView(hints);
        hintBox->setShrink(0);
        // A long deck name ends in "..." instead of running under the hints.
        if (auto* title = dynamic_cast<brls::Label*>(frame->getView("brls/applet_frame/title_label")))
        {
            title->setSingleLine(true);
            if (auto* titleBox = dynamic_cast<brls::Box*>(title->getParent()))
            {
                titleBox->setShrink(1);
                titleBox->setMarginRight(24);
                // A second, smaller line under the deck name, as on the deck
                // list: the counts, timer, flag and mark, always in the same
                // place whatever the name's length. The card starts right
                // under the header.
                titleBox->setAxis(brls::Axis::COLUMN);
                titleBox->setJustifyContent(brls::JustifyContent::CENTER);
                titleBox->setAlignItems(brls::AlignItems::STRETCH);
                titleBox->setPaddingTop(0);
                titleBox->setPaddingBottom(0);
                title->setMarginTop(0);
                title->setFontSize(24); // the card is the focus here, not the deck
                if (auto* holder = dynamic_cast<brls::Box*>(headerInfo->getParent()))
                    holder->removeView(headerInfo, false);
                headerInfo->setMarginTop(8); // clear of the name's descenders (g, p, y)
                headerInfo->setVisibility(brls::Visibility::VISIBLE);
                titleBox->addView(headerInfo);
            }
        }
    }
    showAnswerLabel->setText(std::string("  ") + "ankinx/review/show_answer"_i18n);

    for (int ease = 1; ease <= 4; ease++)
    {
        auto* box = (brls::Box*)this->getView("ease" + std::to_string(ease));
        box->addGestureRecognizer(new brls::TapGestureRecognizer(box, [this, ease] { answer(ease); }));
    }
    showAnswerBox->addGestureRecognizer(new brls::TapGestureRecognizer(showAnswerBox, [this] { showAnswer(); }));
    markIcon->setText(ICON_STAR);
    // (a deeper amber on the light theme, where the dark theme's yellow is faint)
    if (brls::Application::getThemeVariant() != brls::ThemeVariant::DARK)
        markIcon->setTextColor(nvgRGB(205, 135, 0));
    cardView->setRoundedCorners(12);
    penIcon->setText(ICON_DRAW);
    penLabel->setText("ankinx/review/draw"_i18n);
    clearIcon->setText(ICON_CLEAR);
    clearLabel->setText("ankinx/review/clear_drawing"_i18n);
    clearButton->setBorderColor(nvgRGB(140, 140, 140));
    clearIcon->setTextColor(nvgRGB(140, 140, 140));
    clearLabel->setTextColor(nvgRGB(140, 140, 140));
    setWhiteboard(false);
    // A tap gives focus to what was tapped: hand it back to the card, whose
    // D-pad scrolling and highlight depend on it.
    penTarget->addGestureRecognizer(new brls::TapGestureRecognizer(penTarget, [this] {
        setWhiteboard(!cardView->getWhiteboard());
        brls::Application::giveFocus(cardView);
    }));
    clearTarget->addGestureRecognizer(new brls::TapGestureRecognizer(clearTarget, [this] {
        cardView->clearWhiteboard();
        brls::Application::giveFocus(cardView);
    }));

    // A tap on the question shows the answer. On the answer, Settings > Study
    // "Tap the answer" (off by default) answers by where the tap lands: left
    // third Again and right third Good, or four columns Again to Easy.
    cardView->setOnTap([this](float across) {
        if (state == State::Question)
        {
            showAnswer();
            return;
        }
        anki::json zones = settings::get("tap_zones");
        if (zones == "sides")
        {
            if (across < 1.0f / 3)
                answer(1);
            else if (across > 2.0f / 3)
                answer(3);
        }
        else if (zones == "four")
            answer(1 + std::clamp(static_cast<int>(across * 4), 0, 3));
    });
    // Settings > Study, "Swipe to answer" (off by default, as in AnkiDroid):
    // ← Again, ↓ Hard, → Good, ↑ Easy on the answer side.
    cardView->setOnSwipe([this](CardView::Swipe swipe) {
        if (state != State::Answer || settings::get("swipe_answers") != true)
            return;
        switch (swipe)
        {
            case CardView::Swipe::Left: answer(1); break;
            case CardView::Swipe::Down: answer(2); break;
            case CardView::Swipe::Right: answer(3); break;
            case CardView::Swipe::Up: answer(4); break;
        }
    });
    // Taps on card elements go to the card's page first (handlers, then
    // what the element does: links, checkboxes, labels...).
    cardView->setOnElementTap([this](int serial, float x, float y) {
        if (!script)
            return false;
        auto start   = std::chrono::steady_clock::now();
        bool handled = script->tap(serial, x, y);
        afterScript();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        CardScript::log(0, "tap handled in " + std::to_string(ms) + " ms" + (handled ? "" : " (not by the card)"));
        return handled;
    });
    cardView->setOnLink([this](const std::string& url) { followLink(url); });

    // The deck's card zoom from the last session (stick presses change it).
    anki::json zooms = settings::get("zoom");
    if (zooms.is_object() && zooms[std::to_string(deckId)].is_number())
        cardView->setZoom(zooms[std::to_string(deckId)].get<float>());
    applyScreenScale();
    screenChange = brls::Application::getWindowSizeChangedEvent()->subscribe([this] { applyScreenScale(); });
    screenSubscribed = true;

    // Buttons follow the bindings of the controller layout in use
    // (util/controls); see onButton and refreshControls.
    refreshControls();

    // Media folder for images and audio, then the first card.
    brls::async([this, token = alive, id = deckId] {
        try
        {
            anki::json status = anki::call("status");
            std::string dir   = status["media_dir"].get<std::string>();
            anki::call("select_deck", { { "deck_id", id } });
            onUi(token, [this, dir] {
                mediaDir = dir;
                cardView->setMediaDir(dir);
                loadNext();
            });
        }
        catch (const anki::Error& e)
        {
            std::string text = e.what();
            onUi(token, [this, text] { showError(text); });
        }
    });
}

void ReviewerActivity::loadNext()
{
    state = State::Loading;
    audio::stop();
    bool night = nightMode();
    int generation = ++loadGeneration;
    // "Loading the next card" only when it is slow: most cards come within
    // 1.5 s (RWKV's included), and a message that flashes is distracting.
    brls::delay(1600, [this, token = alive, generation] {
        if (*token && state == State::Loading && generation == loadGeneration && !rwkvWaiting)
            showLoading();
    });
    brls::async([this, night, token = alive] {
        try
        {
            auto start      = std::chrono::steady_clock::now();
            anki::json next = anki::call("next_card", { { "night_mode", night } });
            brls::Logger::info("next card from the collection: {} ms",
                               std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
            onUi(token, [this, next] {
                card        = next;
                rwkvWaiting = card.contains("rwkv_loading");
                if (rwkvWaiting)
                    showRwkvWait(card["rwkv_loading"]);
                else if (card["done"].get<bool>())
                    showDone();
                else
                {
                    showQuestion();
                    checkRwkvSpeed();
                }
                timingAnswer = false;
            });
            // RWKV-Instant: the queue re-scoring the last answer left for later
            // (the preset's "Precompute next card", off by default), done
            // while this card is shown. The next answer waits only if sooner.
            if (!next["done"].get<bool>() && !next.contains("rwkv_loading"))
            {
                try
                {
                    anki::json refresh = anki::call("rwkv_refresh");
                    if (refresh.value("refreshed", false))
                    {
                        brls::Logger::info("RWKV queue re-scored while the card is shown: {} ms",
                                           refresh.value("ms", 0));
                        // (an answer given before this time waited for it)
                        onUi(token, [this, end = std::chrono::steady_clock::now()] { refreshedAt = end; });
                    }
                }
                catch (const anki::Error& e)
                {
                    // (the next queue build re-scores instead)
                    brls::Logger::warning("RWKV queue re-scoring: {}", e.what());
                }
            }
        }
        catch (const anki::Error& e)
        {
            std::string text = e.what();
            onUi(token, [this, text] { showError(text); });
        }
    });
}

void ReviewerActivity::checkRwkvSpeed()
{
    const anki::json instant = card.value("rwkv_instant", anki::json());
    if (!timingAnswer || !instant.is_object() || settings::get("rwkv_speed_offer") == false)
        return;
    // RWKV's part of the wait since the answer: the queue rebuilt for this
    // card (its re-score, with Precompute off), and the re-score of the
    // previous card still running when the answer was given (with it on).
    // Not the card's rendering or drawing, which RWKV's options don't change.
    long rwkvMs = instant.value("queue_ms", 0L);
    if (refreshedAt > answeredAt)
        rwkvMs += (long)std::chrono::duration_cast<std::chrono::milliseconds>(refreshedAt - answeredAt).count();
    rwkv_speed::Offer offer =
        rwkvSpeed.next(rwkvMs, instant.value("precompute", false), instant.value("approximate", false));
    if (offer != rwkv_speed::Offer::None)
        offerRwkvSpeed(offer, rwkvSpeed.averageMs());
}

// The desktop's own preset options, offered with what they change; turned on
// only when asked (they sync, so the desktop gets them too).
void ReviewerActivity::offerRwkvSpeed(rwkv_speed::Offer offer, long averageMs)
{
    bool precompute = offer == rwkv_speed::Offer::Precompute;
    brls::Logger::info("RWKV-Instant slow: {} ms per answer, offering {}", averageMs,
                       precompute ? "precompute" : "approximate updates");
    char seconds[16];
    std::snprintf(seconds, sizeof seconds, "%.1f", averageMs / 1000.0);
    auto* dialog = app::longTextDialog(brls::getStr(
        precompute ? "ankinx/review/rwkv_slow_precompute" : "ankinx/review/rwkv_slow_approximate", seconds));
    std::string option = precompute ? "rwkv_precompute_next_card" : "rwkv_candidate_refresh";
    dialog->addButton("ankinx/review/rwkv_slow_turn_on"_i18n, [option, id = deckId, token = alive] {
        brls::async([option, id, token] {
            std::string done = "ankinx/review/rwkv_slow_done"_i18n;
            try
            {
                anki::call("set_deck_options", { { "deck_id", id }, { "values", { { option, true } } } });
            }
            catch (const anki::Error& e)
            {
                done = e.what();
            }
            onUi(token, [done] { brls::Application::notify(done); });
        });
    });
    dialog->addButton("ankinx/review/rwkv_slow_not_now"_i18n, [] {});
    dialog->addButton("ankinx/review/rwkv_slow_never"_i18n, [] { settings::set("rwkv_speed_offer", false); });
    dialog->open();
}

std::string ReviewerActivity::documentFor(const std::string& body) const
{
    // With scripts, the page's own tags (scripts may change them) and the CSS
    // they added to its <head>.
    if (script)
        return card_document::build(body, card.value("css", "") + "\n" + scriptCss, scriptPage);
    return card_document::build(body, card.value("css", ""), card.value("body_class", "card"));
}

void ReviewerActivity::followLink(const std::string& url)
{
    if (url.rfind("anki-hint:", 0) == 0)
        return revealHint(url.substr(10));
    if (url == "anki-typeans:")
        return typeAnswer();
    // "playsound:q:0" -> the first audio tag of the question side.
    if (url.rfind("playsound:", 0) != 0)
        return;
    std::string side       = url.substr(10, 1);
    int index              = std::atoi(url.c_str() + 12);
    const anki::json& tags = card[side == "q" ? "question_av" : "answer_av"];
    if (index >= 0 && index < (int)tags.size())
        playAudio(anki::json::array({ tags[index] }));
}

// Controller path for hint fields: reveal every hint on the current side.
void ReviewerActivity::revealAllHints()
{
    const std::string marker = "href=\"anki-hint:";
    std::vector<std::string> ids;
    for (size_t at = shownBody.find(marker); at != std::string::npos; at = shownBody.find(marker, at + 1))
    {
        size_t start = at + marker.size();
        size_t end   = shownBody.find('"', start);
        if (end != std::string::npos)
            ids.push_back(shownBody.substr(start, end - start));
    }
    for (const auto& id : ids)
        revealHint(id);
}

// What Anki's hint-field onclick script does: hide the link, show the div.
void ReviewerActivity::revealHint(const std::string& id)
{
    if (script)
    {
        // The card's DOM is the source of truth while scripts run.
        script->eval("(function(){var l=document.querySelector('a[href=\"anki-hint:" + id +
                     "\"]');if(l)l.style.display='none';var d=document.getElementById('" + id +
                     "');if(d)d.style.display='block';})()");
        afterScript();
        return;
    }
    auto replace = [this](const std::string& from, const std::string& to) {
        size_t at = shownBody.find(from);
        if (at != std::string::npos)
            shownBody.replace(at, from.size(), to);
    };
    replace("href=\"anki-hint:" + id + "\"", "href=\"anki-hint:" + id + "\" style=\"display: none\"");
    replace("id=\"" + id + "\" class=hint style=\"display: none\"", "id=\"" + id + "\" class=hint");
    cardView->setHtml(documentFor(shownBody), true);
}

void ReviewerActivity::showQuestion()
{
    state = State::Question;
    typed.clear();
    cardView->clearWhiteboard(); // a new card: a clean whiteboard (it stays on)
    updateCounts(card["counts"], card.value("queue", ""));
    shownBody = questionBody();
    startScripts();
    runScripts();
    cardView->setOcclusions(occlusionsFor(card, "question"));
    cardView->setMasksHidden(false);
    cardView->setHtml(documentFor(shownBody));
    setBar(false);
    showCardState();
    if (card.value("autoplay", true)) // deck option "Don't play audio automatically"
        playAudio(card["question_av"]);
    startTimer();
    scheduleAdvance();
    runCustomScheduling();
}

// Mark of the shown card in the header; its flag as a band along the card's
// top edge, as AnkiDroid colours the card's top.
void ReviewerActivity::showCardState()
{
    bool shown = state == State::Question || state == State::Answer;
    int flag   = shown ? card.value("flag", 0) : 0;
    bool mark  = shown && card.value("marked", false);
    cardView->setTopBand(flag ? flagColor(flag) : nvgRGBA(0, 0, 0, 0), flag ? 5 : 0);
    markIcon->setVisibility(mark ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
    // The whiteboard needs the touchscreen; off until Settings > Study shows it.
    bool pen = shown && app::isHandheld() && settings::get("draw_button") == true;
    if (!pen && cardView->getWhiteboard())
        setWhiteboard(false);
    penTarget->setVisibility(pen ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
    cardView->setBottomInset(pen ? 48 : 0); // (the Draw pill: 34 px high, 8 above the edge)
}

// As AnkiDroid's whiteboard: drawing over the card (touch), kept until the
// next card. A mode, so it looks like one: Draw is filled while on and the
// card gets a blue outline (the whole card is the canvas); the first time,
// a notice says so.
void ReviewerActivity::setWhiteboard(bool on)
{
    static const NVGcolor BLUE = nvgRGB(59, 130, 246);
    static bool explained      = false;
    cardView->setWhiteboard(on);
    // Off, an outline in grey (on light and dark cards alike), not to pull the
    // eye from the card; on, filled.
    static const NVGcolor GREY = nvgRGB(140, 140, 140);
    penButton->setBackgroundColor(on ? BLUE : nvgRGBA(0, 0, 0, 0));
    penButton->setBorderColor(on ? BLUE : GREY);
    penIcon->setTextColor(on ? nvgRGB(255, 255, 255) : GREY);
    penLabel->setTextColor(on ? nvgRGB(255, 255, 255) : GREY);
    cardView->setOutline(BLUE, on ? 3 : 0);
    clearTarget->setVisibility(on ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
    if (on && !explained)
    {
        explained = true;
        drawHintLabel->setText("ankinx/review/draw_hint"_i18n);
        drawHint->setVisibility(brls::Visibility::VISIBLE);
        brls::delay(3500, [this, token = alive] {
            if (*token)
                drawHint->setVisibility(brls::Visibility::GONE);
        });
    }
    if (!on)
        drawHint->setVisibility(brls::Visibility::GONE);
}

void ReviewerActivity::setZoom(float zoom)
{
    cardView->setZoom(zoom);
    anki::json zooms = settings::get("zoom");
    if (!zooms.is_object())
        zooms = anki::json::object();
    zooms[std::to_string(deckId)] = cardView->getZoom(); // as clamped by the view
    settings::set("zoom", zooms);
}

// Whether replay has something to play on the side shown (sound files; TTS
// tags aren't played).
bool ReviewerActivity::sideHasAudio() const
{
    auto hasSound = [this](const char* key) {
        if (!card.contains(key) || !card[key].is_array())
            return false;
        for (const anki::json& tag : card[key])
            if (tag.value("kind", "") == "sound")
                return true;
        return false;
    };
    if (state != State::Answer)
        return hasSound("question_av");
    // The answer side's replay includes the question's audio (see replay).
    return hasSound("answer_av") || (!card.value("skip_question_on_replay", false) && hasSound("question_av"));
}

bool ReviewerActivity::menuAvailable() const
{
    return (state == State::Question || state == State::Answer) && card.contains("card_id");
}

void ReviewerActivity::openCardMenu()
{
    using Item = std::pair<std::string, std::function<void()>>;
    int64_t cardId = card["card_id"].get<int64_t>();
    // No auto advance under the menu (it resumes on the next side).
    ++advanceGeneration;
    std::vector<Item> items = {
        // Material's chevron_right: the console's font has no U+25B8 (▸)
        { "ankinx/review/flag"_i18n + "  \xEE\x97\x8C", [this] { chooseFlag(); } },
        { card.value("marked", false) ? "ankinx/review/unmark"_i18n : "ankinx/review/mark"_i18n,
          [this] { cardAction("toggle_mark", anki::json::object(), ""); } },
        { "ankinx/review/bury_card"_i18n,
          [this] { cardAction("bury_card", anki::json::object(), "ankinx/review/buried_card"_i18n); } },
        { "ankinx/review/bury_note"_i18n,
          [this] { cardAction("bury_note", anki::json::object(), "ankinx/review/buried_note"_i18n); } },
        { "ankinx/review/suspend_card"_i18n,
          [this] { cardAction("suspend_card", anki::json::object(), "ankinx/review/suspended_card"_i18n); } },
        { "ankinx/review/suspend_note"_i18n,
          [this] { cardAction("suspend_note", anki::json::object(), "ankinx/review/suspended_note"_i18n); } },
        { "ankinx/review/forget"_i18n,
          [this] { cardAction("forget", anki::json::object(), "ankinx/review/forgotten"_i18n); } },
        { "ankinx/review/set_due"_i18n, [this] { setDueDate(); } },
        { "ankinx/review/card_info"_i18n, [this, cardId] { showCardInfo(cardId); } },
    };
    if (previousCardId)
        items.push_back({ "ankinx/review/previous_info"_i18n, [this, id = previousCardId] { showCardInfo(id); } });
    items.push_back({ "ankinx/review/redo"_i18n, [this] { redo(); } });
    // As Anki's "Auto Advance" toggle: only when the deck sets its times.
    if (canAutoAdvance() || autoAdvance)
        items.push_back({ autoAdvance ? "ankinx/review/advance_stop"_i18n : "ankinx/review/advance_start"_i18n, [this] {
                             autoAdvance = !autoAdvance;
                             brls::Application::notify(autoAdvance ? "ankinx/review/advance_on"_i18n
                                                                   : "ankinx/review/advance_off"_i18n);
                             scheduleAdvance();
                         } });

    std::vector<std::string> names;
    for (const Item& item : items)
        names.push_back(item.first);
    auto* dropdown = new brls::Dropdown("ankinx/review/card_menu"_i18n, names,
                                        [this, items, cardId, token = alive](int selected) {
                                            if (selected < 0 || selected >= (int)items.size())
                                                return;
                                            // After the menu has closed: some items open
                                            // another menu or the keyboard.
                                            // (for the card it was opened on: a card's
                                            // script can show another meanwhile)
                                            brls::sync([this, token, cardId, action = items[selected].second] {
                                                if (*token && card.value("card_id", (int64_t)0) == cardId)
                                                    action();
                                            });
                                        },
                                        -1); // (actions: none ticked, patches/borealis/0005)
    brls::Application::pushActivity(new brls::Activity(app::withoutStatus(dropdown)));
}

void ReviewerActivity::chooseFlag()
{
    if (!menuAvailable())
        return;
    std::vector<std::string> names;
    for (int flag = 0; flag <= 7; flag++)
        names.push_back(flagName(flag));
    auto* dropdown = new brls::Dropdown(
        "ankinx/review/flag"_i18n, names,
        [this, token = alive](int flag) {
            if (*token && flag >= 0 && flag <= 7 && menuAvailable())
                cardAction("flag", { { "flag", flag } }, brls::getStr("ankinx/review/flag_set", flagName(flag)));
        },
        card.value("flag", 0));
    brls::Application::pushActivity(new brls::Activity(app::withoutStatus(dropdown)));
}

// As Anki's "Set Due Date": days from today, a range, "!" to set the interval too.
void ReviewerActivity::setDueDate()
{
    if (!menuAvailable())
        return;
    keyboard::text("ankinx/review/due_prompt"_i18n, "", 20, [this, token = alive](const std::string& days) {
        if (*token && !days.empty() && menuAvailable())
            cardAction("set_due_date", { { "days", days } }, "ankinx/review/due_set"_i18n);
    });
}

void ReviewerActivity::cardAction(const std::string& action, anki::json args, const std::string& done)
{
    if (!menuAvailable())
        return;
    args["card_id"]  = card["card_id"];
    args["action"]   = action;
    bool staysShown  = action == "flag" || action == "toggle_mark";
    State before     = state;
    if (!staysShown)
    {
        state = State::Loading;
        ++loadGeneration; // (no "Loading" over a card that may stay)
        audio::stop();
    }
    brls::async([this, args, done, staysShown, before, token = alive] {
        try
        {
            anki::json result = anki::call("card_action", args);
            onUi(token, [this, args, result, done, staysShown] {
                if (!staysShown)
                {
                    brls::Application::notify(done);
                    loadNext();
                    return;
                }
                if (args["action"] == "flag")
                {
                    card["flag"] = args["flag"];
                    brls::Application::notify(done);
                }
                else
                {
                    card["marked"] = result.value("marked", false);
                    brls::Application::notify(card["marked"].get<bool>() ? "ankinx/review/marked"_i18n
                                                                         : "ankinx/review/unmarked"_i18n);
                }
                showCardState();
            });
        }
        catch (const anki::Error& e)
        {
            std::string text = e.what();
            onUi(token, [this, text, staysShown, before] {
                // (e.g. a due date that isn't one: the card stays, to try again)
                brls::Application::notify(text);
                if (staysShown)
                    return;
                state = before;
                if (timerLabel->getVisibility() == brls::Visibility::VISIBLE)
                    tickTimer(++timerGeneration);
                scheduleAdvance();
            });
        }
    });
}

// Anki's card info, laid out by a card view (HTML tables). B closes it.
void ReviewerActivity::showCardInfo(int64_t cardId)
{
    brls::async([cardId, token = alive] {
        try
        {
            anki::json info = anki::call("card_info", { { "card_id", cardId } });
            onUi(token, [info] {
                bool night       = nightMode();
                std::string html = std::string("<html><head><style>") + CARD_INFO_CSS + "</style>";
                if (night)
                    html += std::string("<style>") + NIGHT_CSS + "</style>";
                html += std::string("</head><body class=\"card") + (night ? " nightMode" : "") + "\">" +
                        cardInfoHtml(info) + "</body></html>";
                auto* view = new CardView();
                view->setGrow(1.0f);
                view->setHtml(html);
                auto* frame = new brls::AppletFrame(view);
                frame->setTitle("ankinx/review/card_info"_i18n);
                app::hideStatus(frame);
                brls::Application::pushActivity(new brls::Activity(frame));
            });
        }
        catch (const anki::Error& e)
        {
            std::string text = e.what();
            onUi(token, [text] { brls::Application::notify(text); });
        }
    });
}

// The replay button: let go within 400 ms to replay, keep holding for the card
// menu (docs/ux-plan.md). The button state is polled; actions only see presses.
void ReviewerActivity::pressReplay(brls::ControllerButton button)
{
    int generation = ++holdGeneration;
    auto start     = std::chrono::steady_clock::now();
    auto poll      = std::make_shared<std::function<void()>>();
    // The pending delay holds the poll alive; the poll only refers to itself weakly.
    *poll = [this, token = alive, generation, button, start, weak = std::weak_ptr<std::function<void()>>(poll)] {
        if (!*token || generation != holdGeneration)
            return;
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        if (!brls::Application::getControllerState().buttons[button])
            replay();
        else if (ms.count() >= 400)
        {
            if (menuAvailable())
                openCardMenu();
        }
        else if (auto again = weak.lock())
            brls::delay(30, [again] { (*again)(); });
    };
    brls::delay(30, [poll] { (*poll)(); });
}

// A new card: a page for its scripts if either side has some (and they're on
// in Settings > Study). One page per card, as Anki keeps the page between
// question and answer.
void ReviewerActivity::startScripts()
{
    script.reset();
    scriptGeneration++;
    std::string sides = card.value("question", "") + card.value("answer", "");
    if (!settings::cardScripts() || !CardScript::wanted(sides))
        return;
    script = spareScript ? std::move(spareScript) : makeScript();
}

// The next card's page, made while this answer is read: making one takes a
// moment (tens of milliseconds on the console), better spent here than
// between cards. Only when this card has scripts (its deck likely does).
void ReviewerActivity::prepareScript()
{
    if (!script || spareScript)
        return;
    brls::delay(300, [this, token = alive] {
        if (*token && !spareScript && settings::cardScripts())
            spareScript = makeScript();
    });
}

std::unique_ptr<CardScript> ReviewerActivity::makeScript()
{
    static const std::string runtime = [] {
        std::ifstream in(BRLS_ASSET("script/runtime.js"), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }();
    CardScript::Host host;
    // The page's layout questions are answered by laying it out as it is drawn.
    host.layout = [this](const std::string& body, const std::string& page, const std::string& css, bool variables) {
        return cardView->measure(card_document::build(body, card.value("css", "") + "\n" + css, page), variables);
    };
    host.viewport = [this] {
        return CardScript::Viewport { cardView->cssWidth(), cardView->cssHeight(), cardView->cssScroll(), cardView->pixelRatio() };
    };
    host.scrollTo = [this](float y) { cardView->scrollToCss(y); };
    // Custom scheduling: the shown card's states, and those its code hands back.
    host.schedulingStates = [this] {
        auto it = card.find("scheduling");
        return it != card.end() && it->is_object() ? it->dump() : std::string();
    };
    host.setSchedulingStates = [this](const std::string& key, const std::string& states) {
        if (!schedulingDone && key == schedulingKey)
            mutatedStates = states;
    };
    auto start = std::chrono::steady_clock::now();
    auto page  = std::make_unique<CardScript>(runtime, mediaDir, std::move(host));
    auto ms    = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    CardScript::log(0, "card page ready in " + std::to_string(ms) + " ms");
    return page;
}

// Show the side in shownBody on the card's page (its scripts run).
void ReviewerActivity::runScripts()
{
    if (!script)
        return;
    auto start = std::chrono::steady_clock::now();
    script->show(state == State::Answer, shownBody, card.value("body_class", "card"));
    brls::Logger::info("card scripts: {} ms",
                       std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
    shownBody       = script->html();
    scriptPage      = script->pageTags();
    scriptCss       = script->extraCss();
    afterScript();
}

// After the page ran (a tap, a timer, a hint): show its changes, schedule its
// next timer, and do what it asked.
void ReviewerActivity::afterScript()
{
    if (!script)
        return;
    std::string page      = script->pageTags();
    std::string css       = script->extraCss();
    bool styled           = page != scriptPage || css != scriptCss;
    scriptPage            = page;
    scriptCss             = css;
    if (script->dirty() || styled)
    {
        shownBody = script->html();
        cardView->setHtml(documentFor(shownBody), true);
    }
    scheduleTimers();
    // Next frame: this can run inside the card view's tap handling, and
    // showing the answer replaces its document.
    for (const std::string& command : script->takeCommands())
        brls::sync([this, token = alive, generation = scriptGeneration, command] {
            if (!*token || generation != scriptGeneration)
                return;
            // Anki's pycmd(): "ans" shows the answer, "ease1".."ease4" answer.
            if (command == "ans" && state == State::Question)
                showAnswer();
            else if (command.rfind("ease", 0) == 0 && state == State::Answer)
            {
                int ease = std::atoi(command.c_str() + 4);
                if (ease >= 1 && ease <= 4)
                    answer(ease);
            }
            else if (command.rfind("link:", 0) == 0)
                followLink(command.substr(5));
            else if (command.rfind("alert:", 0) == 0)
                brls::Application::notify(command.substr(6));
            else if (command.rfind("play:", 0) == 0)
            {
                // "play:<number>:<file>": the page is told when it stops
                // (later: a sound can stop inside the page's own tap)
                size_t colon = command.find(':', 5);
                if (colon == std::string::npos)
                    return;
                int play = std::atoi(command.c_str() + 5);
                audio::play({ mediaDir + "/" + command.substr(colon + 1) }, [this, token, generation, play](bool atEnd) {
                    brls::sync([this, token, generation, play, atEnd] {
                        if (!*token || !script || generation != scriptGeneration)
                            return;
                        script->played(play, atEnd);
                        afterScript();
                    });
                });
            }
            else if (command == "stop")
                audio::stop();
            else if (command.rfind("keyboard:", 0) == 0)
                typeIntoField(command.substr(9));
        });
}

// The keyboard of typed answers for a text field in the template that a tap
// focused ("keyboard:" command, a JSON description of the field); confirming
// hands the text to the page, which fills the field and presses Enter.
void ReviewerActivity::typeIntoField(const std::string& description)
{
    anki::json field = anki::json::parse(description, nullptr, false);
    if (!field.is_object() || !script)
        return;
    int serial         = field.value("serial", 0);
    std::string prompt = field.value("prompt", "");
    int maxLength      = field.value("maxLength", 0);
    keyboard::answer(prompt.empty() ? "ankinx/review/your_answer"_i18n : prompt, field.value("value", ""),
                     maxLength > 0 ? std::min(maxLength, 500) : 500,
                     [this, token = alive, generation = scriptGeneration, serial](const std::string& text) {
                         if (!*token || !script || generation != scriptGeneration)
                             return;
                         script->typed(serial, text);
                         afterScript();
                     },
                     kanaCard());
}

// One pending delay for the page's next timer; a later call replaces it.
void ReviewerActivity::scheduleTimers()
{
    int ms         = script->nextTimer();
    int generation = ++scriptTimerGeneration;
    if (ms < 0)
        return;
    brls::delay(ms, [this, token = alive, scripts = scriptGeneration, generation] {
        // Ignore timers of a card that has gone, or replaced by a later call.
        if (!*token || !script || scripts != scriptGeneration || generation != scriptTimerGeneration)
            return;
        script->runTimers();
        afterScript();
    });
}

// Custom scheduling (deck options > Advanced > Custom scheduling, for every
// deck), as Anki's reviewer runs it when a question is shown: the
// collection's code adjusts what each answer button does, and the card is
// answered with what it left. It runs on a page of its own with the question
// put on it as it is: the code can read the question, none of the card's own
// scripts run there, and what the code changes on the page isn't drawn.
void ReviewerActivity::runCustomScheduling()
{
    mutatedStates.clear();
    answerWaiting  = false;
    schedulingDone = true;
    std::string code = card.value("custom_scheduling", "");
    if (code.empty())
        return;
    if (!schedulingPage)
        schedulingPage = makeScript();
    // New for each card (as Anki's random key, which is per session): states a
    // late run for an earlier card hands back are ignored.
    schedulingKey   = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    schedulingDone  = false;
    schedulingStart = std::chrono::steady_clock::now();
    schedulingPage->place(questionBody(), card.value("body_class", "card"));
    if (!schedulingPage->mutateStates(schedulingKey, code))
        return finishCustomScheduling();
    afterCustomScheduling();
}

// After the custom scheduling code ran, or a timer on its page: done once the
// code has finished ("statesMutated") or handed states back, or when nothing
// will run on its page any more; else at its next timer.
void ReviewerActivity::afterCustomScheduling()
{
    bool settled = !mutatedStates.empty();
    for (const std::string& command : schedulingPage->takeCommands()) // the page is never shown: the rest go
        settled = settled || command == "statesMutated";
    if (schedulingDone)
        return;
    int ms = settled ? -1 : schedulingPage->nextTimer();
    if (ms < 0)
        return finishCustomScheduling();
    brls::delay(ms, [this, token = alive, key = schedulingKey] {
        if (!*token || schedulingDone || key != schedulingKey)
            return;
        schedulingPage->runTimers();
        afterCustomScheduling();
    });
}

// The custom scheduling code has finished: answering uses the states it
// handed back, and the answer buttons show their intervals.
void ReviewerActivity::finishCustomScheduling()
{
    if (schedulingDone)
        return;
    schedulingDone = true;
    if (state != State::Question) // the card has gone meanwhile
        return;
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - schedulingStart)
                  .count();
    anki::json states = anki::json::parse(mutatedStates, nullptr, false);
    bool applied      = false;
    if (states.is_object())
    {
        try
        {
            anki::json result = anki::call("set_scheduling_states", { { "card_id", card["card_id"] }, { "states", states } });
            card["buttons"]   = result["buttons"];
            // What the card's own scripts get from now on, as in Anki.
            card["scheduling"]["states"] = states;
            applied                      = true;
            CardScript::log(0, "custom scheduling ran in " + std::to_string(ms) + " ms");
        }
        catch (const anki::Error& e)
        {
            CardScript::log(2, std::string("custom scheduling: ") + e.what());
        }
    }
    // The code's own errors are in the log already.
    if (!applied && !schedulingWarned)
    {
        schedulingWarned = true;
        brls::Application::notify("ankinx/review/scheduling_failed"_i18n);
    }
    if (answerWaiting)
    {
        answerWaiting = false;
        showAnswer();
    }
}

// The question, with the answer box (type-answer cards) showing what was typed.
std::string ReviewerActivity::questionBody() const
{
    std::string body   = card["question"].get<std::string>();
    std::string marker = card.value("typed_marker", "");
    size_t at          = marker.empty() ? std::string::npos : body.find(marker);
    if (at != std::string::npos)
        body.replace(at, marker.size(),
                     typed.empty() ? "<span class=\"typeans-prompt\">" + escapeHtml("ankinx/review/type_answer"_i18n) +
                                         "</span>"
                                   : escapeHtml(typed));
    return body;
}

// Type the answer (Anki's answer box) with the keyboard chosen in Settings.
// Confirming shows the answer, compared with what was typed, as Enter does.
void ReviewerActivity::typeAnswer()
{
    if (state != State::Question || !card.value("type_answer", false))
        return;
    keyboard::answer(
        "ankinx/review/your_answer"_i18n, typed, 500,
        [this, token = alive](const std::string& text) {
            if (!*token || state != State::Question)
                return;
            typed = text;
            showAnswer();
        },
        kanaCard());
}

// Whether this card's typed answers are hiragana (its card type is chosen in
// Settings › Study › Hiragana keyboard).
bool ReviewerActivity::kanaCard() const
{
    return settings::kanaCardType(card.value("notetype_id", (int64_t)0), card.value("template_ord", 0));
}

void ReviewerActivity::showAnswer()
{
    if (state != State::Question)
        return;
    // As Anki, the answer waits for the custom scheduling code (code that
    // waits for a timer); here for 3 seconds at most, then without it.
    if (!schedulingDone)
    {
        if (answerWaiting)
            return;
        answerWaiting = true;
        brls::delay(3000, [this, token = alive, key = schedulingKey] {
            if (!*token || schedulingDone || key != schedulingKey)
                return;
            CardScript::log(1, "custom scheduling still running after 3 s: answering without it");
            finishCustomScheduling();
        });
        return;
    }
    state      = State::Answer;
    auto start = std::chrono::steady_clock::now();
    auto since = [](std::chrono::steady_clock::time_point t) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count();
    };
    shownBody = card["answer"].get<std::string>();
    if (card.value("type_answer", false) && !typed.empty())
    {
        try
        {
            shownBody = anki::call("type_answer", { { "typed", typed } })["answer"].get<std::string>();
        }
        catch (const anki::Error& e)
        {
            brls::Application::notify(e.what());
        }
    }
    auto compared = since(start);
    runScripts();
    prepareScript();
    auto scripted = since(start);
    cardView->setOcclusions(occlusionsFor(card, "answer"));
    cardView->setMasksHidden(false);
    cardView->setHtml(documentFor(shownBody));
    cardView->scrollToAnswerAfterLayout();
    brls::Logger::info("answer side: typed answer compared in {} ms, scripts done at {} ms, page set at {} ms", compared,
                       scripted, since(start));
    const anki::json& buttons = card["buttons"];
    for (int ease = 1; ease <= 4 && ease <= (int)buttons.size(); ease++)
        ((brls::Label*)this->getView("ease" + std::to_string(ease) + "Time"))
            ->setText(buttons[ease - 1].get<std::string>());
    setBar(true);
    if (card.value("autoplay", true))
        playAudio(card["answer_av"]);
    if (card["timing"].is_object() && card["timing"].value("stop_timer_on_answer", false))
        timerFrozen = true;
    scheduleAdvance();
}

void ReviewerActivity::answer(int ease)
{
    if (state != State::Answer)
        return;
    state = State::Loading;
    audio::stop();
    previousCardId = card.value("card_id", (int64_t)0);
    answeredAt     = std::chrono::steady_clock::now();
    timingAnswer   = true;
    if (settings::get("rumble") == true)
        rumble::pulse();
    brls::async([this, ease, token = alive] {
        try
        {
            auto start        = std::chrono::steady_clock::now();
            anki::json result = anki::call("answer", { { "ease", ease } });
            brls::Logger::info("answer saved: {} ms",
                               std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
            onUi(token, [this, result] {
                // As Anki: say when a card has become a leech.
                if (result.value("leech", false))
                {
                    auto* dialog = new brls::Dialog(result.value("suspended", false)
                                                        ? "ankinx/review/leech_suspended"_i18n
                                                        : "ankinx/review/leech"_i18n);
                    dialog->addButton("hints/ok"_i18n, [] {});
                    dialog->open();
                }
                loadNext();
            });
        }
        catch (const anki::Error& e)
        {
            std::string text = e.what();
            onUi(token, [this, text] { showError(text); });
        }
    });
}

void ReviewerActivity::undo() { undoOrRedo(false); }

void ReviewerActivity::redo() { undoOrRedo(true); }

void ReviewerActivity::undoOrRedo(bool redo)
{
    if (state == State::Loading)
        return;
    state = State::Loading;
    brls::async([this, redo, token = alive] {
        try
        {
            bool done = anki::call(redo ? "redo" : "undo")[redo ? "redone" : "undone"].get<bool>();
            onUi(token, [this, redo, done] {
                if (redo)
                    brls::Application::notify(done ? "ankinx/review/redone"_i18n : "ankinx/review/nothing_to_redo"_i18n);
                else
                    brls::Application::notify(done ? "ankinx/review/undone"_i18n
                                                   : "ankinx/review/nothing_to_undo"_i18n);
                loadNext();
            });
        }
        catch (const anki::Error& e)
        {
            std::string text = e.what();
            onUi(token, [this, text] { showError(text); });
        }
    });
}

void ReviewerActivity::replay()
{
    if (state == State::Question)
        playAudio(card["question_av"]);
    else if (state == State::Answer)
    {
        // As Anki: the question's audio, then the answer's, unless the deck
        // says "Skip question when replaying answer".
        anki::json tags = anki::json::array();
        if (!card.value("skip_question_on_replay", false))
            for (const auto& tag : card["question_av"])
                tags.push_back(tag);
        for (const auto& tag : card["answer_av"])
            tags.push_back(tag);
        playAudio(tags);
    }
}

void ReviewerActivity::playAudio(const anki::json& tags)
{
    std::vector<std::string> paths;
    std::string missing;
    for (const auto& tag : tags)
    {
        if (tag.value("kind", "") != "sound") // TTS tags have no audio file
            continue;
        std::string file = tag["file"].get<std::string>();
        std::string path = mediaDir + "/" + file;
        struct stat st;
        if (stat(path.c_str(), &st) == 0)
            paths.push_back(path);
        else if (missing.empty())
            missing = file;
    }
    // As AnkiDroid: say so instead of staying silent (not synced yet, or
    // missing from the collection).
    if (!missing.empty())
        brls::Application::notify("ankinx/review/missing_media"_i18n + ": " + missing);
    if (!paths.empty())
        audio::play(paths);
}

// The shown card has gone: so has its page. (a timer of its scripts would draw
// it again over the finished screen, which its styles also changed)
void ReviewerActivity::dropCard()
{
    script.reset();
    scriptGeneration++;
    shownBody.clear();
}

void ReviewerActivity::showDone()
{
    state = State::Done;
    dropCard();
    updateCounts(card["counts"], "");
    std::string body = "<div style=\"text-align:center; margin-top:100px; font-size:26px\">" +
                       escapeHtml("ankinx/review/congrats"_i18n) + "</div>";
    std::string studied = card.value("studied_today", "");
    if (!studied.empty())
        body += "<p style=\"text-align:center; font-size:22px\">" + escapeHtml(studied) + "</p>";
    doneMessages(body);
    ++timerGeneration;
    timerLabel->setVisibility(brls::Visibility::GONE);
    card["css"]        = "";
    card["body_class"] = nightMode() ? "card nightMode" : "card";
    cardView->setHtml(documentFor(body));
    showAnswerBox->setVisibility(brls::Visibility::GONE);
    easeButtons->setVisibility(brls::Visibility::GONE);
    showCardState();
    refreshControls();
}

// While a slow next_card runs: say so, instead of a blank page or the card
// just answered (whose buttons would look usable).
void ReviewerActivity::showLoading()
{
    dropCard();
    std::string body = "<div style=\"text-align:center; margin-top:140px; font-size:24px\">" +
                       escapeHtml("ankinx/review/loading"_i18n) + "</div>";
    ++timerGeneration;
    timerLabel->setVisibility(brls::Visibility::GONE);
    card["css"]        = "";
    card["body_class"] = nightMode() ? "card nightMode" : "card";
    cardView->setHtml(documentFor(body));
    showAnswerBox->setVisibility(brls::Visibility::GONE);
    easeButtons->setVisibility(brls::Visibility::GONE);
}

void ReviewerActivity::showRwkvWait(const anki::json& status)
{
    state = State::Done;
    dropCard();
    long total       = status.value("total", 0L);
    std::string text = total > 0 ? brls::getStr("ankinx/review/rwkv_wait", std::to_string(total))
                                 : "ankinx/review/rwkv_wait_start"_i18n;
    std::string body = "<div style=\"text-align:center; margin-top:100px; font-size:26px\">" +
                       escapeHtml("ankinx/review/rwkv_wait_title"_i18n) + "</div>" +
                       "<p style=\"text-align:center; font-size:22px; line-height:1.4; margin:24px 80px\">" + escapeHtml(text) + "</p>";
    ++timerGeneration;
    timerLabel->setVisibility(brls::Visibility::GONE);
    card["css"]        = "";
    card["body_class"] = nightMode() ? "card nightMode" : "card";
    cardView->setHtml(documentFor(body));
    showAnswerBox->setVisibility(brls::Visibility::GONE);
    easeButtons->setVisibility(brls::Visibility::GONE);
    refreshControls();
    brls::delay(2000, [this, token = alive, generation = ++resumeGeneration] {
        if (*token && state == State::Done && generation == resumeGeneration)
            loadNext();
    });
}

// The answer timer (deck option "Show answer timer"): seconds since the card
// was shown, up to the deck's cap, then red, as in Anki; frozen on the answer
// side with "Stop timer on answer".
void ReviewerActivity::startTimer()
{
    const anki::json& timing = card["timing"];
    int generation           = ++timerGeneration;
    shownAt                  = std::chrono::steady_clock::now();
    timerFrozen              = false;
    bool show                = timing.is_object() && timing.value("show_timer", false);
    timerLabel->setVisibility(show ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
    if (show)
        tickTimer(generation);
}

void ReviewerActivity::tickTimer(int generation)
{
    if (generation != timerGeneration || (state != State::Question && state != State::Answer))
        return;
    if (!timerFrozen)
    {
        long secs = (long)std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - shownAt)
                        .count();
        long cap  = card["timing"].value("cap_answer_secs", 60);
        bool over = cap > 0 && secs >= cap;
        if (over)
            secs = cap;
        char text[16];
        std::snprintf(text, sizeof text, "%ld:%02ld", secs / 60, secs % 60);
        timerLabel->setText(text);
        timerLabel->setTextColor(over ? nvgRGB(239, 83, 80) : nvgRGB(136, 136, 136));
    }
    brls::delay(1000, [this, token = alive, generation] {
        if (*token)
            tickTimer(generation);
    });
}

bool ReviewerActivity::canAutoAdvance() const
{
    const anki::json& timing = card["timing"];
    return timing.is_object() &&
           (timing.value("question_secs", 0.0) > 0 || timing.value("answer_secs", 0.0) > 0);
}

// Auto advance (Anki 23.12+): after the deck's seconds on each side (counted
// once the side's audio has finished, if the deck says so), show the answer
// or answer the card. Anything the user does first replaces the side, which
// cancels the pending step.
void ReviewerActivity::scheduleAdvance()
{
    int generation = ++advanceGeneration;
    if (!autoAdvance || (state != State::Question && state != State::Answer))
        return;
    const anki::json& timing = card["timing"];
    double secs = timing.value(state == State::Question ? "question_secs" : "answer_secs", 0.0);
    if (secs <= 0)
        return;
    bool waitForAudio = timing.value("wait_for_audio", true);
    auto poll         = std::make_shared<std::function<void()>>();
    *poll = [this, token = alive, generation, secs, waitForAudio, weak = std::weak_ptr<std::function<void()>>(poll)] {
        if (!*token || generation != advanceGeneration)
            return;
        if (waitForAudio && audio::playing())
        {
            if (auto again = weak.lock())
                brls::delay(200, [again] { (*again)(); });
            return;
        }
        brls::delay((long)(secs * 1000), [this, token, generation] {
            if (*token && generation == advanceGeneration)
                advanceOnTop(generation);
        });
    };
    // Give the side's audio a moment to start before checking it.
    brls::delay(100, [poll] { (*poll)(); });
}

// Not under a menu, the keyboard or the card's information: the card they are
// for would change behind them. Back on the card, its time starts again.
void ReviewerActivity::advanceOnTop(int generation)
{
    if (brls::Application::getActivitiesStack().back() == this)
        return advance();
    brls::delay(300, [this, token = alive, generation] {
        if (!*token || generation != advanceGeneration)
            return;
        if (brls::Application::getActivitiesStack().back() == this)
            scheduleAdvance();
        else
            advanceOnTop(generation);
    });
}

void ReviewerActivity::advance()
{
    const anki::json& timing = card["timing"];
    if (state == State::Question)
    {
        if (timing.value("question_action", "show_answer") == "reminder")
            brls::Application::notify("ankinx/review/advance_show_reminder"_i18n);
        else
            showAnswer();
        return;
    }
    if (state != State::Answer)
        return;
    std::string action = timing.value("answer_action", "bury");
    if (action == "again")
        answer(1);
    else if (action == "hard")
        answer(2);
    else if (action == "good")
        answer(3);
    else if (action == "reminder")
        brls::Application::notify("ankinx/review/advance_answer_reminder"_i18n);
    else
        cardAction("bury_card", anki::json::object(), "ankinx/review/buried_card"_i18n);
}

// What Anki's congratulations screen adds: learning cards due later (studying
// resumes by itself then), limits reached, buried cards.
void ReviewerActivity::doneMessages(std::string& body)
{
    const anki::json& congrats = card["congrats"];
    if (!congrats.is_object())
        return;
    std::vector<std::string> lines;
    if (congrats["secs_until_next_learn"].is_number())
    {
        int secs = congrats["secs_until_next_learn"].get<int>();
        lines.push_back(brls::getStr("ankinx/review/next_learn", std::to_string((secs + 59) / 60)));
        brls::delay((long)secs * 1000, [this, token = alive, generation = ++resumeGeneration] {
            if (*token && state == State::Done && generation == resumeGeneration)
                loadNext();
        });
    }
    if (congrats.value("new_limit_reached", false))
        lines.push_back("ankinx/review/new_limit"_i18n);
    if (congrats.value("review_limit_reached", false))
        lines.push_back("ankinx/review/review_limit"_i18n);
    if (congrats.value("buried", false))
        lines.push_back("ankinx/review/buried_today"_i18n);
    for (const std::string& line : lines)
        body += "<p style=\"text-align:center; font-size:20px; color:#888888\">" + escapeHtml(line) + "</p>";
}

void ReviewerActivity::showError(const std::string& message)
{
    state = State::Failed;
    showAnswerBox->setVisibility(brls::Visibility::GONE);
    easeButtons->setVisibility(brls::Visibility::GONE);
    auto* dialog = new brls::Dialog("ankinx/review/error"_i18n + "\n\n" + message);
    dialog->addButton("hints/back"_i18n, [] { brls::Application::popActivity(); });
    dialog->setCancelable(false);
    dialog->open();
}

// The counts in the deck list's colours (app::countColor), the current queue's
// underlined.
void ReviewerActivity::updateCounts(const anki::json& counts, const std::string& queue)
{
    struct
    {
        brls::Label* label;
        const char* key;
        const char* queueName;
        app::CountQueue countQueue;
    } items[3] = { { countNew, "new", "New", app::CountQueue::New },
                   { countLearn, "learn", "Learning", app::CountQueue::Learn },
                   { countReview, "review", "Review", app::CountQueue::Review } };
    for (auto& item : items)
    {
        app::setCount(item.label, counts.value(item.key, 0), item.countQueue);
        bool current = queue == item.queueName;
        item.label->setLineColor(item.label->getTextColor());
        item.label->setLineBottom(current ? 2.0f : 0.0f);
    }
}

void ReviewerActivity::setBar(bool answerSide)
{
    showAnswerBox->setVisibility(answerSide ? brls::Visibility::GONE : brls::Visibility::VISIBLE);
    easeButtons->setVisibility(answerSide ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
    refreshControls();
}

// What a button does now: the first of its bound actions that applies in the
// current state, in this order. A button can carry several actions (one
// Joy-Con: X is hints on the question side, undo on the answer side).
controls::Action ReviewerActivity::actionFor(brls::ControllerButton button) const
{
    using controls::Action;
    std::vector<Action> bound = controls::actionsFor(controls::activeLayout(), button);
    auto has = [&](Action a) { return std::find(bound.begin(), bound.end(), a) != bound.end(); };
    std::vector<Action> order;
    if (state == State::Question)
        order = { Action::ShowAnswer, Action::Hints, Action::ReplayAudio, Action::Undo };
    else if (state == State::Answer)
        // Show Answer's button (A) does nothing here: grading is on the ease
        // buttons (and A only grades where a layout binds it, as one Joy-Con's Good).
        order = { Action::Again, Action::Hard, Action::Good, Action::Easy,
                  Action::Undo,  Action::Hints, Action::ReplayAudio };
    else
        order = { Action::ShowAnswer, Action::Undo };
    order.push_back(Action::ZoomOut);
    order.push_back(Action::ZoomIn);
    for (Action a : order)
        // X only where there are hint fields or Image Occlusion masks to toggle.
        if (has(a) && (a != Action::Hints || masksToggle() || shownBody.find("href=\"anki-hint:") != std::string::npos))
            return a;
    return Action::_Count;
}

bool ReviewerActivity::onButton(brls::ControllerButton button)
{
    using controls::Action;
    switch (actionFor(button))
    {
        case Action::ShowAnswer:
            if (state == State::Question && card.value("type_answer", false))
                typeAnswer();
            else if (state == State::Question)
                showAnswer();
            else if (state == State::Done || state == State::Failed)
                brls::Application::popActivity();
            break;
        case Action::Again: answer(1); break;
        case Action::Hard: answer(2); break;
        case Action::Good: answer(3); break;
        case Action::Easy: answer(4); break;
        case Action::Undo: undo(); break;
        case Action::ReplayAudio: pressReplay(button); break;
        case Action::Hints:
            if (masksToggle())
                cardView->setMasksHidden(!cardView->getMasksHidden());
            else
                revealAllHints();
            break;
        case Action::ZoomOut: setZoom(cardView->getZoom() - 0.1f); break;
        case Action::ZoomIn: setZoom(cardView->getZoom() + 0.1f); break;
        default: break;
    }
    return true;
}

// Image Occlusion answers: X is Anki's "Toggle masks" button.
bool ReviewerActivity::masksToggle() const
{
    const anki::json& io = card["occlusions"];
    return state == State::Answer && io.is_object() && io.value("can_toggle", false);
}

// Deferred to the next frame: this is often reached from inside an action
// (A shows the answer), and the actions can't be replaced while borealis is
// dispatching one of them.
void ReviewerActivity::refreshControls()
{
    if (refreshPending)
        return;
    refreshPending = true;
    brls::sync([this, token = alive] {
        if (!*token)
            return;
        refreshPending = false;
        applyControls();
    });
}

// Register every bindable button, with footer hints for what it does in the
// current state and layout, and label the ease buttons with their buttons.
void ReviewerActivity::applyControls()
{
    using controls::Action;
    for (brls::ActionIdentifier id : buttonActions)
        frame->unregisterAction(id);
    buttonActions.clear();
    for (brls::ControllerButton button : controls::bindableButtons())
    {
        std::string hint;
        switch (actionFor(button))
        {
            case Action::ShowAnswer:
                // The Show Answer button shows its button already.
                if (state != State::Question)
                    hint = "hints/ok"_i18n;
                break;
            case Action::Undo: hint = "ankinx/review/undo"_i18n; break;
            case Action::ReplayAudio:
                // Without audio on this side the button only opens the menu.
                if (!menuAvailable())
                    hint = "ankinx/review/replay"_i18n;
                else if (sideHasAudio())
                    hint = "ankinx/review/replay_hold"_i18n;
                else
                    hint = "ankinx/review/hold_menu"_i18n;
                break;
            case Action::Hints:
                hint = masksToggle() ? "ankinx/review/toggle_masks"_i18n : "ankinx/review/hints"_i18n;
                break;
            default: break; // grading is on the ease buttons; zoom needs no hint
        }
        bool zoom = actionFor(button) == Action::ZoomOut || actionFor(button) == Action::ZoomIn;
        buttonActions.push_back(frame->registerAction(
            hint, button, [this, button](brls::View*) { return onButton(button); }, hint.empty(), zoom));
    }
    brls::Application::getGlobalHintsUpdateEvent()->fire();

    controls::Layout layout = controls::activeLayout();
    const Action eases[4]   = { Action::Again, Action::Hard, Action::Good, Action::Easy };
    for (int ease = 1; ease <= 4; ease++)
    {
        auto* name = (brls::Label*)this->getView("ease" + std::to_string(ease) + "Name");
        name->setText(controls::glyph(controls::binding(layout, eases[ease - 1])) + "  " +
                      brls::getStr(EASE_KEYS[ease - 1]));
    }
}
