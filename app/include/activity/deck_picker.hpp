#pragma once

#include <borealis.hpp>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "anki/api.hpp"
#include "util/forest.hpp"

struct DeckEntry
{
    int64_t id;
    std::string name;
    int level;
    bool collapsed;
    bool hasChildren;
    int newCount;
    int learnCount;
    int reviewCount;
    bool filtered;
};

class DeckCell : public brls::RecyclerCell
{
  public:
    DeckCell();
    ~DeckCell() override;
    static DeckCell* create();

    void bind(const DeckEntry& deck);
    std::function<void()> onToggle;
    std::function<void()> onOverview;
    // (the row the list gives the focus back to, after a refresh)
    std::function<void()> onFocused;
    void onFocusGained() override;
    void onFocusLost() override;
    // The deck list's look (DeckPickerActivity::applyLook): dark over the
    // forest whatever the theme. Cells take it when bound and focused.
    static bool darkLook;
    // The separator under the row, in the look's colour (none while focused
    // with buttons, as borealis has it).
    void showSeparator();

  private:
    BRLS_BIND(brls::Label, arrow, "arrow");
    BRLS_BIND(brls::Label, name, "name");
    BRLS_BIND(brls::Label, newCount, "new");
    BRLS_BIND(brls::Label, learnCount, "learn");
    BRLS_BIND(brls::Label, reviewCount, "review");
    BRLS_BIND(brls::Box, more, "more");
    BRLS_BIND(brls::Label, moreIcon, "moreIcon");
    // (borealis repaints the line in the theme's colour when the input
    // changes: then in the look's)
    brls::Event<brls::InputType>::Subscription inputChanged;
};

// Main screen: the deck list with due counts, like AnkiDroid's DeckPicker.
class DeckPickerActivity : public brls::Activity
{
  public:
    CONTENT_FROM_XML_RES("activity/deck_picker.xml");

    void onContentAvailable() override;
    void onPause() override { covered = true; }
    void onResume() override;

    const std::vector<DeckEntry>& getEntries() const { return entries; }
    // The row focused last, by the D-pad or touch, which a refresh, or the
    // recycler reloading on its own, focuses again.
    void rememberFocus(size_t index)
    {
        focusedIndex = index;
        decks->setDefaultCellFocus(brls::IndexPath(0, index));
    }
    void study(size_t index);
    void toggle(size_t index);
    // R: the deck overview (counts, description, options, custom study).
    void overview(size_t index);
    // Memory Forest is behind the list.
    bool forestOn() const { return forestShown; }

  private:
    void openCollection();
    // (then: once the list is on screen, or the error in its place)
    void refresh(std::function<void()> then = nullptr);
    void sync();
    void afterSync();
    void openSettings();
    void updateAccountLabel(const std::string& username);
    bool enterProfile(const anki::json& status);
    void showMessage(const std::string& text);
    void fitTable();
    void fitStatusLine();
    void updateDueLabel();
    void updateStreak(int days, bool capped);

    BRLS_BIND(brls::RecyclerFrame, decks, "decks");
    BRLS_BIND(brls::Label, message, "message");
    BRLS_BIND(brls::Label, account, "account");
    BRLS_BIND(brls::Label, studiedToday, "studiedToday");
    BRLS_BIND(brls::Box, streakBox, "streakBox");
    BRLS_BIND(brls::Label, streakIcon, "streakIcon");
    BRLS_BIND(brls::Label, streakLabel, "streakLabel");
    BRLS_BIND(brls::Box, columns, "columns");
    BRLS_BIND(brls::Label, colNew, "colNew");
    BRLS_BIND(brls::Label, colLearn, "colLearn");
    BRLS_BIND(brls::Label, colDue, "colDue");
    BRLS_BIND(brls::Box, forestBox, "forestBox");
    BRLS_BIND(brls::Label, forestIcon, "forestIcon");
    BRLS_BIND(brls::Label, forestLabel, "forestLabel");
    // "N cards due", under the title in the header.
    brls::Label* dueLabel = nullptr;
    // Average seconds per review (last 30 days), for "~N min"; 0 = unknown.
    float secsPerCard = 0;
    // Dot on the header's sync button: changes not yet on AnkiWeb.
    brls::Box* syncDot = nullptr;
    // The sync icon (turns while media syncs) and the media progress beside it.
    class SpinningLabel* syncIcon = nullptr;
    brls::Label* mediaLabel       = nullptr;
    int mediaGeneration           = 0;
    void showMediaSync(bool active);
    void refreshMediaProgress(int generation);
    // Memory Forest behind the screen (view/forest_view.hpp), when it is on:
    // grown again from the collection at each refresh, and its data, which
    // the full-screen forest (L, or a tap on the tree count) draws too.
    class ForestView* forest = nullptr;
    std::string forestData;
    bool forestShown = false;
    // Opening: a splash over the screen until the list has its counts and
    // the forest (if on) its first frame, then a short fade, so nothing
    // jumps into place. At most a few seconds.
    brls::Box* splash        = nullptr;
    brls::Label* splashText  = nullptr;
    bool listShown           = false;
    bool forestDrawn         = false;
    bool forestWaitOver      = false;
    // (the opening sync, under the splash)
    bool heldWorking         = false;
    // Refreshes started and the newest one shown; the one the splash waits
    // for (the list as the opening sync left it, not an older one).
    int refreshesStarted     = 0;
    int refreshShown         = 0;
    int refreshAwaited       = 0;
    void revealWhenReady();
    void reveal();
    // Over Memory Forest the list is always dark, as a picture needs (light
    // letters with dark halos, over a dark veil), else in the app's theme.
    void applyLook();
    void focusList();
    void growForest();
    void openForest();
    void offerRecap(const forest::Recap& recap);
    void updateSyncDot(bool pending);

    // The profile in use (the backend's id, "" for the first), its folder,
    // and its name for the status line: empty while it is the only one.
    std::string profile;
    std::string profileDir;
    std::string profileName;

    std::vector<DeckEntry> entries;
    size_t focusedIndex = 0;
    bool ready          = false;
    // Another screen (or a dialog) over this one: from onPause to onResume.
    bool covered = false;
    // Back from the study screen: sync the reviews (closing from HOME can't).
    bool returningFromStudy = false;
    bool returningFromSettings = false;
    // Woken from sleep: refresh and sync once this screen is showing.
    bool syncAfterWake = false;
    void wakeSync();

    // RWKV loads its model state in the background once a collection is
    // open (presets set to RWKV in Anki desktop): followed here, logged, and
    // the counts refreshed once it's ready (RWKV-Instant picks the reviews).
    // `quiet` (back on this screen): only a rebuild started elsewhere (the
    // study screen, left while it waited) is followed, so that its end is
    // seen; when nothing loads, nothing is said or refreshed.
    bool rwkvWatching = false;
    bool rwkvLoading  = false;
    bool rwkvQuiet    = false;
    // What was said of RWKV not running, and for which profile: said once,
    // not after every sync.
    std::string rwkvTold;
    void watchRwkv(bool quiet = false);
    void pollRwkv();
};
