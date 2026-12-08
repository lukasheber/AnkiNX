#pragma once

#include <borealis.hpp>

// A label with a soft halo behind its letters (a blurred copy of the text in
// the background's opposite tone), so it stays readable over a busy picture:
// the deck list over Memory Forest. Without a picture behind it draws as a
// plain label.
class HaloLabel : public brls::Label
{
  public:
    // A picture is behind the deck list (Settings > Background): halos on.
    static bool backdrop;

    void draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style style,
              brls::FrameContext* ctx) override;

    static brls::View* create() { return new HaloLabel(); }
};
