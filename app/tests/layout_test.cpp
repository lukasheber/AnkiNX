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
#include "util/text_case.hpp"
#include "util/tiles.hpp"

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
    check(colorOf(page(""), "a") == "bfdbfe" && colorOf(page(""), "button", true) == "404040", "which are light otherwise");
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
    auto loaded = [](const std::string& html) {
        Container container;
        auto doc = document::createFromString(html, &container);
        doc->render(800);
        std::string all;
        for (const std::string& src : container.loaded)
            all += src + " ";
        return all;
    };
    const std::string page = "<p style=\"color: #c80000\">a <svg width=\"9\" height=\"9\" class=\"i\">" + shape + "</p>";
    check(loaded(page).find("svg+xml;ink,") != std::string::npos, "an inline SVG is a picture in the text's colour");
    check(loaded("<svg><path fill=\"red\"/></svg>").find(";ink") == std::string::npos, "one with its own colours keeps them");
    check(loaded("<style>.i rect { fill: #123456; }</style>" + page).find("fill:rgba(18,52,86") != std::string::npos, "the page's styles reach its shapes");
    check(largeSvgToPictures(page) == page, "a small one is laid out shape by shape");
    std::string map = "<svg viewBox=\"0 0 9 9\">";
    for (int i = 0; i < 700; i++)
        map += "<path fill=\"currentcolor\"/>";
    const std::string large = largeSvgToPictures("<div>" + map + "</svg></div>");
    check(large.find(" src=\"data:image/svg+xml;ink,%3Csvg") != std::string::npos && large.find("<path") == std::string::npos,
          "one of very many shapes comes ready made");

    const std::string svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"9\" height=\"9\"";
    check(pixel(svgInColor(svg + ">" + shape, "rgba(200,10,20,1.000)")) == "c80a14ff", "currentColor is the colour given");
    check(pixel(svgInColor("<?xml version=\"1.0\"?>" + svg + " color=\"#00ff00\">" + shape, "rgba(200,10,20,1.000)")) == "00ff00ff",
          "unless the SVG sets one");
}

// The markers of a list, in order down the page.
static std::string markers(const std::string& list)
{
    Container container;
    auto doc = document::createFromString(list, &container);
    doc->render(800);
    position clip(0, 0, 800, 600);
    doc->draw(1, 0, 0, &clip);
    std::map<float, std::string> found;
    for (const auto& [text, baseline] : container.textBaseline)
        if (text.size() > 2 && text.substr(text.size() - 2) == ". ")
            found[baseline] = text.substr(0, text.size() - 1);
    std::string all;
    for (const auto& [_, text] : found)
        all += text;
    return all;
}

static void lists()
{
    const std::string items = "<li>x</li><li>y</li><li>z</li></ol>";
    check(markers("<ol>" + items) == "1.2.3.", "a list is numbered");
    check(markers("<ol type=\"a\">" + items) == "a.b.c." && markers("<ol type=\"A\" start=\"3\">" + items) == "C.D.E.", "with letters");
    check(markers("<ol type=\"i\">" + items) == "i.ii.iii." && markers("<ol type=\"I\">" + items) == "I.II.III.", "Roman numerals");
    check(markers("<ol type=\"a\" style=\"list-style-type: decimal\">" + items) == "1.2.3.", "the style attribute goes first");
    check(markers("<ol><li>x</li><li value=\"7\">y</li><li>z</li></ol>") == "1.7.8.", "from an item's own number on");
    check(markers("<ol reversed>" + items) == "3.2.1." && markers("<ol reversed start=\"9\">" + items) == "9.8.7.", "and backwards");
}

static void capitals()
{
    check(withCase("straße élan день σας a1", TextCase::Upper) == "STRASSE ÉLAN ДЕНЬ ΣΑΣ A1", "capitals in any alphabet");
    check(withCase("ÉLAN ДЕНЬ", TextCase::Lower) == "élan день", "small letters too");
    check(withCase("élan", TextCase::Capitalize) == "Élan" && withCase("“día”", TextCase::Capitalize) == "“Día”" &&
              withCase("1st", TextCase::Capitalize) == "1st" && withCase("日本", TextCase::Capitalize) == "日本",
          "the first letter only");
    check(withCase("a\xff\xc3", TextCase::Upper) == "A\xff\xc3", "what isn't UTF-8 stays as it is");
}

static void tiling()
{
    auto shown = [](const std::vector<Tile>& all) {
        std::string out;
        for (const Tile& t : all)
            out += std::to_string((int)t.from) + "-" + std::to_string((int)t.to) + " ";
        return out;
    };
    check(shown(tiles(5, 10, 0, 30, true)) == "-5-5 5-15 15-25 25-35 ", "copies to both sides of the first");
    check(shown(tiles(0, 10, 1000, 1015, true)) == "1000-1010 1010-1020 ", "only those on screen");
    check(shown(tiles(5, 10, 0, 30, false)) == "5-15 " && tiles(5, 10, 20, 30, false).empty(), "one where it doesn't repeat");
    check(shown(tiles(0, 1, 0, 800, true)) == "0-800 ", "a strip one pixel wide is stretched");
    check(tiles(0, 3, 0, 1e9f, true).size() <= 400 && tiles(0, 0, 0, 10, true).empty(), "never too many");
}

// A hint field without scripts: the link goes, the text shows, and only its.
static void hints()
{
    auto field = [](const std::string& id) {
        return "<a class=hint href=\"anki-hint:" + id + "\"\nonclick=\"return false;\">Show</a>\n<div id=\"" + id +
               "\" class=hint style=\"display: none\">text</div>";
    };
    std::string body = field("hint1") + field("hint2");
    card_document::revealHint(body, "hint1");
    check(body.find("href=\"anki-hint:hint1\" style=\"display: none\"") != std::string::npos &&
              body.find("<div id=\"hint1\" class=hint>") != std::string::npos,
          "a hint: its link goes and its text shows");
    check(body.find(field("hint2")) != std::string::npos, "another one stays as it is");
    std::string before = body;
    card_document::revealHint(body, "hint3");
    check(body == before, "a hint that isn't there changes nothing");
}

int main()
{
    hints();
    nightMode();
    textColours();
    lists();
    capitals();
    tiling();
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
