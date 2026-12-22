#pragma once

#include <borealis.hpp>
#include <functional>
#include <string>

// A small window over the current screen, whose buttons are pills with their
// controller button: the number window, the steps window and the help.
class PanelWindow : public brls::Box
{
  public:
    explicit PanelWindow(float width);

    static void open(PanelWindow* window);

    bool isTranslucent() override { return true; }
    brls::View* getDefaultFocus() override { return panel; }

  protected:
    static brls::Label* text(const std::string& value, float size);
    // Smaller and greyed: what goes with the values.
    static brls::Label* smallText(const std::string& value);
    static std::string icons(brls::ControllerButton a, brls::ControllerButton b);

    // An action on its button and its pill (touch), as on the deck overview.
    brls::Box* pill(brls::ControllerButton key, const std::string& words, bool primary, std::function<void()> run);
    // `then` runs once the window has closed.
    void close(std::function<void()> then);

    brls::Box* panel;
    bool closing = false;
};

// The arrow of a round button. Not - and +: in a circle, those are the
// console's own buttons.
class Arrow : public brls::View
{
  public:
    explicit Arrow(brls::FocusDirection direction, float size = 26);

    void draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style style,
              brls::FrameContext* ctx) override;

  private:
    brls::FocusDirection direction;
};
