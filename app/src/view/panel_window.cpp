#include "view/panel_window.hpp"

#include <utility>

PanelWindow::PanelWindow(float width)
    : brls::Box(brls::Axis::COLUMN)
{
    brls::Theme theme = brls::Application::getTheme();
    setAlignItems(brls::AlignItems::CENTER);
    setJustifyContent(brls::JustifyContent::CENTER);
    setBackgroundColor(theme["brls/backdrop"]);

    panel = new brls::Box(brls::Axis::COLUMN);
    panel->setWidth(width);
    panel->setAlignItems(brls::AlignItems::CENTER);
    panel->setPadding(30, 36, 30, 36);
    panel->setCornerRadius(12);
    panel->setBackgroundColor(theme["brls/background"]);
    panel->setFocusable(true);
    panel->setHideHighlight(true);
    addView(panel);
}

void PanelWindow::open(PanelWindow* window) { brls::Application::pushActivity(new brls::Activity(window)); }

brls::Label* PanelWindow::text(const std::string& value, float size)
{
    auto* label = new brls::Label();
    label->setText(value);
    label->setFontSize(size);
    label->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    return label;
}

brls::Label* PanelWindow::smallText(const std::string& value)
{
    auto* label = text(value, 18);
    label->setTextColor(brls::Application::getTheme()["brls/header/subtitle"]);
    return label;
}

std::string PanelWindow::icons(brls::ControllerButton a, brls::ControllerButton b)
{
    return brls::Hint::getKeyIcon(a, true) + brls::Hint::getKeyIcon(b, true) + "  ";
}

brls::Box* PanelWindow::pill(brls::ControllerButton key, const std::string& words, bool primary,
                             std::function<void()> run)
{
    brls::Theme theme = brls::Application::getTheme();
    auto* button      = new brls::Box(brls::Axis::ROW);
    button->setHeight(52);
    button->setAlignItems(brls::AlignItems::CENTER);
    button->setPadding(0, 24, 0, 24);
    button->setMarginLeft(6);
    button->setMarginRight(6);
    button->setCornerRadius(26);
    auto* label = text(brls::Hint::getKeyIcon(key, true) + "  " + words, 20);
    if (primary)
    {
        button->setBackgroundColor(nvgRGB(0x3b, 0x82, 0xf6)); // (Study now's)
        label->setTextColor(nvgRGB(255, 255, 255));
    }
    else
    {
        button->setBorderThickness(1.5f);
        button->setBorderColor(theme["brls/header/subtitle"]);
    }
    button->addView(label);
    button->addGestureRecognizer(new brls::TapGestureRecognizer(button, run));
    panel->registerAction(words, key, [run](brls::View*) {
        run();
        return true;
    }, true, false, key == brls::BUTTON_B ? brls::SOUND_BACK : brls::SOUND_CLICK);
    return button;
}

void PanelWindow::close(std::function<void()> then)
{
    if (closing)
        return;
    closing = true;
    brls::Application::popActivity(brls::TransitionAnimation::FADE, [then] {
        if (then)
            then();
    });
}

Arrow::Arrow(brls::FocusDirection direction, float size)
    : direction(direction)
{
    bool sideways = direction == brls::FocusDirection::LEFT || direction == brls::FocusDirection::RIGHT;
    float depth   = size * 22 / 26;
    setDimensions(sideways ? depth : size, sideways ? size : depth);
}

void Arrow::draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style style,
                 brls::FrameContext* ctx)
{
    nvgBeginPath(vg);
    if (direction == brls::FocusDirection::LEFT || direction == brls::FocusDirection::RIGHT)
    {
        // (a little towards its point: a triangle's weight is at its base)
        float sign = direction == brls::FocusDirection::RIGHT ? 1 : -1;
        float base = sign > 0 ? x + 3 : x + width - 3;
        nvgMoveTo(vg, base, y);
        nvgLineTo(vg, base + sign * width, y + height / 2);
        nvgLineTo(vg, base, y + height);
    }
    else
    {
        bool down  = direction == brls::FocusDirection::DOWN;
        float base = down ? y : y + height;
        nvgMoveTo(vg, x, base);
        nvgLineTo(vg, x + width / 2, down ? y + height : y);
        nvgLineTo(vg, x + width, base);
    }
    nvgClosePath(vg);
    nvgFillColor(vg, a(ctx->theme["brls/text"]));
    nvgFill(vg);
}
