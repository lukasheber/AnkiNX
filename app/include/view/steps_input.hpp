#pragma once

#include <functional>
#include <string>
#include <vector>

#include "util/steps_value.hpp"
#include "view/panel_window.hpp"

// A small window for learning steps, over the current screen: left and right
// go from step to step, up and down make one longer or shorter, + adds one
// and X removes one. Y types them all, A confirms, B cancels.
class StepsInput : public PanelWindow
{
  public:
    using Callback = std::function<void(const std::string&)>;

    // onDone runs with the steps ("1m 10m") once the window has closed, not
    // when cancelled. `single`: always one duration, none to add or remove.
    static void open(const std::string& title, const std::string& steps, bool single, Callback onDone);

    StepsInput(const std::string& title, const std::string& steps, bool single, Callback onDone);

  private:
    // The steps on screen (the views stay, their steps change: a tap's view
    // can't be deleted by its own action).
    static constexpr int VISIBLE = 7;
    struct Column
    {
        brls::Box* box     = nullptr;
        brls::Box* value   = nullptr;
        brls::Label* label = nullptr;
        brls::Box* arrows[2] = { nullptr, nullptr }; // up and down
    };

    brls::Box* column(int index);
    brls::Box* arrow(int column, int direction);
    void select(int direction);
    void change(int direction);
    void add();
    void remove();
    void type();
    void show();

    std::string title;
    bool single;
    Callback onDone;
    std::vector<steps_value::Step> steps;
    int selected = 0;
    int first    = 0; // the first step on screen
    std::vector<Column> columns;
    brls::Label* none       = nullptr;
    brls::Label* hint       = nullptr;
    brls::Label* more[2]    = { nullptr, nullptr }; // left and right
    brls::Box* removeButton = nullptr;
};
