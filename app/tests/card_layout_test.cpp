// Host test for how cards are laid out: the CSS that shared decks use and
// litehtml lacks or gets wrong (patches/litehtml), and where lines may end
// (util/line_break). The expected boxes are those of a browser. Built with the
// desktop preview; run by app/test_scripts.sh. Exits non-zero if anything failed.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <litehtml.h>
#include <litehtml/render_item.h>
#include <string>
#include <vector>

#include "util/card_document.hpp"
#include "util/line_break.hpp"
#include "util/night_text.hpp"

using namespace litehtml;

static int failures = 0;

static void check(bool ok, const std::string& what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    failures += !ok;
}

static void same(const std::string& got, const std::string& expected, const std::string& what)
{
    check(got == expected, what);
    if (got != expected)
        std::printf("     got      %s\n     expected %s\n", got.c_str(), expected.c_str());
}

// Every letter is half as wide as the font is large (Chinese and Japanese ones
// as wide), and reaches four fifths of the size above the baseline.
class Container : public document_container
{
  public:
    uint_ptr create_font(const font_description& descr, const document*, font_metrics* fm) override
    {
        const float size = (float)descr.size;
        fm->font_size    = size;
        fm->height = size, fm->ascent = size * 0.8f, fm->descent = size * 0.2f;
        fm->x_height = size / 2, fm->ch_width = size / 2, fm->sub_shift = size / 5, fm->super_shift = size / 3;
        sizes.push_back(size);
        return sizes.size();
    }
    void delete_font(uint_ptr) override { }
    pixel_t text_width(const char* text, uint_ptr font) override
    {
        float width = 0;
        for (const char* c = text; *c; c++)
            if ((*c & 0xC0) != 0x80)
                width += (unsigned char)*c >= 0xE3 ? 1.0f : 0.5f;
        return width * sizes[font - 1];
    }
    void draw_text(uint_ptr, const char* text, uint_ptr, web_color, const position& pos) override
    {
        if (!drawn.empty() && std::abs((float)pos.y - lastTop) > 1)
            drawn += "|";
        lastTop = (float)pos.y;
        drawn += text;
    }
    pixel_t pt_to_px(float pt) const override { return pt; }
    pixel_t get_default_font_size() const override { return 20; }
    const char* get_default_font_name() const override { return "x"; }
    void draw_list_marker(uint_ptr, const list_marker& marker) override
    {
        char text[64];
        std::snprintf(text, sizeof text, "(%d at %.0f,%.0f)", (int)marker.marker_type, (float)marker.pos.x - 20, (float)marker.pos.y - 20);
        drawn += text;
    }
    void load_image(const char*, const char*, bool) override { }
    void get_image_size(const char*, const char*, size& sz) override { sz = size(200, 100); }
    void draw_image(uint_ptr, const background_layer&, const std::string&, const std::string&) override { }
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
    void get_viewport(position& viewport) const override { viewport = position(0, 0, 440, 400); }
    element::ptr create_element(const char*, const string_map&, const std::shared_ptr<document>&) override { return nullptr; }
    void get_media_features(media_features& media) const override
    {
        media.type  = media_type_screen;
        media.width = media.device_width = 440;
        media.height = media.device_height = 400;
    }
    void get_language(std::string& language, std::string& culture) const override { language = "en", culture = ""; }
    void split_text(const char* text, const std::function<void(const char*)>& onWord,
                    const std::function<void(const char*)>& onSpace) override
    {
        line_break::split(text, onWord, onSpace);
    }
    bool can_break_between(const std::string& before, const std::string& after, bool keepAll) const override
    {
        return line_break::allowed(before, after, keepAll);
    }

    std::vector<float> sizes;
    std::string drawn; // "|" where a new line begins (spaces at its end are left out)
    float lastTop = 0;
};

// A card 400 wide with a margin of 20 around it, its text 20 high.
struct Card
{
    Container container;
    document::ptr doc;

    explicit Card(const std::string& body, const std::string& css = "", bool night = false)
    {
        const std::string base = ".card { font-size: 20px; line-height: 20px; } b, i { font-weight: normal; font-style: normal; }"
                                 ".b { display: inline-block; width: 60px; height: 20px; }";
        doc = document::createFromString(card_document::build(body, base + css, night ? "card card1 nightMode night_mode" : "card card1", night), &container,
                                         card_document::browserCss());
        doc->render(440);
    }

    element::ptr find(const char* what) { return doc->root()->select_one(what); }

    // "x,y wxh" of an element's content, from the card's corner
    std::string box(const char* what)
    {
        auto el = find(what);
        if (!el)
            return "none";
        const position p = el->get_placement();
        char text[64];
        std::snprintf(text, sizeof text, "%.0f,%.0f %.0fx%.0f", (float)p.x - 20, (float)p.y - 20, (float)p.width, (float)p.height);
        return text;
    }

    std::string lines()
    {
        position clip(0, 0, 440, 4000);
        doc->draw(1, 0, 0, &clip);
        return container.drawn;
    }
};

static std::string box(const std::string& body, const char* what = "#a", const std::string& css = "")
{
    return Card(body, css).box(what);
}

static std::string lines(const std::string& text, const std::string& style = "")
{
    return Card("<div style=\"width: 100px; " + style + "\">" + text + "</div>").lines();
}

// Where a line may end in a text, shown as "|"
static std::string cuts(const std::string& text)
{
    std::string ret;
    line_break::split(
        text, [&](const char* word) { ret += ret.empty() || ret.back() == ' ' ? word : std::string("|") + word; },
        [&](const char*) { ret += " "; });
    return ret;
}

static void lineEnds()
{
    same(cuts("a well-known (e.g.) \"x\", 3/4"), "a well-|known (e.g.) \"x\", 3/4", "a line may end after a hyphen");
    same(cuts("COVID-19 x=-1 -5 +5 foo(bar)"), "COVID-|19 x=-1 -5 +5 foo(bar)", "but not between a minus and its number");
    same(cuts("これは、「テスト」です。"), "こ|れ|は、|「テ|ス|ト」|で|す。", "Japanese: anywhere but at a mark's wrong side");
    same(cuts("漢字abc漢"), "漢|字|abc|漢", "and next to Latin words");
    same(cuts("한국어를"), "한|국|어|를", "Korean");
    same(cuts("one—two…three"), "one|—|two…|three", "dashes and dots");
    same(cuts("a\u00a0b x\u2060y l\u2019eau \u201chi\u201d"), "a\u00a0b xy l\u2019eau \u201chi\u201d", "not at a no-break space or in quotes");
    same(cuts("a\u200bb co\u00adop"), "a|b coop", "characters that only say where to break are not shown");
    same(cuts("👍🏽👨‍👩‍👧🇯🇵🇺🇸"), "👍🏽|👨‍👩‍👧|🇯🇵|🇺🇸", "emoji stay whole");
    same(cuts("か\u3099e\u0301"), "か\u3099|e\u0301", "accents stay on their letter");
    check(line_break::allowed("漢", "字") && !line_break::allowed("漢", "字", true) && line_break::allowed("。", "字", true),
          "word-break: keep-all");
    check(!line_break::allowed("word", ",") && line_break::allowed("\uFFFC", "a") && !line_break::allowed("\uFFFC", "."),
          "around pictures and across elements");
}

static void longWords()
{
    same(lines("aaaaaaaaaabbbbbbbbbbcc"), "aaaaaaaaaa|bbbbbbbbbb|cc", "a word too long for a line is broken");
    same(lines("xx aaaaaaaaaabbbbbb"), "xx|aaaaaaaaaa|bbbbbb", "on a line of its own");
    same(lines("aaaaaaaaaabb", "overflow-wrap: normal"), "aaaaaaaaaabb", "unless the card says not to");
    same(lines("aaaaaaaaaabb", "white-space: nowrap"), "aaaaaaaaaabb", "or not to wrap at all");
    same(lines("xx aaaaaaaaaa", "word-break: break-all"), "xx aaaaaaa|aaa", "word-break: break-all");
    same(lines("aaaaaaa <b>bbb</b>, c"), "aaaaaaa|bbb, c", "a comma stays with the word before it");
    same(lines("aaaaaaa <b>bb</b>bb"), "aaaaaaa|bbbb", "a word stays whole across elements");
    same(lines("aaaaaaa <span style=\"white-space: nowrap\">b c</span> d"), "aaaaaaa|b c d", "a span that doesn't wrap goes whole");
}

static void outerMargins()
{
    const std::string p = "p { margin: 30px 0; }";
    same(box("<div><div><p id=a>x</p></div></div>", "#a", p), "0,10 400x20", "a margin goes up through the boxes it begins");
    same(box("<p>x</p><div><div><p id=a>y</p></div></div>", "#a", p), "0,60 400x20", "and meets the one before them");
    same(box("<div id=a style=\"overflow: hidden\"><p>x</p></div>", "#a", p), "0,0 400x80", "not out of a box of its own");
    same(box("<div id=a style=\"display: flow-root\"><p>x</p></div>", "#a", p), "0,0 400x80", "display: flow-root is one");
    same(box("<div style=\"display: flex\"><div id=a><p>x</p></div></div>", "#a", p), "0,0 10x80", "a flex item too");
    same(box("<div>x</div><p></p><p></p><div id=a>y</div>", "#a", p), "0,50 400x20", "those of empty paragraphs are one");
    same(box("<div>x</div><hr style=\"height: 0; margin: 16px 0\"><div id=a>y</div>"), "0,52 400x20", "a line is never lost between its margins");
    same(box("<i style=\"float: left; width: 9px; height: 50px\"></i><p id=a style=\"clear: both\">x</p>", "#a", p), "0,50 400x20",
         "a cleared box is right below the float");
}

static void sizes()
{
    same(box("<div id=a style=\"width: calc(100% - 2 * 30px)\">x</div>"), "0,0 340x20", "calc()");
    same(box("<div id=a style=\"width: min(50%, 300px)\">x</div>") + " " + box("<div id=a style=\"width: clamp(100px, 10%, 200px)\">x</div>"),
         "0,0 200x20 0,0 100x20", "min() and clamp()");
    same(box("<div id=a style=\"--w: 50px; width: var(--w); --w: 70px\">x</div>"), "0,0 70x20", "the last value of a variable counts");
    same(box("<div><div id=a style=\"height: 50%\">x</div></div>"), "0,0 400x20", "half of an unknown height is none");
    same(box("<div style=\"height: 80px\"><div id=a style=\"height: 50%\">x</div></div>"), "0,0 400x40", "half of a known one");
    same(box("<div style=\"height: 60px\"><img id=a style=\"max-height: 50%\"></div>"), "0,0 60x30", "a picture in its box");
    same(box("<div id=a style=\"margin-inline: 10px; padding-block: 5px\">x</div>"), "10,5 380x20", "sides by writing direction");
    same(box("<div hidden>x</div><div id=a>y</div>"), "0,0 400x20", "hidden");
}

static void flex()
{
    const std::string row = "#r { display: flex; }";
    same(box("<div id=r style=\"gap: 10px\"><i class=b></i><i class=b id=a></i></div>", "#a", row), "70,0 60x20", "gap");
    same(box("<div id=r style=\"justify-content: space-between\"><script>1</script><i class=b id=a></i><b hidden>x</b><i class=b></i></div>", "#a", row),
         "0,0 60x20", "what isn't shown is no item");
    same(box("<div id=r style=\"justify-content: center; height: 60px; align-items: center\"><i class=b id=a style=\"position: absolute\"></i>"
             "<i class=b></i></div>", "#a", row), "170,20 60x20", "nor is what is positioned, which stays in the middle");
    same(box("<div id=r><i class=b></i><span style=\"display: contents\"><i class=b></i><i class=b id=a></i></span></div>", "#a", row),
         "120,0 60x20", "display: contents");
    same(box("<button id=b style=\"width: 100px; height: 60px; margin: 0; padding: 0; border: 0\"><i class=b id=a></i></button>"), "20,18 60x20",
         "a button's content is in its middle");
}

static void breaksInFlex()
{
    same(box("<div id=a style=\"display: flex\">xx<br>xxx</div>"), "0,0 400x40", "a line break in a flex box");
    same(box("<div id=a style=\"display: flex; flex-direction: column\">xx<br><br>xxx</div>"), "0,0 400x60", "an empty line in one");
    same(box("<div id=a style=\"display: flex\"><br></div>"), "0,0 400x20", "only a line break");
    same(box("<div id=a style=\"display: grid\">xx<br>xxx <b>x</b></div>"), "0,0 400x60", "a line break in a grid");
    same(box("<div style=\"display: flex\">xx<br>xxx<b id=a>x</b></div>"), "30,0 10x40", "what comes after the text beside it");
}

// Boxes that measure what is in them, one in another: the time must not multiply.
static void nesting()
{
    auto begin = std::chrono::steady_clock::now();
    for (const char* open : { "<div style=\"display: flex\"><div>", "<div style=\"display: flex; flex-direction: column\">",
                              "<div style=\"display: grid\">", "<table cellspacing=0 cellpadding=0><tr><td>",
                              "<div style=\"display: inline-flex\"><div style=\"width: fit-content\">" })
    {
        std::string body;
        for (int i = 0; i < 25; i++)
            body += open;
        same(box(body + "<b id=a class=b></b>"), "0,0 60x20", std::string("25 in one another: ") + open);
    }
    // Tags that are never closed, thousands of times: they must not use up the stack.
    for (const char* open : { "<div>", "<b>", "<div style=\"display: flex\">", "<table><tr><td>" })
    {
        std::string body;
        for (int i = 0; i < 3000; i++)
            body += open;
        check(Card(body + "<i>last</i>").lines().find("last") != std::string::npos, std::string("3000 of ") + open);
    }
    auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin).count();
    check(took < 5000, "boxes in boxes are laid out in time (" + std::to_string(took) + " ms)");
    same(box("<div style=\"display: flex; width: 0; gap: 10px\"><i style=\"width: 0\"></i><i id=a style=\"width: 0\"></i></div>"),
         "10,0 0x0", "a full line with nothing in it to make narrower");
    same(box("<table cellspacing=0 cellpadding=0><tr><td><div>x</div><i id=a style=\"position: absolute; width: 50px\">x</i></td></tr></table>"),
         "0,20 50x20", "a pinned box in a cell stays under the text before it");
}

static void columns()
{
    const std::string col = "#r { display: flex; flex-direction: column; } p { margin: 0; }";
    same(box("<div id=r><div id=a style=\"width: 100px; margin: 0 auto\">x</div></div>", "#a", col), "150,0 100x20",
         "margins of auto centre a column's item");
    same(box("<div id=r><div id=a style=\"margin-inline: auto\">xx</div></div>", "#a", col), "190,0 20x20",
         "which is then as wide as its text");
    same(box("<div id=r><p>x</p><div id=a style=\"width: min(300px, calc(100% - 20px)); margin: 0 auto\">x</div></div>", "#a", col),
         "50,20 300x20", "or as it says");
    same(box("<div id=r style=\"align-items: flex-end\"><p id=a style=\"box-sizing: border-box; width: 200px; padding: 10px\">x</p></div>",
             "#a", col), "210,10 180x20", "with its padding in it");
    same(box("<div id=r><p>x</p><p id=a style=\"width: 900px\">x</p></div>", "p", col), "0,0 400x20", "one too wide leaves the others alone");
    same(box("<div id=r style=\"min-height: 100px\"><p>x</p><p id=a style=\"flex: 1\">x</p></div>", "#a", col), "0,20 400x80",
         "a minimum height is filled");
    same(box("<div id=r style=\"min-height: 100px; justify-content: center\"><p id=a>x</p></div>", "#a", col), "0,40 400x20",
         "and has a middle");
    same(box("<div id=r style=\"max-height: 200px; justify-content: center\"><p id=a>x</p></div>", "#a", col), "0,0 400x20",
         "a maximum height isn't");
    same(box("<div id=r style=\"max-height: 30px\"><p>x</p><p>x</p><p id=a>x</p></div>", "#a", col), "0,40 400x20",
         "nor does it make a second column");
    const std::string row = "#r { display: flex; }";
    same(box("<div id=r style=\"min-height: 100px; align-items: center\"><i class=b id=a></i></div>", "#a", row), "0,40 60x20",
         "the middle of a minimum height");
    same(box("<div id=r style=\"height: 100px; align-content: center; align-items: end\"><i class=b id=a></i></div>", "#a", row), "0,80 60x20",
         "align-content is for boxes that wrap");
    same(box("<div id=r style=\"height: 100px\"><i class=b id=a style=\"margin-top: auto\"></i><i class=b></i></div>", "#a", row), "0,80 60x20",
         "margins of auto across a row");
    same(box("<div id=r><i class=b></i><i class=b id=a style=\"margin-left: auto\"></i><i class=b></i></div>", "#a", row), "280,0 60x20",
         "and along it");
}

static void contents()
{
    auto shown = [](const std::string& body, const std::string& css) { return Card(body, css).lines(); };
    same(shown("<p>x</p><p>y</p>", "p { counter-increment: n; margin: 0 } p::before { content: counter(n) \"/\" counter(n, lower-alpha) \" \" }"),
         "1/a x|2/b y", "counters");
    same(shown("<p data-t=\"hi\">x</p>", "p::after { content: \" \" attr(data-t) var(--e) } p { --e: \"!\"; margin: 0 }"), "x hi!",
         "content from attributes and variables");
    same(shown("<q>x</q>", ""), "\u201cx\u201d", "quotes");
    same(shown("<style>.x { color: red }</style>a<script>1</script>b", ""), "ab", "styles and scripts are not shown");
}

static void selectors()
{
    auto width = [](const std::string& css, const std::string& body = "<div class=p><div id=a class=q>x</div></div>") {
        const std::string b = Card(body, css).box("#a");
        return b.substr(b.find(' ') + 1);
    };
    same(width(".p { .q { width: 50px } }"), "50x20", "rules inside rules");
    same(width(".p { & > .q { width: 50px } @media (min-width: 9999px) { .q { width: 70px } } }"), "50x20", "with & and @media");
    same(width(".q { .p & { width: 50px } }"), "50x20", "and & at the end");
    same(width(".p:has(> .q) { width: 50px }"), "50x20", ":has()");
    same(width(":is(.x, .p) :where(.q) { width: 50px } div { width: 60px }"), "50x20", ":is() and :where()");
    same(width("@layer one, two; @layer two { .q { width: 50px } } @layer one { #a { width: 70px } }"), "50x20", "the later layer wins");
    same(width("@layer one { #a { width: 70px } } .q { width: 50px }"), "50x20", "and what is in none over all");
    same(width(".p { container-type: inline-size } @container (min-width: 300px) { #a { width: 50px } } "
               "@container (min-width: 500px) { #a { width: 70px } }"), "50x20", "@container");
    same(width("@supports (display: grid) { #a { width: 50px } } @supports (display: nothing) { #a { width: 70px } }"), "50x20", "@supports");
}

static void widths()
{
    same(box("<div id=a style=\"width: fit-content\">xx</div>") + " " + box("<div id=a style=\"width: fit-content; margin: 0 auto\">xx</div>"),
         "0,0 20x20 190,0 20x20", "fit-content, also in the middle");
    same(box("<div id=a style=\"width: max-content\">xx yy</div>") + " " + box("<div id=a style=\"width: min-content\">xx yyy</div>"),
         "0,0 50x20 0,0 30x40", "max-content and min-content");
    same(box("<div id=a style=\"box-sizing: border-box; max-width: 200px; padding: 0 20px\">x</div>"), "20,0 160x20",
         "a maximum width has the padding in it");
    same(box("<div id=a style=\"display: inline-block\">aa<span style=\"margin-left: 15px\">b</span></div>"), "0,0 45x20",
         "margins in a line count");
    same(box("<div style=\"position: relative; width: 100px\"><div id=a style=\"position: absolute; right: 0\">xx</div></div>"), "80,0 20x20",
         "a pinned box is as wide as its text");
    same(box("<i class=b style=\"float: left\"></i><div id=a style=\"overflow: hidden\">x</div>"), "60,0 340x20",
         "a box of its own is beside the float");
    same(box("<i class=b style=\"float: right\"></i><i class=b id=a style=\"float: right\"></i>"), "280,0 60x20", "floats side by side");
    same(box("<center><table id=a cellspacing=0 cellpadding=0><tr><td>xx</td></tr></table></center>"), "190,0 20x20", "<center>");
}

// Chrome's boxes, with a font as wide as this one.
static void tables()
{
    same(box("<table><tr><td>xx</td><td id=a>xxx</td></tr></table>"),
         "27,3 30x20", "cells keep a pixel of padding and two between them");
    same(box("<table cellpadding=5 cellspacing=0><tr><td>xx</td><td id=a>xxx</td></tr></table>"),
         "35,5 30x20", "cellpadding and cellspacing");
    same(box("<table border=3><tr><td>xx</td><td id=a>xxx</td></tr></table>"),
         "33,7 30x20", "a border attribute gives every cell one");
    same(box("<table border=3 cellpadding=0><tr><td><table cellspacing=0><tr><td id=a>x</td></tr></table></td></tr></table>"),
         "7,7 10x20", "but not those of a table inside");
    same(box("<table border=0><tr><td>xx</td><td id=a>xxx</td></tr></table>"),
         "27,3 30x20", "border=0");
    same(box("<table cellspacing=0 cellpadding=0><tr><td id=a>x</td><td>x</td></tr><tr><td>xxxxxx</td><td>x</td></tr></table>"),
         "0,0 60x20", "the widest cell makes the column");
    same(box("<table cellspacing=0 cellpadding=10><tr><td id=a style=\"width: 100px\">x</td><td>x</td></tr></table>"),
         "10,10 100x20", "a cell's width is without its padding");
    same(box("<table cellspacing=0 cellpadding=0><tr><td id=a style=\"width: 100px\">x</td><td>x</td></tr><tr><td style=\"wi"
             "dth: 150px\">x</td><td>x</td></tr></table>"),
         "0,0 150x20", "the widest of the widths asked for");
    same(box("<table cellspacing=0 cellpadding=0 width=300><tr><td>x</td><td id=a width=\"75%\">x</td></tr></table>"),
         "75,0 225x20", "a width in percent");
    same(box("<table cellspacing=0 cellpadding=0><tr><td style=\"height: 70px\">x</td><td id=a>x</td></tr></table>"),
         "10,0 10x70", "a cell's height");
    same(box("<table cellspacing=0 cellpadding=0><tr style=\"height: 70px\"><td id=a>x</td></tr><tr><td>x</td></tr></table>"),
         "0,0 10x70", "a row's height");
    same(box("<table cellpadding=0><tr><td>xx</td><td>xxx</td></tr><tr><td id=a colspan=2>x</td></tr></table>"),
         "2,24 52x20", "a cell over two columns");
    same(box("<table cellspacing=0 cellpadding=0><tr><td id=a>xx</td><td>xx</td></tr><tr><td colspan=2>xxxxxxxxxxxx</td></tr"
             "></table>"),
         "0,0 60x20", "a long one shares out what it needs");
    same(box("<table cellpadding=0><tr><td id=a rowspan=2>xx</td><td>xxx</td></tr><tr><td>x</td></tr></table>"),
         "2,2 20x42", "a cell over two rows");
    same(box("<table cellspacing=0 cellpadding=0><tr><td rowspan=2 style=\"height: 100px\">xx</td><td>x</td></tr><tr><td id="
             "a>x</td></tr></table>"),
         "20,50 10x50", "a high one shares out what it needs");
    same(box("<table cellspacing=0 cellpadding=0 style=\"table-layout: fixed; width: 300px\"><tr><td>xxxxxxxxxxxxxxxxxxxx</t"
             "d><td id=a>x</td><td style=\"width: 50px\">x</td></tr></table>"),
         "125,0 125x40", "columns of a fixed table");
    same(box("<table cellspacing=0 cellpadding=0 style=\"table-layout: fixed; width: 300px\"><tr><td style=\"width: 100px\">"
             "x</td><td>x</td></tr><tr><td>x</td><td id=a style=\"width: 20px\">x</td></tr></table>"),
         "100,20 200x20", "its first row decides");
    same(box("<table id=a cellspacing=0 cellpadding=0 style=\"width: 200px; margin: 10px; border: 5px solid\"><tr><td>x</td>"
             "</tr></table>"),
         "15,5 200x20", "margins and borders don't make a table narrower");
    same(box("<table cellspacing=0 cellpadding=0 width=\"100%\"><tr><td>x</td><td id=a>x</td></tr></table>"),
         "200,0 200x20", "one as wide as the card");
    same(box("<table align=left style=\"border-collapse: collapse\"><tr><td style=\"border: 2px solid\">xx</td><td style=\"b"
             "order: 2px solid\">xxx</td></tr></table><div id=a style=\"overflow: hidden\">x</div>"),
         "60,0 340x20", "lines shared by the cells");
    same(box("<table cellspacing=0 cellpadding=0><caption>x</caption><tr><td id=a>xxx</td></tr></table>"),
         "0,20 30x20", "a caption is above the cells");
    same(box("<table cellspacing=0 cellpadding=0 style=\"margin: 8px; border: 2px solid\"><caption>xx xxxxxxxx</caption><tr>"
             "<td id=a>x</td></tr></table>"),
         "10,42 76x20", "its longest word fits");
    same(box("<table cellspacing=0 cellpadding=0 style=\"caption-side: bottom; border: 3px solid\"><caption id=a>xx</caption"
             "><tr><td>xxx</td></tr></table>"),
         "0,26 36x20", "a caption below");
    same(box("<table cellspacing=0 cellpadding=0 style=\"caption-side: bottom; border: 3px solid\"><caption>xx</caption><tr>"
             "<td>xxx</td></tr></table><div id=a>x</div>"),
         "0,46 400x20", "what follows a caption below");
    same(box("<center><table id=a cellspacing=0 cellpadding=0><tr><td>xx</td></tr></table></center>"),
         "190,0 20x20", "a table in the middle");
    same(box("<table align=left cellspacing=0 cellpadding=0><tr><td>xxx</td></tr></table><div id=a style=\"overflow: hidden"
             "\">x</div>"),
         "30,0 370x20", "text beside a table on the left");
    same(box("<img align=left style=\"width: 60px; height: 50px\">x<br clear=all><div id=a>x</div>"),
         "0,50 400x20", "<br clear> goes below it");
    same(box("<img id=a hspace=7 vspace=5 align=left style=\"width: 60px; height: 50px\">x"),
         "7,5 60x50", "hspace and vspace");
}

// What a list item begins with
static void lists()
{
    const std::string in = "ul, ol { padding: 0; margin: 0; list-style-position: inside; } li { text-align: inherit; } i { display: inline-block; } details { margin: 0; }";
    auto at              = [&](const std::string& body, const std::string& css = "") { return box(body, "#a", in + css); };
    auto drawn           = [&](const std::string& body, const std::string& css = "") { return Card(body, css).lines(); };
    same(at("<ul><li><i id=a>x</i></ul>"), "26,0 10x20", "a bullet inside is part of the line");
    same(at("<ol start=10><li><i id=a>x</i></ol>"), "40,0 10x20", "a number too, as wide as it is");
    same(at("<ol style=\"text-align: center\"><li><i id=a>x</i></ol>"), "210,0 10x20", "and centred with the text");
    same(Card("<ol style=\"text-align: center\"><li>x</ol>", in).lines(), "1. x", "where it is drawn");
    same(at("<ul><li><p>y</p><p id=a>x</p></ul>", "p { margin: 0; }"), "0,40 400x20", "on a line of its own before a block");
    same(at("<ul><li style=\"display: block\"><i id=a>x</i></ul>"), "0,0 10x20", "only list items have one");
    same(at("<ul><li>y<p style=\"margin: 0\"><i id=a>x</i></p></ul>"), "0,20 10x20", "not the blocks in them");
    same(at("<ul style=\"list-style-type: '-- '\"><li><i id=a>x</i></ul>"), "30,0 10x20", "list-style-type: a string");
    same(at("<ul><li><i id=a>x</i></ul>", "li::marker { content: '+ '; }"), "20,0 10x20", "::marker's own words");
    same(at("<ul><li><i id=a>x</i></ul>", "li::marker { content: ''; }"), "0,0 10x20", "or none");
    same(at("<ol><li><i id=a>x</i></ol>", "li::marker { content: counter(list-item) ') '; font-size: 40px; padding: 9px; }").substr(0, 3),
         "60,", "the item's number in them, in another size");
    same(drawn("<ol start=9><li>x<li>y</ol>"), "9. |10. |x|y", "numbers beside their items");
    same(drawn("<ol><li>x<li value=5>y<li>z</ol>", "ol { list-style: lower-alpha; }"), "a. |e. |f. |x|y|z", "letters");
    same(drawn("<ul><li>x</ul>"), "(2 at 23,9)|x", "a bullet beside its item");
    same(drawn("<ul><li><b style=\"font-size: 40px; line-height: 60px\">x</b></ul>"), "(2 at 23,35)|x", "at the height of its text");
    same(at("<details open><summary><i id=a>x</i></summary>y</details>"), "21,0 10x20", "a <summary> begins with a triangle");
    same(at("<details open><summary><i id=a>x</i></summary>y</details>", "summary { list-style: none; }"), "0,0 10x20",
         "unless the card says not to");

    auto page = [&](const std::string& body) {
        Container container;
        auto doc = document::createFromString(
            card_document::build(body, ".card { font-size: 20px; line-height: 20px; }", "<html><body class=\"card\">", false), &container,
            card_document::browserCss());
        doc->render(440);
        const position p = doc->root()->select_one("#a")->get_placement();
        return std::to_string((int)(float)p.height);
    };
    same(page("<details id=a><summary>x</summary>y<p>z</p></details>"), "20", "a closed <details> shows its <summary>");
    same(page("<details id=a open><summary>x</summary>y<div>z</div></details>"), "60", "an open one all of it");
    same(box("<DETAILS id=a><summary>x</summary>y<div>z</div></details>"), "0,0 400x60",
         "all of it on a card without scripts, that couldn't open it");
}

static void floats()
{
    const std::string two = "<i class=b style=\"float: left; width: 300px\"></i><i class=b style=\"float: left; width: 200px\"></i>";
    same(box(two + "<i class=b id=a style=\"float: left; width: 50px\"></i>"), "200,20 50x20", "a float is never above the ones before it");
    same(box(two + "<i class=b id=a style=\"float: right; width: 50px\"></i>"), "350,20 50x20", "also not one on the other side");
    same(box("<div>" + two + "</div><div><i class=b id=a style=\"float: left; width: 50px\"></i></div>"), "200,20 50x20",
         "nor one in a block of its own");
    same(box("<i class=b style=\"float: left; width: 100px; height: 60px\"></i><div>x</div>"
             "<i class=b id=a style=\"float: left; width: 50px\"></i>"), "100,20 50x20", "but it does begin beside them");
}

static void grid()
{
    const std::string items = "<i class=b></i><i class=b id=a></i><i class=b id=c></i></div>";
    same(box("<div style=\"display: grid; grid-template-columns: 100px 1fr 2fr\">" + items, "#c"), "200,0 60x20", "columns");
    same(box("<div style=\"display: grid; grid-template-columns: repeat(auto-fill, minmax(150px, 1fr))\">" + items, "#c"), "0,20 60x20",
         "as many as fit");
    same(box("<div style=\"display: grid; grid-template-areas: 'c a' 'c b'; grid-template-columns: 50px 1fr; grid-auto-rows: 40px\">"
             "<p id=a style=\"grid-area: b; margin: 0\">x</p></div>"), "50,40 350x40", "areas");
    same(box("<div style=\"display: grid; height: 100px; place-items: center\"><i class=b id=a></i></div>"), "170,40 60x20", "place-items");
    same(box("<div style=\"display: grid; grid-template-columns: 1fr 1fr; grid-template-rows: 30px 50px\">"
             "<i class=b id=a style=\"grid-row: 2; grid-column: 1 / -1; justify-self: end\"></i></div>"), "340,30 60x20", "rows and spans");
}

static void positions()
{
    same(box("<div>aa<i class=b id=a style=\"position: absolute\"></i>bb</div>"), "20,0 60x20", "a positioned box stays where it was in the text");
    same(box("<div style=\"position: relative; height: 100px\"><i id=a style=\"position: absolute; inset: 10px 20px\"></i></div>"), "20,10 360x80",
         "one with all four sides is as large as they make it");
    same(box("<div id=a>aa<span style=\"line-height: 50px\">b</span></div>"), "0,0 400x50", "the tallest line height makes the line");
    same(box("<div id=a><span style=\"font-size: 10px\">b</span></div>"), "0,0 400x23", "small letters keep the block's own line height around them");
}

// The colour of #a at night, on a card with these rules
static std::string nightColor(const std::string& body, const std::string& css = "")
{
    Card card(body, css, true);
    darkenTextOnLightBackgrounds(card.doc);
    const web_color c = card.find("#a")->css().get_color();
    char text[32];
    std::snprintf(text, sizeof text, "%d,%d,%d", c.red, c.green, c.blue);
    return text;
}

static void nightText()
{
    const std::string dark = "32,32,32", white = "255,255,255", own = "body.nightMode { color: #fff; } .w { --o: 1; color: rgb(255 255 255/var(--o)); }";
    same(nightColor("<p id=a>x</p>"), "230,230,230", "night: light text");
    same(nightColor("<p id=a style=\"background: yellow\">x</p>"), dark, "night: dark text on a light background");
    same(nightColor("<p style=\"background: yellow\"><b id=a>x</b></p>", own), dark, "night: and inside it, whatever the template's night colour");
    same(nightColor("<p style=\"background: yellow\"><b id=a style=\"background: #222\">x</b></p>"), "230,230,230", "night: light again on a dark one");
    same(nightColor("<p class=w style=\"background: #22c55e\"><b id=a>x</b></p>", own), white, "night: a colour given with the background is kept");
    same(nightColor("<p style=\"background: #22c55e\"><b id=a class=w>x</b></p>", own), white, "night: and one given inside it");
    same(nightColor("<p class=w><b id=a style=\"background: yellow\">x</b></p>", own), dark, "night: one given around it isn't meant for it");
    same(nightColor("<p id=a style=\"background: yellow; color: inherit\">x</p>"), dark, "night: inherit is no colour of its own");
}

int main()
{
    lineEnds();
    longWords();
    outerMargins();
    sizes();
    flex();
    breaksInFlex();
    nesting();
    columns();
    tables();
    lists();
    floats();
    grid();
    positions();
    contents();
    selectors();
    widths();
    nightText();
    if (failures)
        std::printf("%d check(s) failed\n", failures);
    return failures ? 1 : 0;
}
