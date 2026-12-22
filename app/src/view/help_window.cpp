#include "view/help_window.hpp"

#include <algorithm>

using namespace brls::literals;

namespace
{

constexpr float WIDTH      = 860;
constexpr float TEXT_W     = WIDTH - 72;
constexpr float MAX_HEIGHT = 420;
constexpr float SCROLL     = 90;

} // namespace

void HelpWindow::open(const std::string& title, const std::string& text)
{
    PanelWindow::open(new HelpWindow(title, text));
}

HelpWindow::HelpWindow(const std::string& title, const std::string& words)
    : PanelWindow(WIDTH)
{
    auto* heading = text(title, 24);
    heading->setSingleLine(false);
    heading->setWidth(TEXT_W);
    panel->addView(heading);

    auto* body = text(words, 20);
    body->setHorizontalAlign(brls::HorizontalAlign::LEFT);
    body->setSingleLine(false);
    body->setLineHeight(1.5f);
    // (room for the scrollbar)
    body->setWidth(TEXT_W - 24);
    body->setMaxWidth(TEXT_W - 24);
    content = new brls::Box(brls::Axis::COLUMN);
    // (the last line's descenders are outside a label's own height)
    content->setPadding(6, 0, 12, 0);
    content->addView(body);
    scroller = new brls::ScrollingFrame();
    scroller->setWidth(TEXT_W);
    scroller->setHeight(MAX_HEIGHT);
    scroller->setMarginTop(20);
    scroller->setContentView(content);
    panel->addView(scroller);

    auto* button = pill(brls::BUTTON_B, "ankinx/options/help_close"_i18n, true, [this] { close({}); });
    button->setMarginTop(16);
    panel->addView(button);
    for (brls::ControllerButton key : { brls::BUTTON_A, brls::BUTTON_X })
        panel->registerAction("", key, [this](brls::View*) {
            close({});
            return true;
        }, true, false, brls::SOUND_BACK);
    for (int direction : { -1, 1 })
        panel->registerAction("", direction > 0 ? brls::BUTTON_NAV_DOWN : brls::BUTTON_NAV_UP,
                              [this, direction](brls::View*) {
                                  float room = std::max(0.0f, content->getHeight() - scroller->getHeight());
                                  float to   = scroller->getContentOffsetY() + direction * SCROLL;
                                  scroller->setContentOffsetY(std::clamp(to, 0.0f, room), true);
                                  return true;
                              }, true, true, brls::SOUND_NONE);
}

void HelpWindow::draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style style,
                      brls::FrameContext* ctx)
{
    // As tall as its text, once that is laid out (the window is still fading
    // in: this doesn't show).
    if (!fitted && content->getHeight() > 0)
    {
        fitted = true;
        if (content->getHeight() < MAX_HEIGHT)
            scroller->setHeight(content->getHeight() + 1);
    }
    PanelWindow::draw(vg, x, y, width, height, style, ctx);
}
