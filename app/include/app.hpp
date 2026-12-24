#pragma once

#include <borealis.hpp>

// App-wide actions.
namespace app
{

// Quit, after syncing changes to AnkiWeb if automatic sync is on. Replaces
// borealis' global quit, which exits immediately.
void quit();

// Register + (quit) on a screen, and hide the footer's status (see
// hideStatus). Only the deck list and the login screen quit with +; the
// reviewer and settings go back with B (and call hideStatus instead).
// hidden: no footer hint (the deck list shows + in its header).
void registerQuit(brls::View* contentView, bool hidden = false);

// Leave the footer of an AppletFrame to button hints: no battery, Wi-Fi or
// clock (the reviewer needs the room), the hints centred, and no greyed A hint.
void hideStatus(brls::View* frame);

// Whether this is the screen the user is on. Not simply the last of borealis'
// stack: the screen, menu or keyboard closed last stays there while it fades.
bool onTop(const brls::Activity* activity);

// Whether the console is in handheld mode (touch available); true off the Switch.
bool isHandheld();

// The same for a dropdown (which has its own frame); returns it, to push.
brls::Dropdown* withoutStatus(brls::Dropdown* dropdown);

// A dialog for a long text (a few sentences): borealis' own (Dialog(text))
// leaves the text too narrow, and past its height lays it out on one line.
brls::Dialog* longTextDialog(const std::string& text);

// The due counts' colours (Anki's blue, red and green), shared by the deck
// list, the overview and the study screen: lighter tints on the dark theme,
// deeper ones on the light theme, where the dark theme's would be faint.
// (dark: the dark theme's, as the deck list over Memory Forest always is)
enum class CountQueue { New, Learn, Review };
NVGcolor countColor(CountQueue queue, bool dark);
NVGcolor countColor(CountQueue queue);
// A zero count: it recedes, but stays legible.
NVGcolor zeroCountColor(bool dark);
NVGcolor zeroCountColor();
// Shows a count in its queue's colour, or in the zero colour.
void setCount(brls::Label* label, int count, CountQueue queue, bool dark);
void setCount(brls::Label* label, int count, CountQueue queue);

// The text of a view and what it holds in the dark (or light) theme's
// colours, from the other's: borealis gives a label the theme's colour when
// it is made. For a screen with its own look (the deck list over Memory
// Forest, always dark); colours of the app's own are left as they are.
void recolour(brls::View* view, bool dark);

// While the opening screen shows, nothing shows over it: dialogs and
// notifications wait (whenShown) until releaseUi, in the order they came.
void holdUi();
void releaseUi();
bool uiHeld();
// Runs fn now, or once the UI is released.
void whenShown(std::function<void()> fn);
// brls::Application::notify, through whenShown.
void notify(const std::string& text);

// Blocking work (a "please wait" dialog) started while the UI is held runs
// without its dialog: the opening screen says what it is waiting for. Fired
// with the dialog's text when such work starts, and with "" when it ends.
brls::Event<std::string>* heldWorkEvent();

} // namespace app
