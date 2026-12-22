#include "view/steps_input.hpp"

#include <algorithm>
#include <utility>

#include "util/keyboard.hpp"

using namespace brls::literals;

namespace
{

// More than anyone uses; the text field's limit is about this many.
constexpr size_t MAX_STEPS = 20;
constexpr float COLUMN_W   = 92;
constexpr float ARROW_H    = 46;

void showIf(brls::View* view, bool on)
{
    view->setVisibility(on ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
}

} // namespace

void StepsInput::open(const std::string& title, const std::string& steps, bool single, Callback onDone)
{
    PanelWindow::open(new StepsInput(title, steps, single, std::move(onDone)));
}

StepsInput::StepsInput(const std::string& title, const std::string& text_, bool single, Callback onDone)
    : PanelWindow(860)
    , title(title)
    , single(single)
    , onDone(std::move(onDone))
{
    steps_value::parse(text_, steps);
    if (single)
        steps.resize(1, steps_value::after({}, 0));
    selected = std::max(0, (int)steps.size() - 1);

    auto* heading = text(title, 24);
    heading->setSingleLine(false);
    heading->setWidth(788);
    panel->addView(heading);

    auto* row = new brls::Box(brls::Axis::ROW);
    row->setAlignItems(brls::AlignItems::CENTER);
    row->setJustifyContent(brls::JustifyContent::CENTER);
    row->setMarginTop(14);
    row->setHeight(2 * ARROW_H + 64);
    auto dots = [this, row](int side) {
        more[side] = text("…", 26);
        more[side]->setWidth(36);
        row->addView(more[side]);
    };
    dots(0);
    for (int i = 0; i < VISIBLE; i++)
        row->addView(column(i));
    none = text("ankinx/options/steps_none"_i18n, 22);
    none->setTextColor(brls::Application::getTheme()["brls/header/subtitle"]);
    row->addView(none);
    dots(1);
    panel->addView(row);

    std::string changes = icons(brls::BUTTON_DOWN, brls::BUTTON_UP) + "ankinx/options/steps_change"_i18n;
    std::string choose  = icons(brls::BUTTON_LEFT, brls::BUTTON_RIGHT) + "ankinx/options/steps_select"_i18n + "        ";
    hint                = smallText(single ? changes : choose + changes);
    hint->setMarginTop(8);
    panel->addView(hint);

    if (!single)
    {
        auto* edit = new brls::Box(brls::Axis::ROW);
        edit->setJustifyContent(brls::JustifyContent::CENTER);
        edit->setMarginTop(24);
        edit->addView(pill(brls::BUTTON_START, "ankinx/options/steps_add"_i18n, false, [this] { add(); }));
        edit->addView(removeButton = pill(brls::BUTTON_X, "ankinx/options/steps_remove"_i18n, false, [this] { remove(); }));
        panel->addView(edit);
    }
    auto* buttons = new brls::Box(brls::Axis::ROW);
    buttons->setJustifyContent(brls::JustifyContent::CENTER);
    buttons->setMarginTop(single ? 28 : 14);
    buttons->addView(pill(brls::BUTTON_Y, "ankinx/keyboard/type"_i18n, false, [this] { type(); }));
    buttons->addView(pill(brls::BUTTON_B, "hints/cancel"_i18n, false, [this] { close({}); }));
    buttons->addView(pill(brls::BUTTON_A, "hints/ok"_i18n, true, [this] {
        close([done = this->onDone, value = steps_value::join(steps)] { done(value); });
    }));
    panel->addView(buttons);

    auto key = [this](brls::ControllerButton button, std::function<void()> run) {
        panel->registerAction("", button, [run](brls::View*) {
            run();
            return true;
        }, true, true, brls::SOUND_FOCUS_CHANGE);
    };
    key(brls::BUTTON_NAV_LEFT, [this] { select(-1); });
    key(brls::BUTTON_NAV_RIGHT, [this] { select(1); });
    key(brls::BUTTON_NAV_UP, [this] { change(1); });
    key(brls::BUTTON_NAV_DOWN, [this] { change(-1); });
    show();
}

// One step: its value between an arrow up and one down (seen while selected).
brls::Box* StepsInput::column(int index)
{
    Column c;
    c.box = new brls::Box(brls::Axis::COLUMN);
    c.box->setAlignItems(brls::AlignItems::CENTER);
    c.box->setMarginLeft(4);
    c.box->setMarginRight(4);
    c.box->addView(c.arrows[0] = arrow(index, 1));
    c.value = new brls::Box(brls::Axis::ROW);
    c.value->setDimensions(COLUMN_W, 64);
    c.value->setCornerRadius(8);
    c.value->setAlignItems(brls::AlignItems::CENTER);
    c.value->setJustifyContent(brls::JustifyContent::CENTER);
    c.label = text("", 28);
    c.label->setSingleLine(true);
    c.label->setMaxWidth(COLUMN_W - 8);
    c.value->addView(c.label);
    c.value->addGestureRecognizer(new brls::TapGestureRecognizer(c.value, [this, index] {
        selected = first + index;
        show();
    }));
    c.box->addView(c.value);
    c.box->addView(c.arrows[1] = arrow(index, -1));
    columns.push_back(c);
    return c.box;
}

brls::Box* StepsInput::arrow(int index, int direction)
{
    auto* box = new brls::Box(brls::Axis::ROW);
    box->setDimensions(COLUMN_W, ARROW_H);
    box->setAlignItems(brls::AlignItems::CENTER);
    box->setJustifyContent(brls::JustifyContent::CENTER);
    box->addView(new Arrow(direction > 0 ? brls::FocusDirection::UP : brls::FocusDirection::DOWN, 22));
    box->addGestureRecognizer(new brls::TapGestureRecognizer(box, [this, index, direction] {
        if (first + index == selected)
            change(direction);
    }));
    return box;
}

void StepsInput::select(int direction)
{
    if (closing || steps.empty())
        return;
    selected = std::clamp(selected + direction, 0, (int)steps.size() - 1);
    show();
}

void StepsInput::change(int direction)
{
    if (closing || steps.empty())
        return;
    steps[selected] = steps_value::move(steps[selected], direction);
    show();
}

void StepsInput::add()
{
    if (closing || steps.size() >= MAX_STEPS)
        return;
    steps_value::Step step = steps_value::after(steps, selected);
    if (!steps.empty())
        selected++;
    steps.insert(steps.begin() + selected, step);
    show();
}

void StepsInput::remove()
{
    if (closing || steps.empty())
        return;
    steps.erase(steps.begin() + selected);
    selected = std::max(0, std::min(selected, (int)steps.size() - 1));
    show();
}

void StepsInput::type()
{
    if (closing)
        return;
    keyboard::text(title + " (" + (single ? "10m" : "1m 10m 1d") + ")", steps_value::join(steps), 60,
                   [this](const std::string& typed) {
                       std::vector<steps_value::Step> parsed;
                       if (!steps_value::parse(typed, parsed) || (single && parsed.size() != 1))
                       {
                           brls::Application::notify("ankinx/options/invalid"_i18n);
                           return;
                       }
                       steps    = parsed;
                       selected = std::max(0, (int)steps.size() - 1);
                       show();
                   });
}

void StepsInput::show()
{
    brls::Theme theme = brls::Application::getTheme();
    int count         = (int)steps.size();
    // The selected step is on screen, and no place is left empty.
    first = std::clamp(first, std::max(0, selected - VISIBLE + 1), std::max(0, selected));
    first = std::min(first, std::max(0, count - VISIBLE));
    for (int i = 0; i < VISIBLE; i++)
    {
        Column& c    = columns[i];
        bool on      = first + i < count;
        bool current = on && first + i == selected;
        showIf(c.box, on);
        if (!on)
            continue;
        c.label->setText(steps[first + i].text);
        c.label->setTextColor(current ? theme["brls/text"] : theme["brls/header/subtitle"]);
        c.value->setBorderThickness(current ? 3 : 1);
        c.value->setBorderColor(current ? theme["brls/highlight/color1"] : theme["brls/header/subtitle"]);
        for (brls::Box* arrow : c.arrows)
            arrow->setVisibility(current ? brls::Visibility::VISIBLE : brls::Visibility::INVISIBLE);
    }
    showIf(none, count == 0);
    more[0]->setAlpha(first > 0 ? 1 : 0);
    more[1]->setAlpha(first + VISIBLE < count ? 1 : 0);
    if (removeButton)
        removeButton->setAlpha(count == 0 ? 0.35f : 1);
    hint->setAlpha(count == 0 ? 0.35f : 1);
}
