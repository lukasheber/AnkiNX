#pragma once

#include <borealis.hpp>
#include <chrono>
#include <memory>
#include <string>

#include "anki/api.hpp"

class ForestView;
class ForestHeatmap;

// Memory Forest's year in the forest (the add-on's web/recap.js), from Dec 1
// to Jan 15: a look back at the year, one card at a time over the whole
// screen. The year and its forest; the days studied, the year's heatmap
// filling in; the year's bests and the decks learned to their last card; the
// animals it brought; a word for its rhythm; and the summary. A year of few
// days has the first and the last alone. Its numbers are the backend's
// (forest.rs recap), its words the add-on's (runner.js recap).
//
// A or right goes on, left back, X skips to the summary, Y watches again from
// there, B closes.
class RecapActivity : public brls::Activity
{
  public:
    // `data`: the forest as forest::grow made it (with its recap); `running`,
    // a view already drawing it (the deck list's), whose scene is shown.
    RecapActivity(std::string data, const ForestView* running = nullptr);
    ~RecapActivity() override;

    brls::View* createContentView() override;

    // The year's card answered, "opened" or "dismissed" (forest_recap): it
    // isn't offered as a card again. In the background.
    static void answer(int year, bool early, const std::string& how);

  private:
    friend class RecapCards;
    void go(int i);
    void words(const anki::json& w);

    std::string data;
    const ForestView* running = nullptr;
    ForestView* forest         = nullptr;
    ForestHeatmap* heatmap     = nullptr;
    brls::Box* root            = nullptr;
    // the words (runner.js recap), the cards in their order, the one on screen
    // and when it came
    anki::json text;
    int at = -1;
    std::chrono::steady_clock::time_point since;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};
