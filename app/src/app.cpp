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

bool onTop(const brls::Activity* activity)
{
    std::vector<brls::Activity*> stack = brls::Application::getActivitiesStack();
    while (!stack.empty() && stack.back()->leaving)
        stack.pop_back();
    return !stack.empty() && stack.back() == activity;
}

bool isHandheld()
{
#ifdef __SWITCH__
    return appletGetOperationMode() == AppletOperationMode_Handheld;
#else
    return std::getenv("ANKINX_DOCKED") == nullptr; // the preview can pretend
#endif
}

bool darkTheme() { return brls::Application::getThemeVariant() == brls::ThemeVariant::DARK; }

NVGcolor countColor(CountQueue queue, bool dark)
{
    switch (queue)
    {
        case CountQueue::New: return dark ? nvgRGB(100, 181, 246) : nvgRGB(30, 136, 229);
        case CountQueue::Learn: return dark ? nvgRGB(239, 115, 115) : nvgRGB(229, 57, 53);
        case CountQueue::Review: break;
    }
    return dark ? nvgRGB(129, 199, 132) : nvgRGB(67, 160, 71);
}

NVGcolor countColor(CountQueue queue) { return countColor(queue, darkTheme()); }

NVGcolor zeroCountColor(bool dark) { return dark ? nvgRGBA(255, 255, 255, 165) : nvgRGBA(0, 0, 0, 140); }

NVGcolor zeroCountColor() { return zeroCountColor(darkTheme()); }

void setCount(brls::Label* label, int count, CountQueue queue, bool dark)
{
    label->setText(std::to_string(count));
    label->setTextColor(count > 0 ? countColor(queue, dark) : zeroCountColor(dark));
}

void setCount(brls::Label* label, int count, CountQueue queue) { setCount(label, count, queue, darkTheme()); }

namespace
{
bool sameColor(NVGcolor a, NVGcolor b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }

void recolourIn(brls::View* view, brls::Theme& from, brls::Theme& to)
{
    if (auto* label = dynamic_cast<brls::Label*>(view))
        for (const char* key : { "brls/text", "brls/text_disabled", "brls/list/listItem_value_color" })
            if (sameColor(label->getTextColor(), from[key]))
            {
                label->setTextColor(to[key]);
                break;
            }
    if (auto* box = dynamic_cast<brls::Box*>(view))
        for (brls::View* child : box->getChildren())
            recolourIn(child, from, to);
}
} // namespace

void recolour(brls::View* view, bool dark)
{
    if (view)
        recolourIn(view, dark ? brls::Theme::getLightTheme() : brls::Theme::getDarkTheme(),
                   dark ? brls::Theme::getDarkTheme() : brls::Theme::getLightTheme());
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
