// Host test for where litehtml places a picture on a text line: formulas are
// pictures lowered by their depth (patches/litehtml/0006). Built with the
// desktop preview; run by app/test_scripts.sh. Exits non-zero if anything failed.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <litehtml.h>
#include <litehtml/render_item.h>
#include <map>
#include <string>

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
    void load_image(const char*, const char*, bool) override { }
    void get_image_size(const char*, const char*, size& sz) override { sz = size(40, 30); }
    void draw_image(uint_ptr, const background_layer& layer, const std::string&, const std::string&) override
    {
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

int main()
{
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
