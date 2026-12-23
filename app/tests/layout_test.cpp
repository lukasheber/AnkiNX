// Host test for where litehtml places a picture on a text line: formulas are
// pictures lowered by their depth (patches/litehtml/0006). Built with the
// desktop preview; run by app/test_scripts.sh. Exits non-zero if anything failed.
// Also the page a card is laid out in: whose colours count in night mode, and
// formulas and inline SVG in the colour of the text around them
// (patches/litehtml/0007).
#include <cmath>
#include <cstdio>
#include <cstring>
#include <litehtml.h>
#include <litehtml/render_item.h>
#include <lunasvg.h>
#include <map>
#include <string>
#include <vector>

#include "util/card_document.hpp"
#include "util/inline_svg.hpp"

using namespace litehtml;

static int failures = 0;

static void check(bool ok, const std::string& what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    failures += !ok;
}

// A font of 20 pixels: 16 above the baseline, 4 below, every letter 10 wide.
class Container : public document_container
{
  public:
    uint_ptr create_font(const font_description& descr, const document*, font_metrics* fm) override
    {
        fm->font_size = descr.size;
        fm->height = 20, fm->ascent = 16, fm->descent = 4, fm->x_height = 10, fm->ch_width = 10;
        fm->sub_shift = 4, fm->super_shift = 6;
        return 1;
    }
    void delete_font(uint_ptr) override { }
    pixel_t text_width(const char* text, uint_ptr) override { return (int)std::strlen(text) * 10; }
    void draw_text(uint_ptr, const char* text, uint_ptr, web_color, const position& pos) override
    {
        textBaseline[text] = (float)pos.y.value() + (float)pos.height.value() - 4;
    }
    pixel_t pt_to_px(float pt) const override { return (int)pt; }
    pixel_t get_default_font_size() const override { return 20; }
    const char* get_default_font_name() const override { return "x"; }
    void draw_list_marker(uint_ptr, const list_marker&) override { }
    std::string image_source(const element& el, const std::string& src) override
    {
        return el.get_attr("data-ankinx-ink") ? src + "#" + std::to_string(el.css().get_color().red) : src;
    }
    void load_image(const char* src, const char*, bool) override { loaded.push_back(src); }
    void get_image_size(const char*, const char*, size& sz) override { sz = size(40, 30); }
    void draw_image(uint_ptr, const background_layer& layer, const std::string& src, const std::string&) override
    {
        drawn       = src;
        imageBottom = (float)layer.origin_box.y.value() + (float)layer.origin_box.height.value();
    }
    void draw_solid_fill(uint_ptr, const background_layer&, const web_color&) override { }
    void draw_linear_gradient(uint_ptr, const background_layer&, const background_layer::linear_gradient&) override { }
    void draw_radial_gradient(uint_ptr, const background_layer&, const background_layer::radial_gradient&) override { }
    void draw_conic_gradient(uint_ptr, const background_layer&, const background_layer::conic_gradient&) override { }
    void draw_borders(uint_ptr, const borders&, const position&, bool) override { }
    void set_caption(const char*) override { }
    void set_base_url(const char*) override { }
    void link(const std::shared_ptr<document>&, const element::ptr&) override { }
    void on_anchor_click(const char*, const element::ptr&) override { }
    void on_mouse_event(const element::ptr&, mouse_event) override { }
    void set_cursor(const char*) override { }
    void transform_text(std::string&, text_transform) override { }
    void import_css(std::string&, const std::string&, std::string&) override { }
    void set_clip(const position&, const border_radiuses&) override { }
    void del_clip() override { }
    void get_viewport(position& viewport) const override { viewport = position(0, 0, 800, 600); }
    element::ptr create_element(const char*, const string_map&, const std::shared_ptr<document>&) override { return nullptr; }
    void get_media_features(media_features& media) const override
    {
        media.type  = media_type_screen;
        media.width = media.device_width = 800;
        media.height = media.device_height = 600;
    }
    void get_language(std::string& language, std::string& culture) const override { language = "en", culture = ""; }

    std::map<std::string, float> textBaseline;
    float imageBottom = -1000;
    std::vector<std::string> loaded;
    std::string drawn;
};

struct Placed
{
    float below;    // the picture's bottom under the baseline of its line
    float nextLine; // the next line's top under the picture's bottom
};

static Placed place(const std::string& style, const std::string& css = "")
{
    Container container;
    std::string html = "<style>" + css + "</style><div>word <img src=\"f\" style=\"" + style + "\"></div><div>next</div>";
    auto doc         = document::createFromString(html, &container);
    doc->render(800);
    position clip(0, 0, 800, 600);
    doc->draw(1, 0, 0, &clip);
    const float word = container.textBaseline["word"], next = container.textBaseline["next"];
    return { container.imageBottom - word, next - 16 - container.imageBottom };
}

static bool is(float value, float expected) { return std::abs(value - expected) <= 1; }

// The colour an element of a card's page has ("rrggbb"), or its background.
static std::string colorOf(const std::string& html, const char* what, bool background = false)
{
    Container container;
    auto doc = document::createFromString(html, &container);
    auto el  = doc->root()->select_one(what);
    if (!el)
        return "not found";
    web_color color = background ? el->css().get_bg().m_color : el->css().get_color();
    char text[16];
    std::snprintf(text, sizeof text, "%02x%02x%02x", color.red, color.green, color.blue);
    return text;
}

static void nightMode()
{
    const std::string body = "<a href=\"x\">link</a><button>b</button><p>text</p>";
    const std::string day  = ".card { color: black; background-color: white; }";
    auto page = [&](const std::string& css) { return card_document::build(body, css, "card card1 nightMode night_mode", true); };
    check(colorOf(page(day), "p") == "e6e6e6" && colorOf(page(day), "body", true) == "3a3a3a",
          "night mode beats the template's day colours");
    for (const char* own : { ".card.nightMode", ".nightMode.card", ".card.night_mode", "body.nightMode" })
    {
        std::string html = page(day + own + " { color: #ff0000; background-color: #000000; }");
        check(colorOf(html, "p") == "ff0000" && colorOf(html, "body", true) == "000000",
              std::string("a template's own night mode counts: ") + own);
    }
    std::string html = page("a { color: #00ff00; } button { background-color: #0000ff; }");
    check(colorOf(html, "a") == "00ff00" && colorOf(html, "button", true) == "0000ff", "so do its links and buttons");
    check(colorOf(page(""), "a") == "8ab4f8" && colorOf(page(""), "button", true) == "4a4a4a", "which are light otherwise");
    html = card_document::build(body, day, "card card1", false);
    check(colorOf(html, "p") == "000000" && colorOf(html, "body", true) == "ffffff", "nothing of it by day");
}

static std::string pixel(const std::string& svg)
{
    auto doc = lunasvg::Document::loadFromData(svg);
    if (!doc)
        return "not an SVG";
    auto bitmap = doc->renderToBitmap(4, 4);
    bitmap.convertToRGBA();
    const uint8_t* p = bitmap.data() + bitmap.stride() + 4;
    char text[16];
    std::snprintf(text, sizeof text, "%02x%02x%02x%02x", p[0], p[1], p[2], p[3]);
    return text;
}

static void textColours()
{
    const std::string shape = "<rect width=\"9\" height=\"9\" fill=\"currentcolor\"/></svg>";
    std::string html = inlineSvgToImages("<p style=\"color: #c80000\">a <svg width=\"9\" height=\"9\" class=\"i\">" + shape + "</p>");
    check(html.find("<img src=\"data:image/svg+xml,%3Csvg") != std::string::npos && html.find("data-ankinx-ink") != std::string::npos,
          "an inline SVG becomes a picture in the text's colour");
    check(inlineSvgToImages("<svg><path fill=\"red\"/></svg>").find("ankinx-ink") == std::string::npos, "one with its own colours keeps them");
    Container container;
    auto doc = document::createFromString(html, &container);
    doc->root()->select_one("img")->css_w().set_color(web_color(32, 32, 32)); // (as CardView does on light boxes)
    doc->render(800);
    position clip(0, 0, 800, 600);
    doc->draw(1, 0, 0, &clip);
    auto ends = [](const std::string& text, const std::string& end) {
        return text.size() > end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
    };
    check(container.loaded.size() == 2 && ends(container.loaded[0], "#200") && ends(container.loaded[1], "#32") &&
              ends(container.drawn, "#32"),
          "it follows the colour when that changes before the layout");

    const std::string svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"9\" height=\"9\"";
    check(pixel(svgInColor(svg + ">" + shape, "rgba(200,10,20,1.000)")) == "c80a14ff", "currentColor is the colour given");
    check(pixel(svgInColor("<?xml version=\"1.0\"?>" + svg + " color=\"#00ff00\">" + shape, "rgba(200,10,20,1.000)")) == "00ff00ff",
          "unless the SVG sets one");
}

int main()
{
    nightMode();
    textColours();
    check(is(place("").below, 0), "a picture stands on the baseline");
    check(is(place("vertical-align: -10px").below, 10), "lowered by a length");
    check(is(place("vertical-align: -0.5em").below, 10), "by one in em");
    check(is(place("vertical-align: -1ex").below, 10), "by one in ex (MathJax, Wikipedia)");
    check(is(place("vertical-align: 5px").below, -5), "and raised by one");
    check(is(place("vertical-align: 0").below, 0), "zero is the baseline");
    check(is(place("vertical-align: text-bottom").below, 4), "keywords still count");
    check(is(place("vertical-align: nonsense").below, 0), "anything else is ignored");
    check(is(place("margin-bottom: -8px").below, 8), "the bottom margin's edge stands on the baseline");
    check(is(place("margin-bottom: 8px").below, -8), "also when it lifts the picture");
    // A formula deeper than the text must not run into the next line.
    check(place("vertical-align: -20px").nextLine >= 0, "a deep formula keeps its room");
    check(place("vertical-align: -20px", "body { line-height: 1.5 }").nextLine >= 0, "with a line height set too");
    if (failures)
        std::printf("%d check(s) failed\n", failures);
    return failures ? 1 : 0;
}
