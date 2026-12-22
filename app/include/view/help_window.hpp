#pragma once

#include "view/panel_window.hpp"

// What an option does, over the current screen: up and down (or a finger)
// scroll a long text; A, B or X close it.
class HelpWindow : public PanelWindow
{
  public:
    static void open(const std::string& title, const std::string& text);

    HelpWindow(const std::string& title, const std::string& text);

    void draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style style,
              brls::FrameContext* ctx) override;

  private:
    brls::ScrollingFrame* scroller = nullptr;
    brls::Box* content             = nullptr;
    bool fitted                    = false;
};
