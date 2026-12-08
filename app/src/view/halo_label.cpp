#include "view/halo_label.hpp"

bool HaloLabel::backdrop = false;

void HaloLabel::draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style style,
                     brls::FrameContext* ctx)
{
    if (backdrop && !getFullText().empty())
    {
        // Dark letters (light theme) get a light halo, light letters a dark one:
        // a dense core hugging the letters, then a wider, softer glow.
        bool dark      = brls::Application::getThemeVariant() == brls::ThemeVariant::DARK;
        NVGcolor color = getTextColor();
        float size     = getFontSize();
        setTextColor(dark ? nvgRGBA(0, 0, 0, 255) : nvgRGBA(255, 255, 255, 255));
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
