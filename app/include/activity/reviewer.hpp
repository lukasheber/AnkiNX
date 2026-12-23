#pragma once

#include <borealis.hpp>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "anki/api.hpp"
#include "script/card_script.hpp"
#include "util/controls.hpp"
#include "util/rwkv_speed.hpp"
#include "view/card_view.hpp"

// Study screen, like AnkiDroid's Reviewer: question, Show Answer, then the four
// ease buttons with their next intervals.
class ReviewerActivity : public brls::Activity
{
  public:
    ReviewerActivity(int64_t deckId, std::string deckName);
    ~ReviewerActivity() override;

    CONTENT_FROM_XML_RES("activity/reviewer.xml");
    void onContentAvailable() override;

  private:
    void applyScreenScale();
    brls::VoidEvent::Subscription screenChange;
    bool screenSubscribed = false;
    enum class State
    {
        Loading,
        Question,
        Answer,
        Done,
        Failed,
    };

    void loadNext();
    void showQuestion();
    std::string questionBody() const;
    void typeAnswer();
    void typeIntoField(const std::string& description);
    void showAnswer();
    void answer(int ease);
    void undo();
    void redo();
    void undoOrRedo(bool redo);
    void replay();
    void revealHint(const std::string& id);
    void revealAllHints();
    void showDone();
    void dropCard();
    // A deck that uses RWKV, while its model state loads (next_card's
    // rwkv_loading): what it waits for; studying starts by itself once ready.
    void showRwkvWait(const anki::json& status);
    // RWKV-Instant: after an answer, how long RWKV made the next card wait
    // (util/rwkv_speed); when slow, offer the preset option that helps.
    void checkRwkvSpeed();
    void offerRwkvSpeed(rwkv_speed::Offer offer, long averageMs);
    void showError(const std::string& message);
    void updateCounts(const anki::json& counts, const std::string& queue);
    void setBar(bool answerSide);
    // Card scripts (script/card_script).
    std::unique_ptr<CardScript> makeScript();
    void prepareScript();
    void startScripts();
    void runScripts();
    void afterScript();
    void scheduleTimers();
    // Custom scheduling (deck options > Advanced, for every deck): the
    // collection's code runs when a question is shown; the answer waits for it.
    void runCustomScheduling();
    void afterCustomScheduling();
    void finishCustomScheduling();
    // What a tap on a link does (playsound:, anki-hint:, anki-typeans:), from
    // the card view or the card's page.
    void followLink(const std::string& url);
    // Controls (util/controls): bindings depend on the controller layout.
    controls::Action actionFor(brls::ControllerButton button) const;
    bool onButton(brls::ControllerButton button);
    bool masksToggle() const;
    void refreshControls();
    void applyControls();
    std::string documentFor(const std::string& body) const;
    void playAudio(const anki::json& tags);
    // Card menu (hold the replay audio button, or tap ⋯), card info, messages.
    void showCardState();
    void openCardMenu();
    void chooseFlag();
    void setDueDate();
    // `card_action` on the shown card; `done` is the notification, or empty
    // when the result has its own (marking). Card-removing actions load the
    // next card.
    void cardAction(const std::string& action, anki::json args, const std::string& done);
    void showCardInfo(int64_t cardId);
    // The replay button: a short press replays, holding opens the card menu.
    void pressReplay(brls::ControllerButton button);
    void doneMessages(std::string& body);
    // Answer timer and auto advance (deck options in card["timing"]).
    void startTimer();
    void tickTimer(int generation);
    void scheduleAdvance();
    void advanceOnTop(int generation);
    void advance();
    bool canAutoAdvance() const;
    bool menuAvailable() const;
    bool sideHasAudio() const;
    // Card zoom, remembered per deck (settings "zoom": deck id -> zoom).
    void setZoom(float zoom);
    // Whiteboard (touch): the pen toggles drawing over the card.
    void setWhiteboard(bool on);
    // Run `f` on the UI thread unless the activity was closed meanwhile. Background
    // tasks must take `token` (a copy of `alive`) when they are created, on the
    // UI thread, never read `alive` themselves.
    static void onUi(std::shared_ptr<bool> token, std::function<void()> f);

    // Cleared in the destructor.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    int64_t deckId;
    std::string deckName;
    std::string mediaDir;
    State state = State::Loading;
    anki::json card;
    // HTML body currently on screen (question or answer), as modified by hints.
    std::string shownBody;
    // Answer typed on a type-answer card ({{type:Field}}).
    std::string typed;
    // Actions registered for the bindable buttons (re-registered on changes).
    std::vector<brls::ActionIdentifier> buttonActions;
    bool refreshPending = false;
    // JavaScript of the current card, if it has any; replaced per card.
    std::unique_ptr<CardScript> script;
    // A page made ahead for the next card (prepareScript).
    std::unique_ptr<CardScript> spareScript;
    int scriptGeneration = 0;
    // The page's body class and the CSS its scripts added, for documentFor().
    std::string scriptBodyClass, scriptCss;
    // Bumped when the page's next timer is scheduled anew.
    int scriptTimerGeneration = 0;
    // Custom scheduling: the page its code runs on (kept for the session, as
    // Anki keeps its reviewer page), the key this card's states come back
    // with and those states, whether the code has finished, Show Answer
    // waiting for it, and the one notice per session of a failure.
    std::unique_ptr<CardScript> schedulingPage;
    std::string schedulingKey;
    std::string mutatedStates;
    bool schedulingDone   = true;
    bool answerWaiting    = false;
    bool schedulingWarned = false;
    std::chrono::steady_clock::time_point schedulingStart;
    // The card answered before this one ("Previous card info").
    int64_t previousCardId = 0;
    // A press of the replay button being watched for a hold.
    int holdGeneration = 0;
    // Bumped when the done screen's "resume when learning cards are due" timer
    // must no longer fire.
    int resumeGeneration = 0;
    // Each loadNext(): a slow one (a queue rebuilt after a sync, RWKV's
    // scoring) shows "Loading" rather than a blank page or the last card.
    int loadGeneration = 0;
    // Whether the card's typed answers are hiragana (Settings › Study).
    bool kanaCard() const;
    void showLoading();
    // The RWKV wait screen is up (its re-polls keep it, without "Loading").
    bool rwkvWaiting = false;
    rwkv_speed::Watch rwkvSpeed;
    // When the last answer was given (its wait for the next card is timed).
    std::chrono::steady_clock::time_point answeredAt;
    // When the last background re-score (rwkv_refresh) ended.
    std::chrono::steady_clock::time_point refreshedAt;
    bool timingAnswer = false;
    // The answer timer: when the card was shown, and its tick chain.
    std::chrono::steady_clock::time_point shownAt;
    int timerGeneration = 0;
    bool timerFrozen    = false;
    // Auto advance: turned on for the session from the card menu, as in Anki.
    bool autoAdvance       = false;
    int advanceGeneration  = 0;

    BRLS_BIND(brls::AppletFrame, frame, "frame");
    BRLS_BIND(CardView, cardView, "card");
    BRLS_BIND(brls::Box, showAnswerBox, "showAnswer");
    BRLS_BIND(brls::Label, showAnswerLabel, "showAnswerLabel");
    BRLS_BIND(brls::Box, easeButtons, "easeButtons");
    BRLS_BIND(brls::Label, countNew, "countNew");
    BRLS_BIND(brls::Label, countLearn, "countLearn");
    BRLS_BIND(brls::Label, countReview, "countReview");
    BRLS_BIND(brls::Label, markIcon, "markIcon");
    BRLS_BIND(brls::Label, timerLabel, "timerLabel");
    BRLS_BIND(brls::Box, penButton, "penButton");
    BRLS_BIND(brls::Box, penTarget, "penTarget");
    BRLS_BIND(brls::Label, penIcon, "penIcon");
    BRLS_BIND(brls::Label, penLabel, "penLabel");
    BRLS_BIND(brls::Box, clearButton, "clearButton");
    BRLS_BIND(brls::Box, clearTarget, "clearTarget");
    BRLS_BIND(brls::Label, clearIcon, "clearIcon");
    BRLS_BIND(brls::Label, clearLabel, "clearLabel");
    BRLS_BIND(brls::Box, headerInfo, "headerInfo");
    BRLS_BIND(brls::Box, drawHint, "drawHint");
    BRLS_BIND(brls::Label, drawHintLabel, "drawHintLabel");
};
