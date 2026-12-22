#pragma once

#include <borealis.hpp>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "anki/api.hpp"
#include "view/day_cell.hpp"

// A deck's options (Y on the deck overview), as Anki's deck options screen:
// the deck's preset (chosen, added, cloned, renamed, removed), daily limits,
// steps, lapses, display order, FSRS (with optimizing its parameters),
// burying, audio, timer, auto advance, easy days, SM-2 values, and whether
// there is custom scheduling (which can be turned off here). Changes apply at once to the deck's preset
// (shared presets say so at the top).
class DeckOptionsActivity : public brls::Activity
{
  public:
    DeckOptionsActivity(int64_t deckId, std::string deckName);
    ~DeckOptionsActivity() override;

    brls::View* createContentView() override;
    void onContentAvailable() override;

  private:
    // Fetch the options: build the list the first time, then update its rows
    // in place (never rebuilt: that would delete the focused row).
    void load();
    void fill(const anki::json& options);
    // The sections (the desktop's; short ones together, and the scheduler
    // before those that depend on it): on the left, as in
    // Settings; `section` starts one, and the rows added next are its.
    void section(const std::string& title);
    void showSection(int index);
    void refresh(const anki::json& options);
    // FSRS shows desired retention; SM-2 shows ease and multipliers.
    void showSchedulerRows();
    void showCustomScheduling();
    // Send `values` (and/or fsrs, custom_scheduling, preset) to the backend,
    // then show what was saved; `done`: shown once the change is saved.
    void apply(anki::json args, std::string done = "");
    // Before the first change of a preset other decks use: for all of them,
    // or only this deck, with a copy of the preset (`args` as apply's).
    void askShared(anki::json args, std::string done);
    void save(std::vector<anki::json> steps, std::string done);
    // The preset selector and its menu (the desktop's Save menu actions).
    void showPresets(const anki::json& options);
    void presetActions();
    // The desktop's FSRS section: the switch, desired retention, the
    // parameters (default or optimized), the optimizer's search, Reschedule
    // cards on change, the health check, and Optimize.
    void fillFsrs(const anki::json& options);
    void showParams();
    // Optimize the preset's parameters (a dialog with its progress and
    // Cancel), then compare the current and optimized ones to choose.
    void optimize();
    void showOptimized(const anki::json& result);
    void applyOptimized();
    // The desktop's Display Order and Easy Days sections.
    void fillDisplayOrder();
    void fillEasyDays();
    void showEasyDays();
    void fillWeek();
    // A choice among the backend's `choices[key]` (numbers, with the
    // desktop's words), which can change with other values.
    void orderChoice(const std::string& key);
    void showOrderChoices();
    // The desktop's wording for `key` (the backend's labels), else `fallback`.
    std::string label(const std::string& key, const std::string& fallback) const;
    // A description under a row (the desktop's texts, their lines joined).
    brls::Label* note(const std::string& text);
    std::string allDecks(const std::string& title) const;
    void unusedNote(const std::vector<std::string>& names);

    // Rows.
    // A daily limit: the preset's, this deck's or today's.
    void limit(const std::string& title, const std::string& key);
    std::string limitScope(int scope) const;
    int limitInUse(const std::string& key);
    void changeLimit(const std::string& title, const std::string& key, int scope);
    void showLimits();
    void number(const std::string& title, const std::string& key, bool decimal);
    void steps(const std::string& title, const std::string& key);
    // `helpKey`: its help's, if not `key`.
    void toggle(const std::string& title, const std::string& key, const std::string& helpKey = "");
    // X on the row just added shows what the option does (the desktop's text).
    void help(const std::string& title, const std::string& key);
    // A search (empty: the backend's default, shown instead).
    void search(const std::string& title, const std::string& key);
    // A collection-wide switch sent as `arg` (not one of the preset's values).
    brls::BooleanCell* collectionToggle(const std::string& title, const std::string& arg, bool on);
    void showSearch();
    // A choice among `options` (backend values), shown as `names`.
    void choice(const std::string& title, const std::string& key, const std::vector<std::string>& options,
                const std::vector<std::string>& names);

    int64_t deckId;
    std::string deckName;
    anki::json values;
    bool fsrs = false;
    // Value rows, to refresh in place: key -> (cell, shown with decimals).
    std::map<std::string, std::pair<brls::DetailCell*, bool>> details;
    std::map<std::string, brls::BooleanCell*> toggles;
    // The collection-wide switches (arg -> cell).
    std::map<std::string, brls::BooleanCell*> collectionToggles;
    // The daily limits' rows, by key, and the deck's own.
    std::map<std::string, brls::DetailCell*> limits;
    anki::json deck;
    // Switches shown the other way round (on: the value is false).
    std::set<std::string> inverted;
    std::map<std::string, std::pair<brls::SelectorCell*, std::vector<std::string>>> choices;
    brls::BooleanCell* fsrsCell = nullptr;
    std::vector<brls::View*> fsrsRows, sm2Rows;
    // How many FSRS parameters the preset has (0: the defaults).
    int fsrsParams                = 0;
    brls::DetailCell* paramsCell  = nullptr;
    brls::DetailCell* searchCell  = nullptr;
    std::string defaultParamSearch;
    // The desktop's "Reschedule cards on change": for the changes made here
    // while it is on, not kept.
    bool reschedule                = false;
    brls::Label* rescheduleWarning = nullptr;
    // The desktop's wording (deck_options' labels).
    anki::json labels;
    // Each option's help, by its key.
    anki::json helps;
    // The presets (ids in the selector's order) and the deck's.
    brls::SelectorCell* presetCell = nullptr;
    std::vector<int64_t> presetIds;
    int64_t presetId = 0;
    std::string presetName, removeConfirm;
    int presetDecks = 1; // how many decks use it
    brls::Label* sharedNote = nullptr;
    // Display Order's choices: key -> (cell, the choices' values).
    anki::json orderChoicesJson;
    std::map<std::string, std::pair<brls::SelectorCell*, std::vector<int>>> orderChoices;
    // Easy Days: the weekdays (Monday first) and the desktop's warnings;
    // `easyDaysChanged`: changed here (existing reviews keep their dates).
    std::vector<DayCell*> easyDayCells;
    brls::Label* noNormalDayNote    = nullptr;
    brls::Label* easyDaysChangeNote = nullptr;
    bool easyDaysChanged            = false;
    // Whether the collection has custom scheduling code (written in Anki
    // desktop; selecting the row offers to delete it).
    bool customScheduling = false;
    brls::DetailCell* customSchedulingCell = nullptr;
    bool built = false;
    brls::AppletFrame* frame = nullptr;
    brls::Label* presetLabel = nullptr;
    brls::Box* panes = nullptr;
    brls::Sidebar* sidebar = nullptr;
    std::vector<brls::ScrollingFrame*> sections;
    int shown = 0;
    // The rows' column of the section being filled.
    brls::Box* list = nullptr;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};
