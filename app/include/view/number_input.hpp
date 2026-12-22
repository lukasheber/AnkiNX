#pragma once

#include <borealis.hpp>
#include <functional>
#include <string>

#include "util/number_value.hpp"

// A small window to change a number, over the current screen: left and right
// (or its arrows) by a step, up and down by a bigger one, faster while held,
// always within the limits it shows. Y types it on the number pad, A confirms,
// B cancels.
class NumberInput : public brls::Box
{
  public:
    using Callback = std::function<void(double)>;
    // Another choice than a number, on X ("Same as preset").
    struct Extra
    {
        std::string label;
        std::function<void()> run;
    };

    // onDone runs with the number once the window has closed, not when
    // cancelled.
    static void open(const std::string& title, const NumberSpec& spec, double value, Callback onDone,
                     Extra extra = {});

    NumberInput(const std::string& title, const NumberSpec& spec, double value, Callback onDone, Extra extra);

    void draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style style,
              brls::FrameContext* ctx) override;
    bool isTranslucent() override { return true; }
    brls::View* getDefaultFocus() override { return panel; }

  private:
    brls::Box* stepButton(int direction);
    brls::Box* pill(brls::ControllerButton key, const std::string& text, bool primary, std::function<void()> run);
    // One press (or repeat) of a direction.
    void press(int direction, bool big);
    void type();
    void show();
    void close(std::function<void()> then);

    NumberSpec spec;
    double value;
    Callback onDone;
    std::string title;
    brls::Box* panel         = nullptr;
    brls::Label* valueLabel  = nullptr;
    brls::Box* steps[2]      = { nullptr, nullptr }; // left and right
    // The button held: its direction (0: none), size, repeats and last time.
    int heldDirection = 0;
    bool heldBig      = false;
    int held          = 0;
    brls::Time heldAt = 0;
    // The finger on an arrow: its direction, and its next repeat.
    int touched           = 0;
    brls::Time touchedNext = 0;
    bool closing = false;
};
