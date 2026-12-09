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

// Whether the console is in handheld mode (touch available); true off the Switch.
bool isHandheld();

// The same for a dropdown (which has its own frame); returns it, to push.
brls::Dropdown* withoutStatus(brls::Dropdown* dropdown);

// A dialog for a long text (a few sentences): borealis' own (Dialog(text))
// leaves the text too narrow, and past its height lays it out on one line.
brls::Dialog* longTextDialog(const std::string& text);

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
