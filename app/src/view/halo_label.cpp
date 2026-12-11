#include "view/halo_label.hpp"

bool HaloLabel::backdrop = false;

void HaloLabel::draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style style,
                     brls::FrameContext* ctx)
{
    if (backdrop && !getFullText().empty())
    {
        // Light letters get a dark halo, dark letters a light one (by the
        // letters, not the theme: the deck list over the forest is always
        // dark): a dense core hugging the letters, then a wider, softer glow.
        NVGcolor color  = getTextColor();
        bool lightText  = 0.299f * color.r + 0.587f * color.g + 0.114f * color.b > 0.5f;
        float size      = getFontSize();
        setTextColor(lightText ? nvgRGBA(0, 0, 0, 255) : nvgRGBA(255, 255, 255, 255));
        nvgSave(vg);
        nvgFontBlur(vg, size * 0.4f);
        brls::Label::draw(vg, x, y, width, height, style, ctx);
        brls::Label::draw(vg, x, y, width, height, style, ctx);
        nvgFontBlur(vg, size * 0.12f);
        brls::Label::draw(vg, x, y, width, height, style, ctx);
        brls::Label::draw(vg, x, y, width, height, style, ctx);
        nvgRestore(vg);
        nvgFontBlur(vg, 0);
        setTextColor(color);
    }
    brls::Label::draw(vg, x, y, width, height, style, ctx);
}
