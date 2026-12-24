#pragma once

#include <functional>
#include <memory>
#include <string>

#include "script/card_script.hpp"

class CardView;

// A card's page outside the study screen (the browser's preview): the scripts
// of its template run as when it is studied, and what they change is drawn.
// The study screen (ReviewerActivity) has its own, with all that belongs to
// studying: answering, typing, auto advance, custom scheduling.
class CardPage
{
  public:
    // resources/script/runtime.js, read once (CardScript's first argument).
    static const std::string& runtime();

    CardPage(CardView* view, std::string css, std::string mediaDir);
    ~CardPage();

    // Shows the answer, after the question has been on the page as when
    // studying: an answer's scripts can need what the question's left there.
    void show(const std::string& question, const std::string& answer, const std::string& bodyClass);

    // Shows a hint field ("anki-hint:<id>").
    void revealHint(const std::string& id);

    // The page follows a link that is the app's to handle ("playsound:a:0").
    std::function<void(const std::string& url)> onLink;

  private:
    void afterScript();
    void draw(bool keepScroll);

    CardView* view;
    std::string css, mediaDir;
    std::string page, scriptCss; // the page's own tags, and the CSS its scripts added
    std::unique_ptr<CardScript> script;
    int timer = 0; // the page's pending timer: a later one replaces it
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};
