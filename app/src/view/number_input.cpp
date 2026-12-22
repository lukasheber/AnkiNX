#include "view/number_input.hpp"

#include <algorithm>
#include <utility>

#include "util/keyboard.hpp"

using namespace brls::literals;

namespace
{

// borealis repeats a held button every 100 ms; slower than this, they are
// presses of their own.
constexpr brls::Time HELD_GAP_US      = 140000;
constexpr brls::Time TOUCH_TRIGGER_US = 350000;
constexpr brls::Time TOUCH_REPEAT_US  = 100000;

} // namespace

void NumberInput::open(const std::string& title, const NumberSpec& spec, double value, Callback onDone, Extra extra)
{
    PanelWindow::open(new NumberInput(title, spec, value, std::move(onDone), std::move(extra)));
}

NumberInput::NumberInput(const std::string& title, const NumberSpec& spec, double value, Callback onDone, Extra extra)
    : PanelWindow(720)
    , spec(spec)
    // (custom study's last number can be 0, below its limit)
    , value(std::clamp(value, spec.min, spec.max))
    , onDone(std::move(onDone))
    , title(title)
{
    auto* heading = text(title, 24);
    heading->setSingleLine(false);
    heading->setWidth(648);
    panel->addView(heading);

    auto* row = new brls::Box(brls::Axis::ROW);
    row->setAlignItems(brls::AlignItems::CENTER);
    row->setJustifyContent(brls::JustifyContent::CENTER);
    row->setMarginTop(22);
    row->addView(steps[0] = stepButton(-1));
    valueLabel = text("", 56);
    valueLabel->setWidth(260);
    row->addView(valueLabel);
    row->addView(steps[1] = stepButton(1));
    panel->addView(row);

    auto* range = smallText(number_value::format(spec, spec.min) + " – " + number_value::format(spec, spec.max));
    range->setMarginTop(12);
    panel->addView(range);

    auto* hint = smallText(icons(brls::BUTTON_LEFT, brls::BUTTON_RIGHT) + number_value::format(spec, spec.step) + "        "
                           + icons(brls::BUTTON_DOWN, brls::BUTTON_UP) + number_value::format(spec, spec.bigStep));
    hint->setMarginTop(10);
    panel->addView(hint);

    auto* buttons = new brls::Box(brls::Axis::ROW);
    buttons->setJustifyContent(brls::JustifyContent::CENTER);
    buttons->setMarginTop(28);
    if (extra.run)
    {
        // (a row of its own: its words can be long)
        auto* own = pill(brls::BUTTON_X, extra.label, false, [this, run = extra.run] { close(run); });
        own->setMarginTop(24);
        panel->addView(own);
        buttons->setMarginTop(14);
    }
    buttons->addView(pill(brls::BUTTON_Y, "ankinx/keyboard/type"_i18n, false, [this] { type(); }));
    buttons->addView(pill(brls::BUTTON_B, "hints/cancel"_i18n, false, [this] { close({}); }));
    buttons->addView(pill(brls::BUTTON_A, "hints/ok"_i18n, true, [this] {
        close([done = this->onDone, value = this->value] { done(value); });
    }));
    panel->addView(buttons);

    auto arrow = [this](brls::ControllerButton button, int direction, bool big) {
        panel->registerAction("", button, [this, direction, big](brls::View*) {
            brls::Time now = brls::getCPUTimeUsec();
            bool repeats   = heldDirection == direction && heldBig == big && now - heldAt < HELD_GAP_US;
            held           = repeats ? held + 1 : 0;
            heldDirection  = direction;
            heldBig        = big;
            heldAt         = now;
            press(direction, big);
            return true;
        }, true, true, brls::SOUND_FOCUS_CHANGE);
    };
    arrow(brls::BUTTON_NAV_LEFT, -1, false);
    arrow(brls::BUTTON_NAV_RIGHT, 1, false);
    arrow(brls::BUTTON_NAV_DOWN, -1, true);
    arrow(brls::BUTTON_NAV_UP, 1, true);
    show();
}

brls::Box* NumberInput::stepButton(int direction)
{
    brls::Theme theme = brls::Application::getTheme();
    auto* button      = new brls::Box(brls::Axis::ROW);
    button->setDimensions(76, 76);
    button->setCornerRadius(38);
    button->setBorderThickness(1.5f);
    button->setBorderColor(theme["brls/header/subtitle"]);
    button->setAlignItems(brls::AlignItems::CENTER);
    button->setJustifyContent(brls::JustifyContent::CENTER);
    button->addView(new Arrow(direction > 0 ? brls::FocusDirection::RIGHT : brls::FocusDirection::LEFT));
    button->addGestureRecognizer(
        new brls::TapGestureRecognizer([this, direction](brls::TapGestureStatus status, brls::Sound* sound) {
            if (status.state == brls::GestureState::UNSURE)
            {
                touched     = direction;
                touchedNext = brls::getCPUTimeUsec() + TOUCH_TRIGGER_US;
                held        = 0;
                *sound      = brls::SOUND_FOCUS_CHANGE;
                press(direction, false);
            }
            else
                touched = 0;
        }));
    return button;
}

void NumberInput::press(int direction, bool big)
{
    if (closing)
        return;
    value = number_value::move(spec, value, direction, big, held);
    show();
}

void NumberInput::show()
{
    valueLabel->setText(number_value::format(spec, value));
    // (nothing further that way)
    steps[0]->setAlpha(value <= spec.min || number_value::same(value, spec.min) ? 0.35f : 1.0f);
    steps[1]->setAlpha(value >= spec.max || number_value::same(value, spec.max) ? 0.35f : 1.0f);
}

void NumberInput::type()
{
    if (closing)
        return;
    keyboard::number(title, number_value::format(spec, value), spec.decimals > 0, [this](const std::string& typed) {
        if (number_value::parse(spec, typed, value))
            show();
        else
            brls::Application::notify("ankinx/options/invalid"_i18n);
    });
}

void NumberInput::draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style style,
                       brls::FrameContext* ctx)
{
    // A finger resting on an arrow repeats it, as a held button does.
    brls::Time now = brls::getCPUTimeUsec();
    if (touched != 0 && !closing && now >= touchedNext)
    {
        touchedNext = now + TOUCH_REPEAT_US;
        held++;
        press(touched, false);
    }
    brls::Box::draw(vg, x, y, width, height, style, ctx);
}
