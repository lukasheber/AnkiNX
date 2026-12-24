#pragma once

#include <functional>
#include <litehtml.h>

// Night mode makes the card's text light. Where the card paints a light
// background of its own (a highlight, a code block), that text would be light
// on light (as it is in Anki and AnkiDroid): text there still in night mode's
// colour is made dark. Colours the card sets itself, on that background or
// inside it, are kept: also when they are night mode's own (white on green).
inline void darkenTextOnLightBackgrounds(const litehtml::document::ptr& doc)
{
    using namespace litehtml;
    element::ptr root  = doc ? doc->root() : nullptr;
    element::ptr night = root ? root->select_one(".nightMode") : nullptr;
    if (!night)
        return;
    auto luminance = [](web_color c) { return (0.2126 * c.red + 0.7152 * c.green + 0.0722 * c.blue) / 255.0; };
    web_color nightText = night->css().get_color();
    if (luminance(nightText) < 0.5)
        return;
    auto setsColor = [](const element::ptr& el) {
        auto tag = std::dynamic_pointer_cast<html_tag>(el);
        if (!tag)
            return false;
        const property_value& color = tag->get_style().get_property(_color_);
        return color.is<web_color>() && !color.get<web_color>().is_current_color;
    };
    std::function<void(const element::ptr&, bool)> visit = [&](const element::ptr& el, bool darken) {
        web_color bg = el->css().get_bg().m_color;
        if (bg.alpha >= 128)
            darken = luminance(bg) > 0.6;
        if (darken && setsColor(el))
            darken = false;
        if (darken && el->css().get_color() == nightText)
            el->css_w().set_color(web_color(32, 32, 32));
        for (const auto& child : el->children())
            visit(child, darken);
    };
    visit(night, false);
}
