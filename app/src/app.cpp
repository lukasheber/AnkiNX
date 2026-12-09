#include "app.hpp"

#include <cstdlib>
#include <vector>

#include "util/sync_flow.hpp"

#ifdef __SWITCH__
#include <switch.h>
#endif

using namespace brls::literals;

namespace app
{

void quit()
{
    static bool quitting = false;
    if (quitting)
        return;
    quitting = true;
    // Closing from HOME skips this (no time to sync); the collection is still
    // saved by the backend's shutdown in main().
    sync_flow::autoSync([] { brls::Application::quit(); }, sync_flow::Mode::Exit, false);
}

void registerQuit(brls::View* contentView, bool hidden)
{
    contentView->registerAction("hints/exit"_i18n, brls::BUTTON_START, [](brls::View*) {
        quit();
        return true;
    }, hidden);
    hideStatus(contentView);
}

bool isHandheld()
{
#ifdef __SWITCH__
    return appletGetOperationMode() == AppletOperationMode_Handheld;
#else
    return std::getenv("ANKINX_DOCKED") == nullptr; // the preview can pretend
#endif
}

namespace
{
bool held = false;
std::vector<std::function<void()>> waiting;
brls::Event<std::string> heldWork;
} // namespace

void holdUi() { held = true; }

void releaseUi()
{
    if (!held)
        return;
    held = false;
    auto queue = std::move(waiting);
    waiting.clear();
    for (auto& fn : queue)
        fn();
}

bool uiHeld() { return held; }

void whenShown(std::function<void()> fn)
{
    if (held)
        waiting.push_back(std::move(fn));
    else
        fn();
}

void notify(const std::string& text)
{
    whenShown([text] { brls::Application::notify(text); });
}

brls::Event<std::string>* heldWorkEvent() { return &heldWork; }

brls::Dialog* longTextDialog(const std::string& text)
{
    auto* label = new brls::Label();
    label->setText(text);
    label->setFontSize(20);
    label->setSingleLine(false);
    label->setHorizontalAlign(brls::HorizontalAlign::LEFT);
    // (the dialog is 720 wide)
    label->setWidth(720 - 2 * 48);
    auto* box = new brls::Box(brls::Axis::COLUMN);
    box->setAlignItems(brls::AlignItems::CENTER);
    box->setPadding(36, 48, 36, 48);
    box->addView(label);
    return new brls::Dialog(box);
}

brls::Dropdown* withoutStatus(brls::Dropdown* dropdown)
{
    hideStatus(dropdown);
    return dropdown;
}

void hideStatus(brls::View* frame)
{
    // borealis' BottomBar (lib/views/bottom_bar.cpp): a row of the hints and
    // a box with battery, Wi-Fi and clock, spread to both ends. Without the
    // status box, the hints go in the middle. A view can hold several bars
    // (a dropdown has one in its frame and one of its own): do them all.
    if (auto* bar = dynamic_cast<brls::BottomBar*>(frame))
    {
        brls::View* battery = bar->getView("brls/battery");
        brls::Box* status   = battery ? dynamic_cast<brls::Box*>(battery->getParent()) : nullptr;
        brls::Box* row      = status ? dynamic_cast<brls::Box*>(status->getParent()) : nullptr;
        if (!status || !row)
            return;
        status->setVisibility(brls::Visibility::GONE);
        row->setJustifyContent(brls::JustifyContent::CENTER);
        // No greyed "A OK" when A does nothing (borealis adds one by default).
        for (brls::View* child : row->getChildren())
            if (auto* hints = dynamic_cast<brls::Hints*>(child))
                hints->setAddUnableAButtonAction(false);
        return;
    }
    if (auto* box = dynamic_cast<brls::Box*>(frame))
        for (brls::View* child : box->getChildren())
            hideStatus(child);
}

} // namespace app
