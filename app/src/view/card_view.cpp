#include "view/card_view.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <fstream>
#include <iterator>
#include <litehtml/css_parser.h>
#include <litehtml/render_item.h>
#include <lunasvg.h>
#include <map>
#include <set>
#include <strings.h>
#include <sys/stat.h>
#include <webp/decode.h>

#include <borealis/extern/nanovg/stb_image.h> // compiled into NanoVG (nanovg.c)
#include <hb.h>

#ifdef __SWITCH__
#include <switch.h>
#endif
#include "util/card_document.hpp"
#include "util/controls.hpp"
#include "util/downscale.hpp"
#include "util/inline_svg.hpp"
#include "util/line_break.hpp"
#include "util/night_text.hpp"
#include "util/orientation.hpp"
#include "util/picture_filter.hpp"
#include "util/png_smaller.hpp"
#include "util/sync_flow.hpp"
#include "util/text_case.hpp"
#include "util/tiles.hpp"
#include "view/rtl_text.hpp"
#include "view/shaping.hpp"

using namespace litehtml;

namespace
{

NVGcolor toNvg(const web_color& c)
{
    return nvgRGBA(c.red, c.green, c.blue, c.alpha);
}

bool fileExists(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

std::string urlDecode(const std::string& in)
{
    std::string out;
    for (size_t i = 0; i < in.size(); i++)
    {
        if (in[i] == '%' && i + 2 < in.size() && std::isxdigit((unsigned char)in[i + 1]) &&
            std::isxdigit((unsigned char)in[i + 2]))
        {
            out += (char)std::stoi(in.substr(i + 1, 2), nullptr, 16);
            i += 2;
        }
        else
        {
            out += in[i];
        }
    }
    return out;
}

// The whole file in one read: through a stream iterator it was many small
// reads, each costly on the console's SD card and romfs (a 340 KB font took
// 800 ms).
std::string readFile(const std::string& path)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f)
        return {};
    std::string data;
    if (std::fseek(f, 0, SEEK_END) == 0)
    {
        long size = std::ftell(f);
        if (size > 0 && std::fseek(f, 0, SEEK_SET) == 0)
        {
            data.resize((size_t)size);
            data.resize(std::fread(data.data(), 1, data.size(), f));
        }
    }
    std::fclose(f);
    return data;
}

// How a picture is to look, at the end of the name it is loaded by
// (NvgContainer::image_source): its currentColor, and what filters make of it.
constexpr const char* LOOK = "#ankinx-look:";

size_t lookAt(const std::string& src)
{
    size_t at = src.rfind(LOOK);
    return at == std::string::npos ? src.size() : at;
}

// The pixels of the screen a picture is to fill (0: not known).
struct Fit
{
    float width  = 0;
    float height = 0;
    float shown  = 0; // its longer side in CSS pixels, where that is known
    // The box it is drawn in, in CSS pixels (a drawing that says no size of its
    // own is as large as that).
    float boxWidth = 0, boxHeight = 0;
};

// Whether an SVG says how large it is, by its sides or by a viewBox; if not and
// the box it is for is known, it is given that size.
bool svgHasSize(std::string& svg, const Fit& fit)
{
    size_t start = svg.find("<svg");
    size_t end   = start == std::string::npos ? start : svg.find('>', start);
    if (end == std::string::npos)
        return true;
    std::string tag = svg.substr(start, end - start);
    auto has        = [&](const char* name) {
        for (size_t at = tag.find(name); at != std::string::npos; at = tag.find(name, at + 1))
            if (std::isspace((unsigned char)tag[at - 1]))
                return true;
        return false;
    };
    bool width = has("width="), height = has("height=");
    if (has("viewBox=") || (width && height))
        return true;
    if (fit.boxWidth > 0 && fit.boxHeight > 0)
    {
        char size[48];
        if (!height)
        {
            std::snprintf(size, sizeof size, " height=\"%.6g\"", fit.boxHeight);
            svg.insert(start + 4, size);
        }
        if (!width)
        {
            std::snprintf(size, sizeof size, " width=\"%.6g\"", fit.boxWidth);
            svg.insert(start + 4, size);
        }
    }
    return false;
}

struct Look
{
    bool ink = false;
    web_color color;
    picture_filter::Filter filter;

    std::string text() const
    {
        if (!ink && !filter.any())
            return {};
        std::string out = LOOK;
        char hex[16];
        std::snprintf(hex, sizeof hex, "%02x%02x%02x%02x", color.red, color.green, color.blue, color.alpha);
        out += ink ? hex : "-";
        return filter.any() ? out + ":" + filter.text() : out;
    }
    static Look of(const std::string& src)
    {
        Look look;
        size_t at = lookAt(src);
        if (at == src.size())
            return look;
        at += std::strlen(LOOK);
        unsigned r = 0, g = 0, b = 0, a = 255;
        if (std::sscanf(src.c_str() + at, "%2x%2x%2x%2x", &r, &g, &b, &a) == 4)
            look.ink = true, look.color = web_color(r, g, b, a);
        if (size_t colon = src.find(':', at); colon != std::string::npos)
            look.filter = picture_filter::Filter::fromText(src.substr(colon + 1));
        return look;
    }
};

// Payload of a "data:[<type>][;base64],<data>" URI; empty if malformed.
std::string decodeDataUri(const std::string& uri)
{
    size_t comma = uri.find(',');
    if (uri.rfind("data:", 0) != 0 || comma == std::string::npos)
        return {};
    std::string meta    = uri.substr(5, comma - 5);
    std::string payload = uri.substr(comma + 1);
    std::transform(meta.begin(), meta.end(), meta.begin(), ::tolower);
    if (meta.size() < 7 || meta.compare(meta.size() - 7, 7, ";base64") != 0)
        return urlDecode(payload);

    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    std::string out;
    uint32_t bits = 0;
    int count     = 0;
    for (char c : urlDecode(payload))
    {
        int v = value(c);
        if (v < 0)
            continue; // padding, whitespace
        bits = (bits << 6) | (uint32_t)v;
        count += 6;
        if (count >= 8)
        {
            count -= 8;
            out += (char)((bits >> count) & 0xff);
        }
    }
    return out;
}

std::string lowerAscii(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

std::string trimQuotes(std::string s)
{
    auto space = [](char c) { return std::isspace((unsigned char)c); };
    while (!s.empty() && space(s.front()))
        s.erase(0, 1);
    while (!s.empty() && space(s.back()))
        s.pop_back();
    if (s.size() >= 2 && (s.front() == '"' || s.front() == '\'') && s.back() == s.front())
        s = s.substr(1, s.size() - 2);
    return s;
}

// A length token in a box-shadow or transform value (a bare 0 counts).
bool isCssLength(const css_token& t)
{
    return t.type == DIMENSION || t.type == PERCENTAGE || (t.type == NUMBER && t.n.number == 0);
}

// The length in CSS pixels: em by the element's font size, rem by the root
// default (16px), a percentage of `percentOf`.
float cssLength(const css_token& t, float fontSize, float percentOf = 0)
{
    if (t.type == PERCENTAGE)
        return t.n.number * percentOf / 100;
    if (t.type != DIMENSION)
        return t.type == NUMBER ? t.n.number : 0;
    std::string unit = lowerAscii(t.unit());
    if (unit == "em")
        return t.n.number * fontSize;
    if (unit == "rem")
        return t.n.number * 16;
    if (unit == "pt")
        return t.n.number * 4 / 3;
    return t.n.number;
}

// An angle token in radians (deg, rad, turn, grad; a bare number is radians).
float cssAngle(const css_token& t)
{
    std::string unit = t.type == DIMENSION ? lowerAscii(t.unit()) : "";
    if (unit == "deg")
        return t.n.number * (float)M_PI / 180;
    if (unit == "turn")
        return t.n.number * 2 * (float)M_PI;
    if (unit == "grad")
        return t.n.number * (float)M_PI / 200;
    return t.n.number;
}

// A card font from an @font-face rule (litehtml ignores those rules).
struct FontFace
{
    std::string family; // lower case, unquoted
    int weight  = 400;
    bool italic = false;
    std::vector<std::string> srcs; // url(...)s in order of preference
    int id = -2;                    // NanoVG font; -1 failed, -2 not loaded yet
};

// The values of property `name` in a declaration block, in order (quotes and
// url(...) may contain ';'). A property can be given more than once: the last
// one a browser understands is the one it uses.
std::vector<std::string> declarations(const std::string& block, const std::string& name)
{
    std::vector<std::string> out;
    std::string lower = lowerAscii(block);
    for (size_t at = lower.find(name); at != std::string::npos; at = lower.find(name, at + 1))
    {
        size_t before = at;
        while (before > 0 && std::isspace((unsigned char)block[before - 1]))
            before--;
        if (before > 0 && block[before - 1] != ';')
            continue;
        size_t colon = at + name.size();
        while (colon < block.size() && std::isspace((unsigned char)block[colon]))
            colon++;
        if (colon >= block.size() || block[colon] != ':')
            continue;
        size_t i   = colon + 1;
        int parens = 0;
        char quote = 0;
        for (; i < block.size(); i++)
        {
            char c = block[i];
            if (quote)
                quote = c == quote ? 0 : quote;
            else if (c == '"' || c == '\'')
                quote = c;
            else if (c == '(')
                parens++;
            else if (c == ')')
                parens--;
            else if (c == ';' && parens <= 0)
                break;
        }
        out.push_back(trimQuotes(block.substr(colon + 1, i - colon - 1)));
        at = i;
    }
    return out;
}

std::string declaration(const std::string& block, const std::string& name)
{
    std::vector<std::string> all = declarations(block, name);
    return all.empty() ? std::string() : all.back();
}

// The url(...)s of a src descriptor; WOFF/WOFF2 dropped (NanoVG reads
// TrueType/OpenType only).
std::vector<std::string> fontUrls(const std::string& src)
{
    std::vector<std::string> out;
    std::string lower = lowerAscii(src);
    for (size_t at = lower.find("url("); at != std::string::npos; at = lower.find("url(", at + 4))
    {
        size_t i = at + 4;
        while (i < src.size() && std::isspace((unsigned char)src[i]))
            i++;
        size_t end;
        std::string url;
        if (i < src.size() && (src[i] == '"' || src[i] == '\''))
        {
            end = src.find(src[i], i + 1);
            if (end == std::string::npos)
                break;
            url = src.substr(i + 1, end - i - 1);
        }
        else
        {
            end = src.find(')', i);
            if (end == std::string::npos)
                break;
            url = trimQuotes(src.substr(i, end - i));
        }
        std::string path = lowerAscii(url.substr(0, url.find_first_of("?#")));
        bool woff = path.rfind("data:", 0) == 0 ? path.find("woff") != std::string::npos
                                                 : (path.size() > 5 && path.compare(path.size() - 5, 5, ".woff") == 0) ||
                                                       (path.size() > 6 && path.compare(path.size() - 6, 6, ".woff2") == 0);
        if (!url.empty() && !woff)
            out.push_back(url);
        at = end;
    }
    return out;
}

std::vector<FontFace> parseFontFaces(const std::string& html)
{
    std::vector<FontFace> out;
    std::string lower = lowerAscii(html);
    for (size_t at = lower.find("@font-face"); at != std::string::npos; at = lower.find("@font-face", at + 1))
    {
        size_t open  = html.find('{', at);
        size_t close = open == std::string::npos ? open : html.find('}', open);
        if (close == std::string::npos)
            break;
        std::string block = html.substr(open + 1, close - open - 1);
        FontFace face;
        face.family        = lowerAscii(trimQuotes(declaration(block, "font-family")));
        std::string weight = lowerAscii(declaration(block, "font-weight"));
        face.weight        = weight == "bold" || weight == "bolder" ? 700 : std::max(0, std::atoi(weight.c_str()));
        if (face.weight == 0)
            face.weight = 400;
        std::string style = lowerAscii(declaration(block, "font-style"));
        face.italic       = style.find("italic") != std::string::npos || style.find("oblique") != std::string::npos;
        // Icon fonts give src twice, an old browser's .eot first and then the
        // list with the .ttf: the later one counts, the earlier is a last try.
        std::vector<std::string> srcs = declarations(block, "src");
        for (auto src = srcs.rbegin(); src != srcs.rend(); ++src)
            for (std::string& url : fontUrls(*src))
                face.srcs.push_back(std::move(url));
        if (!face.family.empty() && !face.srcs.empty())
            out.push_back(std::move(face));
    }
    return out;
}

bool isFontFile(const std::string& data)
{
    return data.size() > 12 && (data.compare(0, 4, std::string("\0\1\0\0", 4)) == 0 || data.compare(0, 4, "OTTO") == 0 ||
                                data.compare(0, 4, "true") == 0 || data.compare(0, 4, "ttcf") == 0);
}

bool isGif(const std::string& data) { return data.size() > 6 && data.compare(0, 4, "GIF8") == 0; }

bool isWebp(const std::string& data)
{
    return data.size() > 12 && data.compare(0, 4, "RIFF") == 0 && data.compare(8, 4, "WEBP") == 0;
}

bool isSvg(const std::string& path, const std::string& data)
{
    std::string ext = path.substr(path.find_last_of('.') + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    return ext == "svg" || data.find("<svg") != std::string::npos;
}

// lunasvg draws SVG text (canvas text among it) with the fonts registered
// with it, and finds none on the console: the bundled DejaVu faces, under the
// generic family names, the names lunasvg maps them to on each platform, and
// their own. Once, before the first SVG.
void registerSvgFonts()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    static const struct
    {
        const char* file;
        const char* names[3];
    } FACES[] = {
        { "DejaVuSans.ttf", { "sans-serif", "Arial", "DejaVu Sans" } },
        { "DejaVuSerif.ttf", { "serif", "Times New Roman", "DejaVu Serif" } },
        { "DejaVuSansMono.ttf", { "monospace", "Courier New", "DejaVu Sans Mono" } },
    };
    static std::vector<std::string> fonts; // lunasvg reads them in place, for the app's lifetime
    fonts.reserve(std::size(FACES));
    for (const auto& face : FACES)
    {
        fonts.push_back(readFile(std::string(BRLS_ASSET("card_fonts/")) + face.file));
        const std::string& data = fonts.back();
        if (data.empty())
            continue;
        for (const char* name : face.names)
            for (int style = 0; style < 4; style++)
                lunasvg_add_font_face_from_data(name, style & 1, style & 2, data.data(), data.size(), nullptr, nullptr);
    }
}

// Upload tightly packed RGBA pixels, repacking rows if `stride` has padding.
int uploadRgba(NVGcontext* vg, const uint8_t* pixels, int width, int height, int stride)
{
    if (stride == width * 4)
        return nvgCreateImageRGBA(vg, width, height, 0, pixels);
    std::vector<uint8_t> packed((size_t)width * height * 4);
    for (int y = 0; y < height; y++)
        std::copy_n(pixels + (size_t)y * stride, width * 4, packed.data() + (size_t)y * width * 4);
    return nvgCreateImageRGBA(vg, width, height, 0, packed.data());
}

// Image Occlusion: the backend marks the occluded image's src with this.
const char* OCCLUDED_IMAGE = "#ankinx-io";

bool isOccludedImage(const std::string& src)
{
    size_t n = std::strlen(OCCLUDED_IMAGE);
    return src.size() > n && src.compare(src.size() - n, n, OCCLUDED_IMAGE) == 0;
}

// "#rgb", "#rrggbb" or "#rrggbbaa"; anything else gives `fallback`.
NVGcolor parseColor(const std::string& text, NVGcolor fallback)
{
    if (text.size() < 4 || text[0] != '#' ||
        !std::all_of(text.begin() + 1, text.end(), [](char c) { return std::isxdigit((unsigned char)c); }))
        return fallback;
    auto hex = [&](size_t at, size_t len) { return (unsigned char)std::stoi(text.substr(at, len), nullptr, 16); };
    switch (text.size())
    {
        case 4: return nvgRGB(hex(1, 1) * 17, hex(2, 1) * 17, hex(3, 1) * 17);
        case 7: return nvgRGB(hex(1, 2), hex(3, 2), hex(5, 2));
        case 9: return nvgRGBA(hex(1, 2), hex(3, 2), hex(5, 2), hex(7, 2));
        default: return fallback;
    }
}

void roundedRect(NVGcontext* vg, const position& p, const border_radiuses& r)
{
    if (r.top_left_x.value() > 0 || r.top_right_x.value() > 0 || r.bottom_right_x.value() > 0 ||
        r.bottom_left_x.value() > 0)
        nvgRoundedRectVarying(vg, p.x, p.y, p.width, p.height, r.top_left_x, r.top_right_x,
                              r.bottom_right_x, r.bottom_left_x);
    else
        nvgRect(vg, p.x, p.y, p.width, p.height);
}

} // namespace

// litehtml callbacks implemented with NanoVG. Coordinates are document pixels;
// CardView sets up the translation/zoom transform before drawing.
class NvgContainer : public document_container
{
  public:
    explicit NvgContainer(CardView* view)
        : view(view)
    {
    }

    ~NvgContainer() override { clearImages(); }

    NVGcontext* vg = nullptr;
    std::string mediaDir;
    std::vector<FontFace> fontFaces; // the current document's @font-face rules
    position visible;                // the part of the document on screen
    int transforms = 0;              // the transforms being drawn in
    std::vector<float> fades; // the opacity of what is being drawn, one per element around it

    void clearImages()
    {
        NVGcontext* ctx = brls::Application::getNVGContext();
        for (auto& [_, img] : images)
            if (ctx)
            {
                if (img.id > 0)
                    nvgDeleteImage(ctx, img.id);
                for (int frame : img.frames)
                    nvgDeleteImage(ctx, frame);
            }
        images.clear();
    }

  private:
    struct Font
    {
        int face;
        float size;
        int weight;
        bool italic;
        int decoration;
        font_metrics metrics;
        // CSS pixels after each letter, and added to each space.
        float letterSpacing = 0;
        float wordSpacing   = 0;
        // Whether the face is really bold or italic, and the characters it has
        // (null: not known, the system font): those need nothing synthetic.
        bool realBold          = false;
        bool realItalic        = false;
        const hb_set_t* covers = nullptr;
        // Bold text the face lacks characters for: BIZ UDPGothic Bold where it
        // has them, before the face's (regular) fallbacks made bold.
        int boldFace               = -1;
        const hb_set_t* boldCovers = nullptr;
        // How the lines of `decoration` look; a width of 0 is the font's own.
        web_color lineColor             = web_color::current_color;
        text_decoration_style lineStyle = text_decoration_style_solid;
        float lineWidth                 = 0;
        // text-shadow, the first on top.
        struct Shadow
        {
            float x, y, blur;
            web_color color;
        };
        std::vector<Shadow> shadows;
    };

    struct Image
    {
        int id = 0;
        // Layout size (CSS pixels); SVG textures are rasterised larger.
        int width  = 0;
        int height = 0;
        // Animated GIF: one texture per frame after the first (id), and when
        // each frame ends, in ms from the start of the loop.
        std::vector<int> frames;
        std::vector<int> frameEnds;
        Look look;
        // A picture shown much smaller than it is has a texture for that size.
        bool fitted = false;
        // A blurred one: how long it is on the card, in CSS pixels, for that blur.
        float blurredFor = 0;
        // SVG: the document, rasterised again at the size it is drawn
        // (texWidth x texHeight pixels now; also a picture's, made smaller).
        std::shared_ptr<lunasvg::Document> svg;
        bool stretch  = false; // (an SVG that fills any box, whatever its shape)
        bool open     = false; // (an SVG without a size: as large as its box)
        float boxWidth = 0, boxHeight = 0; // (that box, once it was drawn)
        int texWidth  = 0;
        int texHeight = 0;
        // How long it took to read, in ms, and the last layout that had it.
        int cost      = 0;
        long lastUsed = 0;

        // What its textures take.
        size_t bytes() const { return (size_t)texWidth * texHeight * 4 * (1 + frames.size()); }

        // The texture to draw now.
        int current() const
        {
            if (frames.empty() || frameEnds.back() <= 0)
                return id;
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count() %
                      frameEnds.back();
            for (size_t i = 0; i < frameEnds.size(); i++)
                if (ms < frameEnds[i])
                    return i == 0 ? id : frames[i - 1];
            return id;
        }
    };

    // An animated GIF: every frame and its delay (stb_image). False for a
    // single frame, or frames too large to keep (the first is used then).
    bool decodeGif(const std::string& data, Image& img)
    {
        int* delays = nullptr;
        int w = 0, h = 0, count = 0, comp = 0;
        stbi_uc* pixels = stbi_load_gif_from_memory((const stbi_uc*)data.data(), (int)data.size(), &delays, &w, &h,
                                                    &count, &comp, 4);
        bool animated = pixels && count > 1 &&
                        (size_t)w * h * 4 * count <= std::min<size_t>(64u << 20, pictureMemoryLeft() / 2);
        if (animated)
        {
            const size_t frameSize = (size_t)w * h * 4;
            int end                = 0;
            for (int i = 0; i < count; i++)
            {
                img.look.filter.recolor(pixels + frameSize * i, w, h, w * 4);
                int id = nvgCreateImageRGBA(vg, w, h, 0, pixels + frameSize * i);
                if (i == 0)
                    img.id = id;
                else
                    img.frames.push_back(id);
                // Browsers show frames of 0 or 10 ms for 100 ms.
                end += delays && delays[i] > 10 ? delays[i] : 100;
                img.frameEnds.push_back(end);
            }
            img.width    = w;
            img.height   = h;
            img.texWidth = w, img.texHeight = h;
        }
        stbi_image_free(pixels);
        free(delays);
        return animated;
    }

    // The memory set aside for pictures: half a gigabyte, or a sixth of what
    // the console gave the app when that is less (opened from the album).
    static size_t pictureMemory()
    {
        static const size_t total = [] {
            size_t most = 512u << 20;
#ifdef __SWITCH__
            u64 memory = 0;
            if (R_SUCCEEDED(svcGetInfo(&memory, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)))
                most = std::min<size_t>(most, memory / 6);
#endif
            return most;
        }();
        return total;
    }

    // What the card's pictures may still take of it.
    size_t pictureMemoryLeft() const
    {
        size_t used = 0;
        for (const auto& [src, img] : images)
            if (usedImages.count(src)) // (the last card's go when the layout ends)
                used += img.bytes();
        return pictureMemory() - std::min(pictureMemory(), used);
    }

    // How many pixels long the texture of a picture of w x h is to be. Photos
    // have many times the screen's pixels, and a few of them filled the
    // console's graphics memory.
    int pixelsFor(Image& img, int w, int h, int orientation, Fit fit) const
    {
        img.width   = orientation >= 5 ? h : w;
        img.height  = orientation >= 5 ? w : h;
        int longest = pictureLongest(w, h, pictureMemoryLeft());
        // Twice as many pixels as it is shown with, or all of them if that
        // isn't many more: a texture drawn far smaller than it is looks jagged.
        float share = std::max(fit.width / img.width, fit.height / img.height);
        if (share > 0 && share < 1 / 3.0f)
        {
            longest    = std::min(longest, std::max(8, (int)std::ceil(std::max(w, h) * share * 2)));
            img.fitted = true;
        }
        return longest;
    }

    // A decoded picture (null: it wasn't one) as a texture, laid out at its own
    // size.
    void uploadPicture(Image& img, uint8_t* pixels, int w, int h, int orientation, Fit fit)
    {
        if (!pixels)
            return;
        const int longest = pixelsFor(img, w, h, orientation, fit);
        // (how large a blurred one is on the card is only known once it is drawn)
        img.blurredFor = fit.shown > 0 ? fit.shown : std::min(800, std::max(w, h));
        auto smaller   = img.look.filter.blur > 0 ? img.look.filter.blurred(pixels, w, h, img.blurredFor)
                                                  : downscaleRgba(pixels, w, h, longest);
        if (!smaller.empty())
            pixels = smaller.data();
        img.look.filter.recolor(pixels, w, h, w * 4);
        auto upright = uprightRgba(pixels, w, h, orientation);
        img.id       = nvgCreateImageRGBA(vg, w, h, 0, upright.empty() ? pixels : upright.data());
        img.texWidth = w, img.texHeight = h;
    }

    // A PNG with far more pixels than its texture is to have, read straight
    // into that (whole, a shared deck's logo took 160 MB and seconds). False
    // when it is to be read as any other picture.
    bool smallPng(Image& img, const std::string& data, Fit fit)
    {
        int w = 0, h = 0;
        if (img.look.filter.blur > 0 || !pngSize(data, w, h) || (float)w * h < 1e6f)
            return false;
        Image sized       = img;
        const int longest = pixelsFor(sized, w, h, 1, fit);
        if (longest >= std::max(w, h))
            return false;
        auto pixels = readPngSmaller(data, longest, w, h);
        if (pixels.empty())
            return false;
        img = sized;
        img.look.filter.recolor(pixels.data(), w, h, w * 4);
        img.id       = nvgCreateImageRGBA(vg, w, h, 0, pixels.data());
        img.texWidth = w, img.texHeight = h;
        return true;
    }

    // PNG, JPEG, GIF (animated too), BMP via NanoVG's stb_image; WebP via
    // libwebp; SVG (including Anki's LaTeX SVGs) via lunasvg.
    // `path` is only used to recognise SVG by extension.
    Image decodeImage(const std::string& path, const std::string& data, const Look& look = {}, Fit fit = {})
    {
        Image img;
        img.look   = look;
        if (data.empty())
            return img;
        if (isWebp(data))
        {
            int w = 0, h = 0;
            uint8_t* pixels = WebPDecodeRGBA((const uint8_t*)data.data(), data.size(), &w, &h);
            uploadPicture(img, pixels, w, h, 1, fit);
            WebPFree(pixels);
        }
        else if (isSvg(path, data))
        {
            registerSvgFonts();
            img.stretch = data.find("preserveAspectRatio=\"none\"") != std::string::npos;
            std::string drawing = data;
            img.open            = !svgHasSize(drawing, fit);
            if (look.ink)
            {
                const web_color& c = look.color;
                char color[48];
                std::snprintf(color, sizeof color, "rgba(%u,%u,%u,%.3f)", c.red, c.green, c.blue, c.alpha / 255.0);
                img.svg = lunasvg::Document::loadFromData(svgInColor(drawing, color));
            }
            else
                img.svg = lunasvg::Document::loadFromData(drawing);
            if (!img.svg)
                return img;
            float w    = img.svg->width() > 0 ? img.svg->width() : 300.0f;
            float h    = img.svg->height() > 0 ? img.svg->height() : 150.0f;
            img.width  = (int)std::ceil(w);
            img.height = (int)std::ceil(h);
            // A first texture at most 512 pixels across; drawing renders it
            // again at the size on screen.
            float scale = std::min(1.0f, 512.0f / std::max(w, h));
            rasteriseSvg(img, (int)std::ceil(w * scale), (int)std::ceil(h * scale));
        }
        else if (isGif(data) && look.filter.blur <= 0 && decodeGif(data, img))
        {
        }
        else if (!smallPng(img, data, fit))
        {
            int w = 0, h = 0, comp = 0;
            stbi_uc* pixels = stbi_load_from_memory((const stbi_uc*)data.data(), (int)data.size(), &w, &h, &comp, 4);
            uploadPicture(img, pixels, w, h, jpegOrientation(data), fit);
            stbi_image_free(pixels);
        }
        if (img.id <= 0)
            img = Image();
        return img;
    }

    // Render `img.svg` into a w x h texture, replacing the one it had. Large
    // SVGs (shared decks ship 1420-unit icons) shown small would otherwise
    // take tens of MB of GPU memory each, more than the console's renderer
    // handles.
    void rasteriseSvg(Image& img, int w, int h)
    {
        if (int longest = std::max(w, h); longest > 2048)
        {
            w = w * 2048 / longest;
            h = h * 2048 / longest;
        }
        w           = std::max(w, 1);
        h           = std::max(h, 1);
        auto bitmap = img.svg->renderToBitmap(w, h);
        if (bitmap.isNull())
        {
            brls::Logger::warning("card image: SVG could not be rendered at {}x{}", w, h);
            return;
        }
        bitmap.convertToRGBA();
        img.look.filter.recolor(bitmap.data(), bitmap.width(), bitmap.height(), bitmap.stride());
        int id = uploadRgba(vg, bitmap.data(), bitmap.width(), bitmap.height(), bitmap.stride());
        if (id <= 0)
        {
            brls::Logger::warning("card image: no texture for an SVG at {}x{}", w, h);
            return;
        }
        if (img.id > 0)
            brls::Logger::info("card image: SVG rendered again at {}x{} (id {})", w, h, id);
        if (img.id > 0)
            nvgDeleteImage(vg, img.id);
        img.id        = id;
        img.texWidth  = bitmap.width();
        img.texHeight = bitmap.height();
    }

    // Draw an SVG sharp at `box` (document pixels): render it again when the
    // texture is clearly too small or wastefully large for the screen size.
    void fitSvg(Image& img, const position& box)
    {
        float xf[6];
        nvgCurrentTransform(vg, xf);
        float scale = std::sqrt(xf[0] * xf[0] + xf[1] * xf[1]);
        int w       = (int)std::ceil(box.width.value() * scale);
        int h       = (int)std::ceil(box.height.value() * scale);
        if (w <= 0 || h <= 0)
            return;
        bool tooSmall = img.texWidth < w * 0.9f || img.texHeight < h * 0.9f;
        bool tooLarge = img.texWidth > w * 2 && img.texHeight > h * 2;
        if ((tooSmall && img.texWidth < 2048 && img.texHeight < 2048) || tooLarge)
            rasteriseSvg(img, w, h);
    }

    CardView* view;
    std::map<std::string, Image> images;
    std::set<std::string> usedImages; // what the current layout asked for
    std::map<std::string, Fit> wanted; // the sizes its styles give them
    long layouts = 0;                  // how many there were
    static constexpr int SLOW_PICTURE = 15; // (ms)

  public:
    // Images stay loaded from one layout of a card to the next (scripts,
    // hints and the answer side lay it out again), instead of reading them all
    // from the SD card again. Those the new page no longer uses go, except the
    // last few that took long to read: a template's logo is back on the next
    // answer.
    void beginLayout()
    {
        usedImages.clear();
        wanted.clear();
        layouts++;
    }
    void endLayout()
    {
        std::vector<std::pair<long, std::string>> slow;
        for (auto& [src, img] : images)
            if (usedImages.count(src))
                img.lastUsed = layouts;
            else if (img.id > 0 && img.cost >= SLOW_PICTURE && img.frames.empty() && !img.svg)
                slow.emplace_back(-img.lastUsed, src);
        std::sort(slow.begin(), slow.end());
        std::set<std::string> kept;
        size_t bytes = 0;
        for (const auto& [_, src] : slow)
            if ((bytes += images[src].bytes()) <= pictureMemory() / 16)
                kept.insert(src);
        NVGcontext* ctx = brls::Application::getNVGContext();
        for (auto it = images.begin(); it != images.end();)
        {
            if (usedImages.count(it->first) || kept.count(it->first))
            {
                ++it;
                continue;
            }
            if (ctx)
            {
                if (it->second.id > 0)
                    nvgDeleteImage(ctx, it->second.id);
                for (int frame : it->second.frames)
                    nvgDeleteImage(ctx, frame);
            }
            it = images.erase(it);
        }
    }

    // Letters advance by whole pixels of the screen: a layout measured at
    // another size than it is drawn at has uneven spaces between its words.
    // (nvgRestore ends it)
    void measureAsDrawn(float scale)
    {
        nvgSave(vg);
        nvgResetTransform(vg);
        nvgScale(vg, scale, scale);
    }

  private:

    void applyFont(const Font* f)
    {
        nvgFontFaceId(vg, f->face);
        nvgFontSize(vg, f->size);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
        nvgTextLetterSpacing(vg, f->letterSpacing);
    }

    std::string resolve(std::string src) const
    {
        if (isOccludedImage(src))
            src.resize(src.size() - std::strlen(OCCLUDED_IMAGE));
        // (as scripts see it: img.src is the whole address)
        if (constexpr const char* page = "http://127.0.0.1/"; src.rfind(page, 0) == 0)
            src.erase(0, std::strlen(page));
        if (src.empty() || src.find("://") != std::string::npos || src.rfind("data:", 0) == 0)
            return {};
        // A query or fragment is not part of the file name ("font.eot?#iefix",
        // "font.svg#Name"), as when Anki serves media over HTTP. Looking such
        // a name up anyway costs a scan of the whole media folder on the SD
        // card's filesystem.
        if (size_t cut = src.find_first_of("?#"); cut != std::string::npos)
            src.resize(cut);
        if (src.empty())
            return {};
        // Absolute: files the backend made, such as rendered maths (Anki media
        // file names never contain '/').
        if (src[0] == '/' && fileExists(src))
            return src;
        // "/a.png" and "./a.png": the media folder is the root of the card's page
        while (src[0] == '/' || src.rfind("./", 0) == 0)
            src.erase(0, src[0] == '/' ? 1 : 2);
        if (src.empty())
            return {};
        std::string path = mediaDir + "/" + src;
        if (mediaFileExists(path))
            return path;
        std::string decoded = mediaDir + "/" + urlDecode(src);
        if (decoded != path && mediaFileExists(decoded))
            return decoded;
        return {};
    }

    // Whether a media file exists, asked of the SD card once per study
    // session (this view's lifetime). Its filesystem has no index: each look
    // through a folder of thousands of files takes 0.1 to 0.4 s on the
    // console, a missing file the longest, and cards ask for the same files
    // (fonts, images) on every layout.
    bool mediaFileExists(const std::string& path) const
    {
        auto it = mediaFiles.find(path);
        if (it != mediaFiles.end())
            return it->second;
        bool exists = fileExists(path);
        // (while media is downloading, a file missing now may come later)
        if (exists || !sync_flow::mediaSyncing())
            mediaFiles.emplace(path, exists);
        return exists;
    }
    mutable std::map<std::string, bool> mediaFiles;

    // Load an @font-face font (once per app run: NanoVG keeps fonts by name).
    // Glyphs it lacks come from the system fonts.
    int loadFace(FontFace& face)
    {
        if (face.id != -2)
            return face.id;
        auto start = std::chrono::steady_clock::now();
        faceReadMs = 0;
        int id     = loadFaceFiles(face);
        auto ms    = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        brls::Logger::info("card font {}: {} in {} ms (reading {} ms)", face.family, id >= 0 ? "loaded" : "not loaded", ms,
                           faceReadMs);
        return id;
    }

    // NanoVG's name for a card font. It keeps 63 characters of a name, fewer
    // than a media path has: a longer name is never found again, and the font
    // would be read and added once more each time a card is laid out.
    static std::string fontKey(const std::string& source)
    {
        char key[40];
        std::snprintf(key, sizeof key, "card-font:%016zx", std::hash<std::string> {}(source));
        return key;
    }

    long long faceReadMs = 0; // (for the log)

    int loadFaceFiles(FontFace& face)
    {
        face.id = -1;
        constexpr long MAX_FONT_BYTES = 24 * 1024 * 1024;
        for (const std::string& src : face.srcs)
        {
            std::string data, name;
            if (src.rfind("data:", 0) == 0)
            {
                name = fontKey(src);
                if (int known = nvgFindFont(vg, name.c_str()); known >= 0)
                    return face.id = known;
                data = decodeDataUri(src);
            }
            else
            {
                std::string path = resolve(src);
                if (path.empty())
                    continue;
                name = fontKey(path);
                if (int known = nvgFindFont(vg, name.c_str()); known >= 0)
                    return face.id = known;
                struct stat st;
                if (stat(path.c_str(), &st) != 0 || st.st_size > MAX_FONT_BYTES)
                    continue;
                auto read = std::chrono::steady_clock::now();
                data      = readFile(path);
                faceReadMs += std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - read).count();
            }
            if (int known = nvgFindFont(vg, name.c_str()); known >= 0)
                return face.id = known;
            if (!isFontFile(data))
                continue;
            auto* copy = (unsigned char*)std::malloc(data.size());
            if (!copy)
                continue;
            std::memcpy(copy, data.data(), data.size());
            int id = nvgCreateFontMem(vg, name.c_str(), copy, (int)data.size(), 1); // NanoVG frees `copy`
            if (id < 0)
                continue;
            addFallbacks(id);
            coverage(id, data);
            return face.id = id;
        }
        return -1;
    }

    // Glyphs a card font lacks come from the system fonts, then the bundled ones.
    void addFallbacks(int id)
    {
        for (const std::string& fallback :
             { brls::FONT_REGULAR, std::string("default"), brls::FONT_CHINESE_SIMPLIFIED,
               brls::FONT_CHINESE_SIMPLIFIED_EXT, brls::FONT_CHINESE_TRADITIONAL, brls::FONT_KOREAN_REGULAR,
               brls::FONT_EMOJI, brls::FONT_SWITCH_ICONS, brls::FONT_MATERIAL_ICONS })
            if (int f = brls::Application::getFont(fallback); f >= 0)
                nvgAddFallbackFontId(vg, id, f);
        for (int f : bundledFallbacks())
            nvgAddFallbackFontId(vg, id, f);
    }

    enum class Generic
    {
        Sans,
        Serif,
        Mono
    };

    // A font-family list's first generic family, or a common font name
    // standing for one; sans-serif (the system font) when none is named.
    static Generic genericFamily(const std::string& families)
    {
        static const std::set<std::string> MONO = { "monospace", "courier", "courier new", "consolas", "menlo",
                                                    "monaco", "lucida console", "dejavu sans mono", "source code pro" };
        static const std::set<std::string> SERIF = { "serif", "times", "times new roman", "georgia", "garamond",
                                                     "cambria", "palatino", "book antiqua", "dejavu serif" };
        static const std::set<std::string> SANS = { "sans-serif", "system-ui", "arial", "helvetica", "verdana",
                                                    "tahoma", "segoe ui", "roboto", "dejavu sans" };
        size_t start = 0;
        while (start <= families.size())
        {
            size_t comma     = families.find(',', start);
            std::string name = lowerAscii(trimQuotes(families.substr(start, comma - start)));
            start            = comma == std::string::npos ? families.size() + 1 : comma + 1;
            if (MONO.count(name))
                return Generic::Mono;
            if (SERIF.count(name))
                return Generic::Serif;
            if (SANS.count(name))
                return Generic::Sans;
        }
        return Generic::Sans;
    }

    // The bundled face for a generic family, weight and style (resources/card_fonts):
    // DejaVu Serif and Sans Mono in their four faces; for sans-serif, the system
    // font, or BIZ UDPGothic Bold, Morisawa's open release of the console font's
    // design (UD Shin Go), for bold. It has no italic, nor has the console font:
    // italic sans stays slanted. Sets the font's face and what it has for real;
    // the system font is left as it is.
    void genericFont(const std::string& families, Font* f)
    {
        bool bold      = f->weight >= 600;
        Generic family = genericFamily(families);
        std::string file;
        if (family == Generic::Mono)
            file = std::string("DejaVuSansMono") + (bold && f->italic ? "-BoldOblique" : bold ? "-Bold" : f->italic ? "-Oblique" : "");
        else if (family == Generic::Serif)
            file = std::string("DejaVuSerif") + (bold && f->italic ? "-BoldItalic" : bold ? "-Bold" : f->italic ? "-Italic" : "");
        else if (bold)
            file = "BIZUDPGothic-Bold";
        if (file.empty())
            return;
        if (const Variant* v = variantFont(file + ".ttf"))
        {
            f->face       = v->id;
            f->covers     = v->covers;
            f->realBold   = bold;
            f->realItalic = f->italic && family != Generic::Sans;
            return;
        }
        // (a face missing: the regular one, made bold or slanted)
        if (family != Generic::Sans)
            if (const Variant* v = variantFont(family == Generic::Mono ? "DejaVuSansMono.ttf" : "DejaVuSerif.ttf"))
                f->face = v->id;
    }

    // A bundled font and the characters it has, loaded once.
    struct Variant
    {
        int id                 = -1;
        const hb_set_t* covers = nullptr;
    };

    const Variant* variantFont(const std::string& file)
    {
        static std::map<std::string, Variant> loaded;
        if (auto it = loaded.find(file); it != loaded.end())
            return it->second.id >= 0 ? &it->second : nullptr;
        auto start = std::chrono::steady_clock::now();
        Variant& v = loaded[file];
        std::string data;
        v.id = bundledFont(file.c_str(), &data);
        if (v.id < 0)
            return nullptr;
        v.covers = coverage(v.id, data);
        if (!v.covers) // (loaded before, not here)
            v.covers = coverage(v.id, readFile(std::string(BRLS_ASSET("card_fonts/")) + file));
        auto ms  = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        brls::Logger::info("card fonts: {} loaded in {} ms", file, ms);
        return &v;
    }

    // The characters of a loaded font (by NanoVG id), worked out from its file
    // the first time; null if not known. Kept for the app's life, as NanoVG
    // keeps its fonts.
    static const hb_set_t* coverage(int id, const std::string& data = {})
    {
        static std::map<int, hb_set_t*> known;
        if (auto it = known.find(id); it != known.end())
            return it->second;
        if (data.empty())
            return nullptr;
        hb_blob_t* blob = hb_blob_create(data.data(), (unsigned)data.size(), HB_MEMORY_MODE_READONLY, nullptr, nullptr);
        hb_face_t* face = hb_face_create(blob, 0);
        hb_set_t* set   = hb_set_create();
        hb_face_collect_unicodes(face, set);
        hb_face_destroy(face);
        hb_blob_destroy(blob);
        return known[id] = set;
    }

    // (data: the file, when it is read here; for its coverage)
    int bundledFont(const char* file, std::string* read = nullptr)
    {
        std::string name = std::string("ankinx-") + file;
        if (int id = nvgFindFont(vg, name.c_str()); id >= 0)
            return id;
        std::string data = readFile(std::string(BRLS_ASSET("card_fonts/")) + file);
        auto* copy       = isFontFile(data) ? (unsigned char*)std::malloc(data.size()) : nullptr;
        if (!copy)
        {
            brls::Logger::error("card fonts: missing font {}", file);
            return -1;
        }
        std::memcpy(copy, data.data(), data.size());
        int id = nvgCreateFontMem(vg, name.c_str(), copy, (int)data.size(), 1); // NanoVG frees `copy`
        if (id >= 0)
            addFallbacks(id);
        if (read)
            *read = std::move(data);
        return id;
    }

    // The @font-face font for a CSS font-family list, closest in weight and
    // style; -1 if none applies.
    int cardFont(const std::string& families, int weight, bool italic, FontFace** chosen)
    {
        if (fontFaces.empty() || !vg)
            return -1;
        size_t start = 0;
        while (start <= families.size())
        {
            size_t comma     = families.find(',', start);
            std::string name = lowerAscii(trimQuotes(families.substr(start, comma - start)));
            start            = comma == std::string::npos ? families.size() + 1 : comma + 1;
            FontFace* best   = nullptr;
            int bestScore    = 0;
            for (FontFace& face : fontFaces)
            {
                if (face.family != name || face.id == -1)
                    continue;
                int score = std::abs(face.weight - weight) + (face.italic != italic ? 1000 : 0);
                if (!best || score < bestScore)
                    best = &face, bestScore = score;
            }
            if (best && loadFace(*best) >= 0)
            {
                *chosen = best;
                return best->id;
            }
        }
        return -1;
    }

    // Scripts the console's system fonts lack (resources/card_fonts), for text
    // not shaped by shaping.cpp (a card font's own text, a missing shaping
    // font): DejaVu Sans (Arabic, Hebrew), Noto Sans Thai and Devanagari.
    // Loaded once, as fallbacks of the system font and of card fonts.
    const std::vector<int>& bundledFallbacks()
    {
        static std::vector<int> ids;
        static bool loaded = false;
        if (loaded || !vg)
            return ids;
        loaded = true;
        for (const char* file : { "DejaVuSans.ttf", "NotoSansThai-Regular.ttf", "NotoSansDevanagari-Regular.ttf" })
        {
            std::string name = std::string("ankinx-") + file;
            int id           = nvgFindFont(vg, name.c_str());
            if (id < 0)
            {
                std::string data = readFile(std::string(BRLS_ASSET("card_fonts/")) + file);
                auto* copy       = isFontFile(data) ? (unsigned char*)std::malloc(data.size()) : nullptr;
                if (!copy)
                {
                    brls::Logger::error("card fonts: missing fallback font {}", file);
                    continue;
                }
                std::memcpy(copy, data.data(), data.size());
                id = nvgCreateFontMem(vg, name.c_str(), copy, (int)data.size(), 1); // NanoVG frees `copy`
                if (id >= 0)
                    nvgAddFallbackFontId(vg, brls::Application::getFont(brls::FONT_REGULAR), id);
            }
            if (id >= 0)
                ids.push_back(id);
        }
        return ids;
    }

  public:
    uint_ptr create_font(const font_description& descr, const document*, font_metrics* fm) override
    {
        bundledFallbacks(); // the system fallbacks are set up in main.cpp
        auto* f       = new Font();
        f->face       = brls::Application::getFont(brls::FONT_REGULAR);
        f->size       = std::max(1.0f, (float)descr.size);
        f->weight     = descr.weight;
        f->italic     = descr.style == font_style_italic;
        f->decoration = descr.decoration_line;
        f->lineColor  = descr.decoration_color;
        f->lineStyle  = descr.decoration_style;
        if (const css_length& width = descr.decoration_thickness; !width.is_predefined())
            f->lineWidth = width.units() == css_units_em           ? width.val() * f->size
                           : width.units() == css_units_percentage ? width.val() * f->size / 100
                                                                   : width.val();
        if (!descr.text_shadow.empty())
            f->shadows = textShadows(descr.text_shadow, f->size);
        FontFace* face = nullptr;
        bool system    = false;
        if (int id = cardFont(descr.family, descr.weight, f->italic, &face); id >= 0)
        {
            f->face       = id;
            f->realBold   = face->weight >= 600;
            f->realItalic = face->italic;
            f->covers     = coverage(id);
        }
        else
        {
            genericFont(descr.family, f);
            system = genericFamily(descr.family) == Generic::Sans;
        }
        if (f->weight >= 600)
            if (const Variant* v = variantFont("BIZUDPGothic-Bold.ttf"); v && v->id != f->face)
                f->boldFace = v->id, f->boldCovers = v->covers;

        float ascender = 0, descender = 0, lineHeight = 0, bounds[4] = {};
        applyFont(f);
        // (bold words stand on the same line as the rest)
        if (system)
            nvgFontFaceId(vg, brls::Application::getFont(brls::FONT_REGULAR));
        nvgTextMetrics(vg, &ascender, &descender, &lineHeight);
        nvgFontFaceId(vg, f->face);
        nvgTextBounds(vg, 0, 0, "x", nullptr, bounds);
        float xHeight = bounds[3] - bounds[1];
        float zeroWidth = nvgTextBounds(vg, 0, 0, "0", nullptr, nullptr);

        f->letterSpacing = descr.letter_spacing;
        f->wordSpacing   = descr.word_spacing;

        // A line as tall as a browser's: whole pixels above and below the
        // baseline, and the font's own gap shared between the two. The console's
        // font has no room of its own between lines; templates are made with
        // Arial, whose lines are 1.15 times the size.
        float gap = std::max(0.0f, lineHeight - (ascender - descender));
        float up = ascender, down = -descender;
        if (system)
        {
            up   = std::max(up, f->size * 0.905f);
            down = std::max(down, f->size * 0.212f);
            gap  = std::max(0.0f, std::max(lineHeight, f->size * 1.149f) - up - down);
        }
        up = std::round(up), down = std::round(down), gap = std::round(gap);

        f->metrics.font_size = f->size;
        f->metrics.ascent    = up + gap / 2;
        f->metrics.descent   = down + gap / 2;
        f->metrics.height    = up + down + gap;
        f->metrics.x_height  = xHeight > 0 ? xHeight : f->size * 0.5f;
        f->metrics.ch_width  = zeroWidth;
        // vertical-align: super/sub (<sup>, <sub>), as browsers place them.
        f->metrics.super_shift = f->size / 3;
        f->metrics.sub_shift   = f->size / 5;
        if (fm)
            *fm = f->metrics;
        return (uint_ptr)f;
    }

    void delete_font(uint_ptr hFont) override { delete (Font*)hFont; }

    std::vector<Font::Shadow> textShadows(const std::string& css, float fontSize)
    {
        std::vector<Font::Shadow> out;
        for (const auto& shadow : parse_comma_separated_list(normalize(css, f_componentize | f_remove_whitespace)))
        {
            float len[3]    = {};
            int count       = 0;
            web_color color = web_color::current_color;
            for (const css_token& t : shadow)
            {
                if (isCssLength(t) && count < 3)
                    len[count++] = cssLength(t, fontSize);
                else
                    parse_color(t, color, this);
            }
            if (count >= 2 && (color.alpha > 0 || color.is_current_color))
                out.push_back({ len[0], len[1], std::max(0.0f, len[2]), color });
        }
        return out;
    }

    // A word in drawing order: runs HarfBuzz shapes (Devanagari, Thai,
    // Arabic, Hebrew; shaping.cpp) and text NanoVG draws as it is.
    // Right-to-left words are cut and ordered by rtl_text.cpp.
    static std::vector<shaping::Run> wordRuns(const std::string& logical)
    {
        if (rtl::rtlWord(logical))
        {
            std::vector<shaping::Run> runs;
            for (auto& piece : rtl::pieces(logical))
                runs.push_back({ std::move(piece.text), piece.shaped });
            return runs;
        }
        if (shaping::needed(logical))
            return shaping::runs(logical);
        return { { logical, false } };
    }

    // A piece of a word drawn in one font, as it is or made bold (overstruck)
    // or italic (slanted) where that font isn't.
    struct Piece
    {
        std::string text;
        bool shaped; // (shaping.cpp, with its own fonts)
        int face;
        bool bold, italic;
    };

    // A word cut into pieces: shaped runs; the characters the font's face has
    // (its own bold and italic where it has them); bold ones it lacks, from
    // BIZ UDPGothic Bold where that has them; the rest from the face's
    // fallbacks, made bold or slanted as asked.
    std::vector<Piece> pieces(const std::string& logical, const Font* f)
    {
        bool bold = f->weight >= 600;
        std::vector<Piece> out;
        for (const auto& run : wordRuns(logical))
        {
            if (run.shaped)
            {
                out.push_back({ run.text, true, f->face, bold, f->italic });
                continue;
            }
            // Characters not known (the system font): the run as one piece.
            if (!f->covers)
            {
                out.push_back({ run.text, false, f->face, bold && !f->realBold, f->italic && !f->realItalic });
                continue;
            }
            size_t i = 0;
            while (i < run.text.size())
            {
                unsigned char c = run.text[i];
                size_t len      = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
                len             = std::min(len, run.text.size() - i);
                uint32_t cp     = len == 1 ? c : c & (0xFF >> (len + 1));
                for (size_t k = 1; k < len; k++)
                    cp = (cp << 6) | (run.text[i + k] & 0x3F);
                Piece p { "", false, f->face, bold && !f->realBold, f->italic && !f->realItalic };
                if (f->covers && !hb_set_has(f->covers, cp))
                {
                    if (bold && f->boldCovers && hb_set_has(f->boldCovers, cp))
                        p = { "", false, f->boldFace, false, f->italic };
                    else
                        p = { "", false, f->face, bold, f->italic };
                }
                if (out.empty() || out.back().shaped || out.back().face != p.face || out.back().bold != p.bold ||
                    out.back().italic != p.italic)
                    out.push_back(p);
                out.back().text.append(run.text, i, len);
                i += len;
            }
        }
        return out;
    }

    float pieceWidth(const Piece& p, const Font* f)
    {
        if (p.shaped)
            return shaping::width(p.text, f->size);
        nvgFontFaceId(vg, p.face);
        float w = nvgTextBounds(vg, 0, 0, p.text.c_str(), nullptr, nullptr);
        nvgFontFaceId(vg, f->face);
        // (NanoVG spaces letters from one to the next; CSS after the last too.)
        if (!p.text.empty())
            w += f->letterSpacing;
        if (f->wordSpacing != 0)
            for (size_t i = 0; i < p.text.size(); i++)
                if (p.text[i] == ' ' || (p.text[i] == '\xC2' && p.text[i + 1] == '\xA0'))
                    w += f->wordSpacing;
        return w;
    }

    // The font must be applied.
    float wordWidth(const std::string& logical, const Font* f)
    {
        float width = 0;
        for (const Piece& p : pieces(logical, f))
            width += pieceWidth(p, f);
        return width;
    }

    pixel_t text_width(const char* logical, uint_ptr hFont) override
    {
        auto* f = (Font*)hFont;
        applyFont(f);
        return wordWidth(logical, f);
    }

    // A word with its first letter at `x`, in the fill's colour (the font
    // applied).
    void drawWord(const std::vector<Piece>& word, const Font* f, float x, float baseline)
    {
        for (const Piece& p : word)
        {
            nvgFontFaceId(vg, p.face);
            auto once = [&](float at) {
                float y = baseline;
                if (p.italic)
                {
                    nvgSave(vg);
                    nvgTranslate(vg, at, baseline);
                    nvgSkewX(vg, -0.2f);
                    at = y = 0;
                }
                if (p.shaped)
                    shaping::draw(vg, p.text, at, y, f->size);
                else
                    nvgText(vg, at, y, p.text.c_str(), nullptr);
                if (p.italic)
                    nvgRestore(vg);
            };
            once(x);
            if (p.bold)
                once(x + std::max(0.6f, f->size / 28.0f));
            x += pieceWidth(p, f);
        }
        nvgFontFaceId(vg, f->face);
    }

    void draw_text(uint_ptr, const char* logical, uint_ptr hFont, web_color color, const position& pos) override
    {
        auto* f = (Font*)hFont;
        if (f->shadows.empty())
        {
            finishText();
            drawText(logical, f, color, pos);
            return;
        }
        // The shadows of a line's words are behind all of them: the words wait
        // for something else to be drawn.
        if (!waiting.empty() && waiting.back().font != f)
            finishText();
        applyFont(f);
        float baseline  = onRow(pos.y + pos.height - f->metrics.descent);
        const auto word = pieces(logical, f);
        nvgSave(vg);
        for (auto s = f->shadows.rbegin(); s != f->shadows.rend(); ++s)
        {
            nvgFillColor(vg, toNvg(s->color.is_current_color ? color : s->color));
            // (NanoVG's blur of n spreads as a browser's of 1.15n)
            nvgFontBlur(vg, s->blur * 0.87f);
            drawWord(word, f, pos.x + s->x, baseline + s->y);
        }
        nvgRestore(vg);
        waiting.push_back({ logical, f, color, pos });
    }

    // The words whose shadows are drawn (draw_text), before anything else is.
    struct WaitingText
    {
        std::string text;
        Font* font;
        web_color color;
        position pos;
    };
    std::vector<WaitingText> waiting;

    void finishText()
    {
        for (const WaitingText& w : waiting)
            drawText(w.text, w.font, w.color, w.pos);
        waiting.clear();
    }

    void drawText(const std::string& logical, const Font* f, web_color color, const position& pos)
    {
        applyFont(f);
        float baseline = onRow(pos.y + pos.height - f->metrics.descent);
        nvgFillColor(vg, toNvg(color));
        drawWord(pieces(logical, f), f, pos.x, baseline);
        if (f->decoration & (text_decoration_line_underline | text_decoration_line_line_through | text_decoration_line_overline))
        {
            float w = wordWidth(logical, f), width = f->lineWidth > 0 ? f->lineWidth : std::max(1.0f, f->size / 16.0f);
            NVGcolor ink = toNvg(f->lineColor.is_current_color ? color : f->lineColor);
            if (f->decoration & text_decoration_line_underline)
                decorationLine(pos.x, baseline + 1.3f + width / 2, w, width, f->lineStyle, ink);
            if (f->decoration & text_decoration_line_line_through)
                decorationLine(pos.x, baseline - f->metrics.x_height / 2, w, width, f->lineStyle, ink);
            if (f->decoration & text_decoration_line_overline)
                decorationLine(pos.x, baseline - f->metrics.ascent + width / 2, w, width, f->lineStyle, ink);
        }
    }

    // A line under, over or through a word, around height `y`. Its pattern goes
    // on from one word to the next.
    void decorationLine(float x, float y, float w, float width, text_decoration_style style, NVGcolor ink)
    {
        nvgBeginPath(vg);
        nvgFillColor(vg, ink);
        if (style == text_decoration_style_wavy)
        {
            float half = std::max(2.0f, width * 2), up = std::max(1.5f, width * 1.5f);
            y += up; // (clear of the letters)
            nvgSave(vg);
            nvgIntersectScissor(vg, x, y - up - width, w, 2 * (up + width));
            for (float at = std::floor(x / (2 * half)) * 2 * half; at < x + w; at += 2 * half)
            {
                nvgMoveTo(vg, at, y);
                nvgQuadTo(vg, at + half / 2, y - 2 * up, at + half, y);
                nvgQuadTo(vg, at + half * 1.5f, y + 2 * up, at + 2 * half, y);
            }
            nvgStrokeColor(vg, ink);
            nvgStrokeWidth(vg, width);
            nvgStroke(vg);
            nvgRestore(vg);
            return;
        }
        if (style == text_decoration_style_dotted || style == text_decoration_style_dashed)
        {
            float dash = style == text_decoration_style_dotted ? width : width * 3;
            for (float at = std::floor(x / (2 * dash)) * 2 * dash; at < x + w; at += 2 * dash)
            {
                float from = std::max(at, x), to = std::min(at + dash, x + w);
                if (to > from)
                    nvgRect(vg, from, y - width / 2, to - from, width);
            }
        }
        else
        {
            nvgRect(vg, x, y - width / 2, w, width);
            if (style == text_decoration_style_double)
                nvgRect(vg, x, y + width * 1.5f, w, width);
        }
        nvgFill(vg);
    }

    pixel_t pt_to_px(float pt) const override { return pt * 96.0f / 72.0f; }
    // Browsers' "medium": note types set their own size (Anki's are 20px), and
    // small/large and friends are relative to this, as in Anki.
    pixel_t get_default_font_size() const override { return 16; }
    const char* get_default_font_name() const override { return "sans-serif"; }

    void draw_list_marker(uint_ptr, const list_marker& marker) override
    {
        finishText();
        const position& p = marker.pos;
        nvgBeginPath(vg);
        switch (marker.marker_type)
        {
            case list_style_type_disc:
                nvgCircle(vg, p.x + p.width / 2, p.y + p.height / 2, p.width / 2);
                break;
            case list_style_type_circle:
                nvgCircle(vg, p.x + p.width / 2, p.y + p.height / 2, p.width / 2 - 0.5f);
                nvgStrokeColor(vg, toNvg(marker.color));
                nvgStrokeWidth(vg, 1);
                nvgStroke(vg);
                return;
            case list_style_type_square:
                nvgRect(vg, p.x, p.y, p.width, p.height);
                break;
            case list_style_type_disclosure_closed:
                nvgMoveTo(vg, p.x, p.y);
                nvgLineTo(vg, p.x, p.y + p.height);
                nvgLineTo(vg, p.x + p.width * 0.86f, p.y + p.height * 0.5f);
                break;
            case list_style_type_disclosure_open:
                nvgMoveTo(vg, p.x, p.y + p.height * 0.07f);
                nvgLineTo(vg, p.x + p.width * 0.5f, p.y + p.height * 0.93f);
                nvgLineTo(vg, p.x + p.width, p.y + p.height * 0.07f);
                break;
            default: // (numbers come as text)
                return;
        }
        nvgFillColor(vg, toNvg(marker.color));
        nvgFill(vg);
    }

    // Formulas and inline SVG in the colour of their text; LaTeX pictures
    // (black, see-through) inverted in night mode, as in Anki; the filters of
    // the picture's style, and of the elements around it.
    std::string image_source(const element& el, const std::string& src) override
    {
        Look look;
        if (el.get_attr("data-ankinx-ink") || src.rfind("data:image/svg+xml;ink,", 0) == 0)
            look.ink = true, look.color = el.css().get_color();
        const char* name = el.get_attr("class");
        if (name && std::strcmp(name, "latex") == 0 && card_document::nightMode())
            look.filter.add("invert(1)");
        look.filter.add(el.css().get_filter());
        for (element::ptr up = el.parent(); up; up = up->parent())
            look.filter.add(up->css().get_filter());
        std::string shown = src + look.text();
        // (the size its style gives it: what of it to keep, when it is loaded)
        const css_length &w = el.css().get_width(), &h = el.css().get_height();
        auto pixels = [](const css_length& l) { return l.is_predefined() || l.units() == css_units_percentage ? 0.0f : (float)l.val(); };
        if (float width = pixels(w), height = pixels(h); width > 0 || height > 0)
        {
            Fit& fit   = wanted[shown];
            fit.width  = std::max(fit.width, width * view->scale());
            fit.height = std::max(fit.height, height * view->scale());
        }
        return shown;
    }

    void load_image(const char* src, const char*, bool) override
    {
        usedImages.insert(src);
        if (images.count(src))
            return;
        if (!vg)
            return; // not drawn yet: loaded on the next layout
        auto fit    = wanted.find(src);
        images[src] = readImage(src, fit == wanted.end() ? Fit() : fit->second);
    }

    Image readImage(const std::string& src, Fit fit)
    {
        Look look        = Look::of(src);
        std::string name = src.substr(0, lookAt(src));
        if (name.rfind("data:", 0) == 0)
        {
            bool svg = name.rfind("data:image/svg", 0) == 0;
            return decodeImage(svg ? "inline.svg" : "inline", decodeDataUri(name), look, fit);
        }
        using steady     = std::chrono::steady_clock;
        auto ms          = [](steady::time_point a, steady::time_point b) {
            return (long)std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count();
        };
        auto start       = steady::now();
        std::string path = resolve(name);
        auto found       = steady::now();
        Image img        = path.empty() ? Image() : decodeImage(path, readFile(path), look, fit);
        auto done        = steady::now();
        img.cost         = (int)ms(start, done);
        img.lastUsed     = layouts;
        if (path.empty())
            brls::Logger::warning("card image {}: not found ({} ms looking)", name, ms(start, found));
        else
            brls::Logger::info("card image {}: found in {} ms, read and decoded in {} ms, {}x{}, texture {}x{} id {}",
                               name, ms(start, found), ms(found, done), img.width, img.height,
                               img.texWidth ? img.texWidth : img.width, img.texHeight ? img.texHeight : img.height, img.id);
        return img;
    }

    // A picture drawn at `box` (document pixels): loaded again when far fewer
    // of its pixels are enough (only seen now, for one sized by the space there
    // is), or when it had been and now more are needed.
    void fitPicture(const std::string& src, Image& img, const position& box)
    {
        if (!img.frames.empty() || img.width <= 0 || img.height <= 0)
            return;
        if (img.look.filter.blur > 0)
        {
            // Blurred for the size it was thought to have on the card: once
            // more for the one it has, so that it is as blurred as asked.
            Fit fit { 0, 0, std::max((float)box.width, (float)box.height) };
            if (std::abs(img.blurredFor - fit.shown) > fit.shown * 0.15f)
                if (Image again = readImage(src, fit); again.id > 0)
                {
                    nvgDeleteImage(vg, img.id);
                    img = again;
                }
            return;
        }
        float xf[6];
        nvgCurrentTransform(vg, xf);
        float scale = std::sqrt(xf[0] * xf[0] + xf[1] * xf[1]);
        Fit fit { (float)box.width * scale, (float)box.height * scale };
        float share = std::max(fit.width / img.width, fit.height / img.height);
        float has   = (float)std::max(img.texWidth, img.texHeight) / std::max(img.width, img.height);
        bool more   = img.fitted && has < share * 0.9f && has < 1;
        // (a huge one is not worth reading twice)
        bool less = !img.fitted && share > 0 && has > share * 3 && (float)img.width * img.height < 4e6f &&
            std::max(img.texWidth, img.texHeight) > 32;
        if (!more && !less)
            return;
        Image again = readImage(src, fit);
        if (again.id <= 0)
            return;
        again.fitted = true;
        nvgDeleteImage(vg, img.id);
        img = again;
    }

    void get_image_size(const char* src, const char*, size& sz) override
    {
        auto it = images.find(src);
        if (it == images.end() || it->second.id <= 0)
        {
            sz = size(0, 0);
            return;
        }
        sz = size(it->second.width, it->second.height);
    }

    void draw_image(uint_ptr, const background_layer& layer, const std::string& url, const std::string&) override
    {
        auto it = images.find(url);
        if (it == images.end() || it->second.id <= 0)
            return;
        finishText();
        const bool once  = layer.repeat == background_repeat_no_repeat;
        position o       = once ? onPixels(layer.origin_box) : layer.origin_box;
        const position c = once ? onPixels(layer.clip_box) : layer.clip_box;
        if (o.width.value() <= 0 || o.height.value() <= 0)
            return;
        if (Image& img = it->second; img.svg)
        {
            const float boxWidth = o.width, boxHeight = o.height;
            if (img.open && (std::abs(img.boxWidth - boxWidth) > 0.5f || std::abs(img.boxHeight - boxHeight) > 0.5f))
            {
                if (Image again = readImage(url, Fit { 0, 0, 0, boxWidth, boxHeight }); again.id > 0)
                {
                    nvgDeleteImage(vg, img.id);
                    img = again;
                }
                img.boxWidth = boxWidth, img.boxHeight = boxHeight;
            }
            // A drawing keeps its shape, in the middle of its box.
            if (!img.stretch && img.width > 0 && img.height > 0 && layer.repeat == background_repeat_no_repeat)
            {
                float fit = std::min((float)o.width / img.width, (float)o.height / img.height);
                float w = img.width * fit, h = img.height * fit;
                if (w < (float)o.width - 1 || h < (float)o.height - 1)
                    o = position(o.x + (o.width - w) / 2, o.y + (o.height - h) / 2, w, h);
            }
            fitSvg(img, o);
        }
        else
            fitPicture(url, img, o);
        nvgSave(vg);
        // litehtml clips inline images to the text line's height; a formula
        // taller than the line, or an inline SVG, must not be.
        bool cut = url.empty() || (url[0] != '/' && url.rfind("data:image/svg", 0) != 0);
        if (cut)
            nvgIntersectScissor(vg, c.x, c.y, c.width, c.height);
        if (layer.repeat == background_repeat_no_repeat)
        {
            // (object-fit: it may leave parts of its box empty, or stick out)
            position part = o;
            if (cut)
            {
                float x0 = std::max((float)o.x, (float)c.x), y0 = std::max((float)o.y, (float)c.y);
                float x1 = std::min((float)(o.x + o.width), (float)(c.x + c.width));
                float y1 = std::min((float)(o.y + o.height), (float)(c.y + c.height));
                part     = position(x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0));
            }
            nvgBeginPath(vg);
            roundedRect(vg, part, layer.border_radius);
            nvgFillPaint(vg, nvgImagePattern(vg, o.x, o.y, o.width, o.height, 0, it->second.current(), 1.0f));
            nvgFill(vg);
        }
        else
        {
            // A background picture, again and again: the copies on screen, each
            // cut at whole pixels of it, so that no line shows between two.
            float xf[6];
            nvgCurrentTransform(vg, xf);
            bool straight = xf[1] == 0 && xf[2] == 0 && xf[0] > 0 && xf[3] > 0;
            auto snapped  = [&](float at, int axis) {
                float s = xf[axis * 3], move = xf[4 + axis];
                return straight ? (std::round(at * s + move) - move) / s : at;
            };
            // (inside a transform what is on screen is not known: all of them)
            float top = c.y, bottom = c.y + c.height;
            if (transforms == 0)
                top = std::max(top, visible.y.value()), bottom = std::min(bottom, (visible.y + visible.height).value());
            bool acrossX = layer.repeat != background_repeat_repeat_y, acrossY = layer.repeat != background_repeat_repeat_x;
            for (const Tile& across : tiles(o.x, o.width, c.x, c.x + c.width, acrossX))
                for (const Tile& down : tiles(o.y, o.height, top, bottom, acrossY))
                {
                    float x0 = snapped(across.from, 0), x1 = snapped(across.to, 0);
                    float y0 = snapped(down.from, 1), y1 = snapped(down.to, 1);
                    nvgSave(vg);
                    nvgIntersectScissor(vg, x0, y0, x1 - x0, y1 - y0);
                    nvgBeginPath(vg);
                    roundedRect(vg, layer.border_box, layer.border_radius);
                    nvgFillPaint(vg, nvgImagePattern(vg, across.from, down.from, across.to - across.from, down.to - down.from, 0,
                                                     it->second.current(), 1.0f));
                    nvgFill(vg);
                    nvgRestore(vg);
                }
        }
        nvgRestore(vg);
        if (isOccludedImage(url))
            drawOcclusions(o);
    }

    // Image Occlusion masks over `image` (document pixels), following Anki's
    // drawShapes/drawShape in ts/routes/image-occlusion/review.ts. Colours and
    // borders are the defaults of its notetype CSS.
    void drawOcclusions(const position& image)
    {
        const float w = image.width, h = image.height;
        for (const Occlusion& s : view->occlusions)
        {
            if (view->masksHidden && s.kind != Occlusion::Kind::Text)
                continue;
            NVGcolor fill, stroke;
            switch (s.state)
            {
                case Occlusion::State::Active:
                    fill   = nvgRGB(0xff, 0x8e, 0x8e);
                    stroke = nvgRGB(0x21, 0x21, 0x21);
                    break;
                case Occlusion::State::Inactive:
                    if (!s.occludeInactive)
                        continue;
                    fill   = parseColor(s.fill, nvgRGB(0xff, 0xeb, 0xa2));
                    stroke = nvgRGB(0x21, 0x21, 0x21);
                    break;
                case Occlusion::State::Highlight:
                    fill   = nvgRGBA(0xff, 0x8e, 0x8e, 0);
                    stroke = nvgRGB(0xff, 0x8e, 0x8e);
                    break;
            }
            float left = image.x + s.left * w, top = image.y + s.top * h;
            nvgSave(vg);
            nvgIntersectScissor(vg, image.x, image.y, w, h);
            if (s.angle != 0 && s.kind != Occlusion::Kind::Polygon)
            {
                nvgTranslate(vg, left, top);
                nvgRotate(vg, nvgDegToRad(s.angle));
                nvgTranslate(vg, -left, -top);
            }
            nvgBeginPath(vg);
            switch (s.kind)
            {
                case Occlusion::Kind::Rect:
                    nvgRect(vg, left, top, s.width * w, s.height * h);
                    break;
                case Occlusion::Kind::Ellipse:
                    nvgEllipse(vg, left + s.rx * w, top + s.ry * h, s.rx * w, s.ry * h);
                    break;
                case Occlusion::Kind::Polygon:
                {
                    if (s.points.empty())
                        break;
                    // Points are placed so their top-left corner is at (left, top).
                    float minX = s.points[0].first, minY = s.points[0].second;
                    for (const auto& [x, y] : s.points)
                        minX = std::min(minX, x), minY = std::min(minY, y);
                    float dx = left - (image.x + minX * w), dy = top - (image.y + minY * h);
                    for (size_t i = 0; i < s.points.size(); i++)
                    {
                        float x = image.x + s.points[i].first * w + dx;
                        float y = image.y + s.points[i].second * h + dy;
                        i == 0 ? nvgMoveTo(vg, x, y) : nvgLineTo(vg, x, y);
                    }
                    nvgClosePath(vg);
                    break;
                }
                case Occlusion::Kind::Text:
                    drawOcclusionText(s, left, top, h);
                    nvgRestore(vg);
                    continue;
            }
            nvgFillColor(vg, fill);
            nvgFill(vg);
            nvgStrokeColor(vg, stroke);
            nvgStrokeWidth(vg, 1);
            nvgStroke(vg);
            nvgRestore(vg);
        }
    }

    // A text label: dark text on a white box (review.ts, Text branch).
    void drawOcclusionText(const Occlusion& s, float left, float top, float imageHeight)
    {
        int font = brls::Application::getFont(brls::FONT_REGULAR);
        if (font == brls::FONT_INVALID)
            return;
        float size = (s.fontSize > 0 ? s.fontSize * imageHeight : 40.0f) * s.scale;
        nvgFontFaceId(vg, font);
        nvgFontSize(vg, size);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        // review.ts: line height is 1.5x the height of "M".
        float bounds[4];
        nvgTextBounds(vg, 0, 0, "M", nullptr, bounds);
        float lineHeight = 1.5f * (bounds[3] - bounds[1]);
        std::vector<std::string> lines;
        size_t start = 0;
        for (size_t end; (end = s.text.find('\n', start)) != std::string::npos; start = end + 1)
            lines.push_back(s.text.substr(start, end - start));
        lines.push_back(s.text.substr(start));
        float maxWidth = 0;
        for (const auto& line : lines)
            maxWidth = std::max(maxWidth, nvgTextBounds(vg, 0, 0, line.c_str(), nullptr, nullptr));
        const float padding = 5 * s.scale;
        nvgBeginPath(vg);
        nvgRect(vg, left, top, maxWidth + padding, lineHeight * lines.size() + padding);
        nvgFillColor(vg, nvgRGB(255, 255, 255));
        nvgFill(vg);
        nvgFillColor(vg, parseColor(s.fill, nvgRGB(0, 0, 0)));
        for (size_t i = 0; i < lines.size(); i++)
            nvgText(vg, left, top + i * lineHeight, lines[i].c_str(), nullptr);
    }

    // A box on whole pixels of the screen, as browsers paint them: no blurred
    // edges, and no line between two that touch. (Not when it is turned.)
    position onPixels(const position& p) const
    {
        float xf[6];
        nvgCurrentTransform(vg, xf);
        if (xf[1] != 0 || xf[2] != 0 || xf[0] <= 0 || xf[3] <= 0)
            return p;
        auto place = [&](float from, float size, int axis) {
            float s = xf[axis * 3], move = xf[4 + axis];
            // (halves go up, also those a sum came out just below)
            float start = std::floor(from * s + move + 0.505f), end = std::floor((from + size) * s + move + 0.505f);
            if (end == start && size * s > 1 / 16.0f)
                end++;
            return std::pair<float, float>((start - move) / s, (end - start) / s);
        };
        auto [x, w] = place(p.x, p.width, 0);
        auto [y, h] = place(p.y, p.height, 1);
        return position(x, y, w, h);
    }

    // A line of text stands on a whole row of pixels as well. (A little below
    // its edge: NanoVG goes up to the next one.)
    float onRow(float y) const
    {
        float xf[6];
        nvgCurrentTransform(vg, xf);
        if (xf[1] != 0 || xf[2] != 0 || xf[3] <= 0)
            return y;
        return (std::floor(y * xf[3] + xf[5] + 0.505f) + 0.2f - xf[5]) / xf[3];
    }

    // How many pixels of the screen one of the page is.
    float pixelScale() const
    {
        float xf[6];
        nvgCurrentTransform(vg, xf);
        return std::max(0.01f, std::hypot(xf[0], xf[1]));
    }

    // How thick a border is, in whole pixels too: no less than one.
    float onPixels(float thickness) const
    {
        const float s = pixelScale();
        return thickness > 0 ? std::max(1.0f, std::floor(thickness * s + 0.01f)) / s : thickness;
    }

    void draw_solid_fill(uint_ptr, const background_layer& layer, const web_color& color) override
    {
        if (color.alpha == 0)
            return;
        finishText();
        nvgSave(vg);
        const position c = onPixels(layer.clip_box);
        nvgIntersectScissor(vg, c.x, c.y, c.width, c.height);
        nvgBeginPath(vg);
        roundedRect(vg, onPixels(layer.border_box), layer.border_radius);
        nvgFillColor(vg, toNvg(color));
        nvgFill(vg);
        nvgRestore(vg);
    }

    void draw_linear_gradient(uint_ptr, const background_layer& layer,
                              const background_layer::linear_gradient& g) override
    {
        if (g.color_points.empty())
            return;
        finishText();
        // NanoVG gradients have two stops: use the first and last.
        NVGcolor from = toNvg(g.color_points.front().color);
        NVGcolor to   = toNvg(g.color_points.back().color);
        nvgSave(vg);
        const position c = onPixels(layer.clip_box);
        nvgIntersectScissor(vg, c.x, c.y, c.width, c.height);
        nvgBeginPath(vg);
        roundedRect(vg, onPixels(layer.border_box), layer.border_radius);
        nvgFillPaint(vg, nvgLinearGradient(vg, g.start.x, g.start.y, g.end.x, g.end.y, from, to));
        nvgFill(vg);
        nvgRestore(vg);
    }

    void draw_radial_gradient(uint_ptr hdc, const background_layer& layer,
                              const background_layer::radial_gradient& g) override
    {
        if (!g.color_points.empty())
            draw_solid_fill(hdc, layer, g.color_points.front().color);
    }

    void draw_conic_gradient(uint_ptr hdc, const background_layer& layer,
                             const background_layer::conic_gradient& g) override
    {
        if (!g.color_points.empty())
            draw_solid_fill(hdc, layer, g.color_points.front().color);
    }

    // One line of dots or dashes (`dash` long, as far from one another), from
    // end to end: the spaces give or take a little so that both ends have one.
    void dashedLine(float x0, float y0, float x1, float y1, float w, bool dots)
    {
        float length = std::hypot(x1 - x0, y1 - y0), dash = dots ? w : w * (w >= 3 ? 2 : 3);
        if (length <= 0 || w <= 0)
            return;
        float dx = (x1 - x0) / length, dy = (y1 - y0) / length;
        int count  = std::max(1, (int)std::lround((length / dash + 1) / 2));
        float step = count > 1 ? (length - dash) / (count - 1) : 0;
        for (int i = 0; i < count; i++)
        {
            float from = i * step, to = std::min(length, from + dash);
            if (dots && w >= 3)
                nvgCircle(vg, x0 + dx * (from + w / 2), y0 + dy * (from + w / 2), w / 2);
            else
            {
                position p = onPixels(dy == 0 ? position(x0 + from, y0 - w / 2, to - from, w)
                                              : position(x0 - w / 2, y0 + from, w, to - from));
                nvgRect(vg, p.x, p.y, p.width, p.height);
            }
        }
    }

    // Each side's own shape: from its outer edge to its inner one, meeting its
    // neighbours halfway around the corners (a box of no size with one side
    // coloured is the usual way to draw a triangle).
    void draw_borders(uint_ptr, const borders& b, const position& box, bool) override
    {
        finishText();
        struct Side
        {
            float w;
            border_style style;
            web_color color;
        };
        auto read = [](const border& s) {
            bool none = s.style == border_style_none || s.style == border_style_hidden;
            return Side { none ? 0 : std::max(0.0f, (float)s.width), s.style, s.color };
        };
        Side sides[4] = { read(b.top), read(b.right), read(b.bottom), read(b.left) };
        // (one that is all border, a triangle, is left as it is)
        position p = box;
        if ((float)p.width - sides[1].w - sides[3].w > 0.5f && (float)p.height - sides[0].w - sides[2].w > 0.5f)
        {
            p = onPixels(p);
            for (Side& s : sides)
                s.w = onPixels(s.w);
        }
        bool any = false, sameColor = true, sameWidth = true, plain = true;
        const Side* first = nullptr;
        for (const Side& s : sides)
        {
            sameWidth = sameWidth && s.w == sides[0].w;
            if (s.w <= 0)
                continue;
            if (!first)
                first = &s;
            any       = any || s.color.alpha > 0;
            sameColor = sameColor && s.color == first->color && s.style == first->style;
            plain     = plain && s.style == border_style_solid;
        }
        if (!any)
            return;

        const float x0 = p.x, y0 = p.y, x1 = p.x + p.width, y1 = p.y + p.height;
        const border_radiuses& r = b.radius;
        bool round = r.top_left_x.value() > 0 || r.top_right_x.value() > 0 || r.bottom_right_x.value() > 0 ||
            r.bottom_left_x.value() > 0;

        if (sameWidth && sameColor && plain)
        {
            float w = sides[0].w;
            position inner(p.x + w / 2, p.y + w / 2, p.width - w, p.height - w);
            border_radiuses mid = r;
            for (pixel_t* v : { &mid.top_left_x, &mid.top_right_x, &mid.bottom_right_x, &mid.bottom_left_x })
                *v = std::max(0.0f, (float)*v - w / 2);
            nvgBeginPath(vg);
            roundedRect(vg, inner, mid);
            nvgStrokeColor(vg, toNvg(first->color));
            nvgStrokeWidth(vg, w);
            nvgStroke(vg);
            return;
        }

        // The corners, from the top left one clockwise: outer radii, where the
        // border's inside is, and the way to the middle of the box.
        struct Corner
        {
            float x, y, rx, ry, bx, by, sx, sy;
        };
        const Corner corners[4] = {
            { x0, y0, r.top_left_x, r.top_left_y, sides[3].w, sides[0].w, 1, 1 },
            { x1, y0, r.top_right_x, r.top_right_y, sides[1].w, sides[0].w, -1, 1 },
            { x1, y1, r.bottom_right_x, r.bottom_right_y, sides[1].w, sides[2].w, -1, -1 },
            { x0, y1, r.bottom_left_x, r.bottom_left_y, sides[3].w, sides[2].w, 1, -1 },
        };
        // A point of a corner's curve, `t` from its horizontal side's end (0)
        // to its vertical side's (1), `depth` of the border's thickness inside.
        auto at = [](const Corner& c, float t, float depth) {
            float bx = c.bx * depth, by = c.by * depth;
            float rx = std::max(0.0f, c.rx - bx), ry = std::max(0.0f, c.ry - by);
            float angle = t * NVG_PI / 2;
            return std::pair<float, float>(c.x + c.sx * (bx + rx * (1 - std::sin(angle))),
                                           c.y + c.sy * (by + ry * (1 - std::cos(angle))));
        };
        // The part of the border between two depths, along `count` sides from
        // side `i` on. It shares a corner with a neighbour that has a border;
        // where that has none it goes to the end of the curve, getting thinner.
        const int steps = round ? 8 : 1;
        auto shape = [&](int i, int count, float from, float to) {
            auto along = [&](float depth) {
                std::vector<std::pair<float, float>> points;
                auto arc = [&](const Corner& c, float begin, float end) {
                    for (int k = 0; k <= steps; k++)
                        points.push_back(at(c, begin + (end - begin) * k / steps, depth));
                };
                for (int n = 0; n < count; n++)
                {
                    // (a horizontal side leaves its corner at t = 0, a vertical one at t = 1)
                    int side = (i + n) % 4;
                    float t  = side % 2 == 0 ? 0 : 1;
                    if (n > 0 || count == 4 || sides[(side + 3) % 4].w <= 0)
                        arc(corners[side], 1 - t, t);
                    else
                        arc(corners[side], 0.5f, t);
                    if (n == count - 1 && count < 4)
                        arc(corners[(side + 1) % 4], t, sides[(side + 1) % 4].w > 0 ? 0.5f : 1 - t);
                }
                return points;
            };
            auto outer = along(from), inner = along(to);
            if (count < 4)
                outer.insert(outer.end(), inner.rbegin(), inner.rend());
            for (size_t k = 0; k < outer.size(); k++)
                k ? nvgLineTo(vg, outer[k].first, outer[k].second) : nvgMoveTo(vg, outer[k].first, outer[k].second);
            nvgClosePath(vg);
            if (count < 4)
                return;
            for (size_t k = 0; k < inner.size(); k++)
                k ? nvgLineTo(vg, inner[k].first, inner[k].second) : nvgMoveTo(vg, inner[k].first, inner[k].second);
            nvgClosePath(vg);
            nvgPathWinding(vg, NVG_HOLE);
        };

        if (sameColor && plain)
        {
            nvgFillColor(vg, toNvg(first->color));
            bool all = sides[0].w > 0 && sides[1].w > 0 && sides[2].w > 0 && sides[3].w > 0;
            for (int i = 0; i < 4; i++)
            {
                // (from where a border begins, to where it ends)
                if (sides[i].w <= 0 || (all ? i > 0 : sides[(i + 3) % 4].w > 0))
                    continue;
                int count = 1;
                while (count < 4 && sides[(i + count) % 4].w > 0)
                    count++;
                nvgBeginPath(vg);
                shape(i, count, 0, 1);
                nvgFill(vg);
            }
            return;
        }
        // The sides in the light and in the shadow of a border that looks carved.
        auto shaded = [](web_color c, bool light) {
            auto towards = [](web_color c, bool light) {
                float v    = std::max({ c.red, c.green, c.blue }) / 255.0f;
                float to   = light ? std::min(1.0f, v + 0.33f) : std::max(0.0f, v - 0.33f);
                auto shift = [&](litehtml::byte part) {
                    return litehtml::byte(std::min(255.0f, (v > 0 ? part / 255.0f / v * to : to) * 256));
                };
                return web_color(shift(c.red), shift(c.green), shift(c.blue), c.alpha);
            };
            auto linear = [](litehtml::byte part) { return std::pow(part / 255.0f, 2.2f); };
            float bright = 0.2126f * linear(c.red) + 0.7152f * linear(c.green) + 0.0722f * linear(c.blue);
            // (nearly black: a shadow wouldn't show)
            if (bright < 0.0115f)
            {
                c = towards(c, true);
                return light ? towards(c, true) : c;
            }
            // (nearly white: no lighter side)
            return light && bright > 0.82f ? c : towards(c, light);
        };
        for (int i = 0; i < 4; i++)
        {
            const Side& s = sides[i];
            if (s.w <= 0 || s.color.alpha == 0)
                continue;
            bool lit  = i == 1 || i == 2; // (the light comes from the top left)
            auto fill = [&](float from, float to, web_color color) {
                nvgBeginPath(vg);
                shape(i, 1, from, to);
                nvgFillColor(vg, toNvg(color));
                nvgFill(vg);
            };
            switch (s.style)
            {
                case border_style_dotted:
                case border_style_dashed:
                {
                    nvgBeginPath(vg);
                    // Between the curves; those (seldom) are left whole.
                    const Corner &c = corners[i], &d = corners[(i + 1) % 4];
                    float half = s.w / 2;
                    bool dots  = s.style == border_style_dotted;
                    if (i % 2 == 0)
                    {
                        float y = i == 0 ? y0 + half : y1 - half;
                        dashedLine(std::min(c.x + c.sx * c.rx, d.x + d.sx * d.rx), y,
                                   std::max(c.x + c.sx * c.rx, d.x + d.sx * d.rx), y, s.w, dots);
                    }
                    else
                    {
                        float x = i == 3 ? x0 + half : x1 - half;
                        dashedLine(x, std::min(c.y + c.sy * c.ry, d.y + d.sy * d.ry), x,
                                   std::max(c.y + c.sy * c.ry, d.y + d.sy * d.ry), s.w, dots);
                    }
                    nvgFillColor(vg, toNvg(s.color));
                    nvgFill(vg);
                    if (round)
                    {
                        nvgBeginPath(vg);
                        for (const Corner* corner : { &c, &d })
                        {
                            if (corner->rx <= 0 || corner->ry <= 0)
                                continue;
                            float end = i % 2 == 0 ? 0 : 1;
                            for (int k = 0; k <= 6; k++)
                            {
                                auto q = at(*corner, end + (0.5f - end) * k / 6, 0.5f);
                                k ? nvgLineTo(vg, q.first, q.second) : nvgMoveTo(vg, q.first, q.second);
                            }
                        }
                        nvgStrokeColor(vg, toNvg(s.color));
                        nvgStrokeWidth(vg, s.w);
                        nvgStroke(vg);
                    }
                    break;
                }
                case border_style_double:
                {
                    // Two lines of whole pixels, if there is a third between them.
                    float pixels = s.w * pixelScale(), line = std::max(1.0f, std::round(pixels / 3));
                    if (pixels < 2.99f)
                    {
                        fill(0, 1, s.color);
                        break;
                    }
                    fill(0, line / pixels, s.color);
                    fill(1 - line / pixels, 1, s.color);
                    break;
                }
                case border_style_inset:
                    fill(0, 1, shaded(s.color, lit));
                    break;
                case border_style_outset:
                    fill(0, 1, shaded(s.color, !lit));
                    break;
                case border_style_groove:
                case border_style_ridge:
                {
                    // (a pixel has no halves; of an odd number, the top left half has one more)
                    float pixels = s.w * pixelScale();
                    if (pixels < 1.5f)
                    {
                        fill(0, 1, s.color);
                        break;
                    }
                    float half = std::round(pixels) / 2;
                    half       = (lit ? std::floor(half) : std::ceil(half)) / std::round(pixels);
                    bool light = (s.style == border_style_ridge) != lit;
                    fill(0, half, shaded(s.color, light));
                    fill(half, 1, shaded(s.color, !light));
                    break;
                }
                default:
                    fill(0, 1, s.color);
                    break;
            }
        }
    }

    void set_caption(const char*) override { }
    void set_base_url(const char*) override { }
    void link(const std::shared_ptr<document>&, const element::ptr&) override { }

    void on_anchor_click(const char* url, const element::ptr&) override
    {
        view->linkActivated = true;
        if (view->onLink && url)
            view->onLink(url);
    }

    void on_mouse_event(const element::ptr&, mouse_event) override { }
    void set_cursor(const char*) override { }

    void transform_text(std::string& text, text_transform tt) override
    {
        if (tt == text_transform_uppercase)
            text = withCase(text, TextCase::Upper);
        else if (tt == text_transform_lowercase)
            text = withCase(text, TextCase::Lower);
        else if (tt == text_transform_capitalize)
            text = withCase(text, TextCase::Capitalize);
    }

    void split_text(const char* text, const std::function<void(const char*)>& onWord,
                    const std::function<void(const char*)>& onSpace) override
    {
        line_break::split(text, onWord, onSpace);
    }

    float pixel_size() const override
    {
        return 1 / std::max(0.1f, view->scale() * brls::Application::windowScale);
    }

    bool can_break_between(const std::string& before, const std::string& after, bool keepAll) const override
    {
        return line_break::allowed(before, after, keepAll);
    }

    void import_css(std::string&, const std::string&, std::string&) override { }

    void set_clip(const position& box, const border_radiuses& r) override
    {
        finishText();
        nvgSave(vg);
        const position pos = onPixels(box);
        nvgIntersectRoundedScissor(vg, pos.x, pos.y, pos.width, pos.height, r.top_left_x, r.top_right_x, r.bottom_right_x,
                                   r.bottom_left_x);
    }

    void del_clip() override
    {
        finishText();
        nvgRestore(vg);
    }

    // Outer box shadows (app/patches/litehtml/0003): NanoVG's feathered box
    // gradient, outside the border box only. Inset shadows are not drawn.
    void draw_box_shadow(uint_ptr, const element::ptr& el, const position& place, const border_radiuses& radius) override
    {
        finishText();
        const position box = onPixels(place);
        float fontSize = el->css().get_font_size();
        auto shadows   = parse_comma_separated_list(normalize(el->css().get_box_shadow(), f_componentize | f_remove_whitespace));
        // The first shadow is on top: draw it last.
        for (auto it = shadows.rbegin(); it != shadows.rend(); ++it)
        {
            float len[4]    = {};
            int count       = 0;
            bool inset      = false;
            web_color color = el->css().get_color(); // currentColor
            for (const css_token& t : *it)
            {
                if (t.type == IDENT && lowerAscii(t.name()) == "inset")
                    inset = true;
                else if (isCssLength(t) && count < 4)
                    len[count++] = cssLength(t, fontSize);
                else
                    parse_color(t, color, this);
            }
            if (inset || count < 2 || color.alpha == 0)
                continue;
            float blur = std::max(0.0f, len[2]), spread = len[3];
            float x = box.x + len[0] - spread, y = box.y + len[1] - spread;
            float w = box.width + 2 * spread, h = box.height + 2 * spread;
            if (w <= 0 || h <= 0)
                continue;
            float r       = radius.top_left_x.value() > 0 ? std::max(0.0f, (float)radius.top_left_x + spread) : 0;
            float feather = std::max(1.0f, blur * 1.5f);
            NVGcolor inner = toNvg(color), outer = inner;
            outer.a        = 0;
            nvgBeginPath(vg);
            nvgRect(vg, x - feather, y - feather, w + 2 * feather, h + 2 * feather);
            nvgRoundedRect(vg, box.x, box.y, box.width, box.height, (float)radius.top_left_x);
            nvgPathWinding(vg, NVG_HOLE);
            nvgFillPaint(vg, nvgBoxGradient(vg, x, y, w, h, r, feather, inner, outer));
            nvgFill(vg);
        }
    }

    // 2D transforms (app/patches/litehtml/0003) around transform-origin:
    // translate, rotate, scale, skew and matrix; 3D functions are ignored.
    void begin_transform(uint_ptr, const element::ptr& el, const position& box) override
    {
        finishText();
        nvgSave(vg);
        fades.push_back((fades.empty() ? 1.0f : fades.back()) * std::clamp(el->css().get_opacity(), 0.0f, 1.0f));
        nvgGlobalAlpha(vg, fades.back());
        if (!el->css().get_filter().empty())
        {
            // Text, that is; pictures are blurred when they are loaded.
            picture_filter::Filter filter;
            filter.add(el->css().get_filter());
            if (filter.blur > 0)
                nvgFontBlur(vg, filter.blur);
        }
        if (el->css().get_transform().empty() || el->css().get_display() == display_inline)
            return;
        transforms++;
        float fontSize = el->css().get_font_size();
        float ox = box.x + box.width / 2, oy = box.y + box.height / 2;
        int axis = 0;
        for (const css_token& t : normalize(el->css().get_transform_origin(), f_componentize))
        {
            if (t.type == WHITESPACE)
                continue;
            std::string word = t.type == IDENT ? lowerAscii(t.name()) : "";
            if (word == "left")
                ox = box.x;
            else if (word == "right")
                ox = box.x + box.width;
            else if (word == "top")
                oy = box.y;
            else if (word == "bottom")
                oy = box.y + box.height;
            else if (word.empty() && axis == 0)
                ox = box.x + cssLength(t, fontSize, box.width);
            else if (word.empty() && axis == 1)
                oy = box.y + cssLength(t, fontSize, box.height);
            axis++;
        }
        nvgTranslate(vg, ox, oy);
        for (const css_token& fn : normalize(el->css().get_transform(), f_componentize))
        {
            if (fn.type != CV_FUNCTION)
                continue;
            std::vector<css_token> args;
            for (const css_token& a : fn.value)
                if (a.type != WHITESPACE && a.type != COMMA)
                    args.push_back(a);
            if (args.empty())
                continue;
            std::string name = lowerAscii(fn.name());
            auto arg = [&](size_t i, float percentOf) {
                return i < args.size() ? cssLength(args[i], fontSize, percentOf) : 0.0f;
            };
            auto number = [&](size_t i, float fallback) {
                if (i >= args.size())
                    return fallback;
                return args[i].type == PERCENTAGE ? args[i].n.number / 100 : args[i].n.number;
            };
            if (name == "rotate" || name == "rotatez")
                nvgRotate(vg, cssAngle(args[0]));
            else if (name == "translate")
                nvgTranslate(vg, arg(0, box.width), arg(1, box.height));
            else if (name == "translatex")
                nvgTranslate(vg, arg(0, box.width), 0);
            else if (name == "translatey")
                nvgTranslate(vg, 0, arg(0, box.height));
            else if (name == "scale")
                nvgScale(vg, number(0, 1), number(1, number(0, 1)));
            else if (name == "scalex")
                nvgScale(vg, number(0, 1), 1);
            else if (name == "scaley")
                nvgScale(vg, 1, number(0, 1));
            else if (name == "skew" || name == "skewx")
            {
                nvgSkewX(vg, cssAngle(args[0]));
                if (name == "skew" && args.size() > 1)
                    nvgSkewY(vg, cssAngle(args[1]));
            }
            else if (name == "skewy")
                nvgSkewY(vg, cssAngle(args[0]));
            else if (name == "matrix" && args.size() == 6)
                nvgTransform(vg, number(0, 1), number(1, 0), number(2, 0), number(3, 1), number(4, 0), number(5, 0));
        }
        nvgTranslate(vg, -ox, -oy);
    }

    void end_transform(uint_ptr, const element::ptr& el) override
    {
        finishText();
        nvgRestore(vg);
        fades.pop_back();
        if (!el->css().get_transform().empty() && el->css().get_display() != display_inline)
            transforms--;
    }

    void get_viewport(position& viewport) const override
    {
        float w  = view->layoutWidth > 0 ? view->layoutWidth : 1280;
        viewport = position(0, 0, w, view->viewHeight / view->scale());
    }

    element::ptr create_element(const char*, const string_map&, const std::shared_ptr<document>&) override
    {
        return nullptr;
    }

    void get_media_features(media_features& media) const override
    {
        position vp;
        get_viewport(vp);
        media.type          = media_type_screen;
        media.width         = vp.width;
        media.height        = vp.height;
        media.device_width  = 1280;
        media.device_height = 720;
        media.color         = 8;
        media.monochrome    = 0;
        media.color_index   = 256;
        media.resolution    = 96;
        media.dark          = card_document::nightMode();
    }

    void get_language(std::string& language, std::string& culture) const override
    {
        language = "en";
        culture  = "";
    }
};

CardView::CardView()
    : container(std::make_unique<NvgContainer>(this))
{
    this->setFocusable(true);
    this->setHideHighlight(true);

    // Up/Down scroll, or move the highlight once there is one (past either
    // end it goes away and scrolling resumes). Left/Right move the highlight.
    // borealis sends a D-pad press as both BUTTON_<dir> and BUTTON_NAV_<dir>
    // (the stick only as NAV), so only the NAV buttons are registered.
    auto vertical = [this](int delta) {
        if (focusIndex >= 0 && moveFocus(delta))
            return true;
        clearElementFocus();
        this->scrollBy(160.0f * delta);
        return true;
    };
    // (Unless the user bound Left/Right to a reviewer action.)
    auto horizontal = [this](brls::ControllerButton button, int delta) {
        if (focusList.empty() || !controls::actionsFor(controls::activeLayout(), button).empty())
            return false;
        moveFocus(delta);
        return true;
    };
    this->registerAction("", brls::BUTTON_NAV_UP, [vertical](brls::View*) { return vertical(-1); }, true, true);
    this->registerAction("", brls::BUTTON_NAV_DOWN, [vertical](brls::View*) { return vertical(1); }, true, true);
    this->registerAction(
        "", brls::BUTTON_NAV_LEFT, [horizontal](brls::View*) { return horizontal(brls::BUTTON_LEFT, -1); }, true, true);
    this->registerAction(
        "", brls::BUTTON_NAV_RIGHT, [horizontal](brls::View*) { return horizontal(brls::BUTTON_RIGHT, 1); }, true, true);
    // With a highlight, A taps it and B removes it; otherwise both go on to
    // the reviewer (show answer / grade, back).
    this->registerAction(
        "", brls::BUTTON_A, [this](brls::View*) { return activateFocused(); }, true);
    this->registerAction(
        "", brls::BUTTON_B, [this](brls::View*) {
            if (focusIndex < 0)
                return false;
            clearElementFocus();
            return true;
        },
        true);

    // Touch: drag to scroll, tap to activate links (or flip the card).
    // Any direction: vertical movement scrolls; a long, mostly straight pan
    // is also reported as a swipe (vertical ones only on cards that don't
    // scroll, where dragging can't mean scrolling).
    this->addGestureRecognizer(new brls::PanGestureRecognizer(
        [this](brls::PanGestureStatus status, brls::Sound*) {
            if (whiteboard)
            {
                brls::Point at(status.position.x - this->getX(), status.position.y - this->getY());
                if (!strokeOpen || status.state == brls::GestureState::START)
                    strokes.push_back({ { status.startPosition.x - this->getX(),
                                          status.startPosition.y - this->getY() } });
                else if (strokes.empty()) // a new card cleared the drawing under the finger: on from here
                    strokes.push_back({ at });
                strokes.back().push_back(at);
                strokeOpen = status.state != brls::GestureState::END && status.state != brls::GestureState::FAILED &&
                             status.state != brls::GestureState::INTERRUPTED;
                return;
            }
            if (status.state == brls::GestureState::STAY || status.state == brls::GestureState::END)
                this->scrollBy(status.delta.y); // (from the finger's new place to its last: up is on down the card)
            if (status.state != brls::GestureState::END || !onSwipe)
                return;
            float dx = status.position.x - status.startPosition.x;
            float dy = status.position.y - status.startPosition.y;
            constexpr float MIN_SWIPE = 150;
            if (std::fabs(dx) >= MIN_SWIPE && std::fabs(dx) > 2 * std::fabs(dy))
                onSwipe(dx < 0 ? Swipe::Left : Swipe::Right);
            else if (std::fabs(dy) >= MIN_SWIPE && std::fabs(dy) > 2 * std::fabs(dx) && maxScroll() <= 0)
                onSwipe(dy < 0 ? Swipe::Up : Swipe::Down);
        },
        brls::PanAxis::ANY));
    this->addGestureRecognizer(new brls::TapGestureRecognizer(
        [this](brls::TapGestureStatus status, brls::Sound*) {
            if (status.state == brls::GestureState::END)
                this->handleTap(status.position);
        }));
}

CardView::~CardView() = default;

brls::View* CardView::create() { return new CardView(); }

void CardView::setHtml(const std::string& value, bool keepScroll)
{
    html        = value;
    needsLayout = true;
    if (!keepScroll)
    {
        scroll         = 0;
        scrollToAnswer = false;
        clearElementFocus();
    }
}

void CardView::scrollToAnswerAfterLayout() { scrollToAnswer = true; }

void CardView::setOcclusions(std::vector<Occlusion> shapes) { occlusions = std::move(shapes); }

void CardView::setMasksHidden(bool hidden) { masksHidden = hidden; }

void CardView::setMediaDir(const std::string& dir) { container->mediaDir = dir; }

void CardView::setOnLink(std::function<void(const std::string&)> callback) { onLink = std::move(callback); }

void CardView::setOnTap(std::function<void(float)> callback) { onTap = std::move(callback); }

void CardView::setOnElementTap(std::function<bool(int, float, float)> callback) { onElementTap = std::move(callback); }

void CardView::setZoom(float value)
{
    zoom        = std::clamp(value, 0.6f, 3.0f);
    needsLayout = true;
}

void CardView::setScreenScale(float value)
{
    if (value == screenScale)
        return;
    screenScale = value;
    needsLayout = true;
}

float CardView::maxScroll() const
{
    if (!document)
        return 0;
    float height = (float)document->height() * scale();
    // (text into the inset: enough scroll to lift it out)
    if (height > viewHeight - bottomInset)
        height += bottomInset;
    return std::max(0.0f, height - viewHeight);
}

void CardView::scrollBy(float dy) { scroll = std::clamp(scroll + dy, 0.0f, maxScroll()); }

float CardView::cssWidth()
{
    if (layoutWidth > 0)
        return layoutWidth;
    return getWidth() > 0 ? getWidth() / scale() : 960.0f;
}

float CardView::cssHeight() { return (viewHeight > 0 ? viewHeight : getHeight()) / scale(); }

void CardView::scrollToCss(float y) { scroll = std::clamp(y * scale(), 0.0f, maxScroll()); }

namespace
{

template <class Names>
std::string cssName(const Names& names, int value)
{
    return value >= 0 && value < (int)names.size() ? std::string(names[value]) : std::string();
}

std::string cssColor(const web_color& c)
{
    char text[64];
    if (c.alpha == 255)
        std::snprintf(text, sizeof text, "rgb(%d, %d, %d)", c.red, c.green, c.blue);
    else
        std::snprintf(text, sizeof text, "rgba(%d, %d, %d, %.3g)", c.red, c.green, c.blue, c.alpha / 255.0);
    return text;
}

// What an element covers on the page, in document coordinates: its border
// box, or for an inline element (a <span>, a link inside text) the union of
// its line fragments; get_placement() has no size for those.
bool renderedBox(const element::ptr& el, float& x, float& y, float& width, float& height)
{
    auto ri = el->get_render_item();
    if (!ri)
        return false;
    float left = 0, top = 0, right = 0, bottom = 0;
    bool any = false;
    ri->get_rendering_boxes([&](const position& p) {
        float w = (float)p.width, h = (float)p.height;
        if (w <= 0 && h <= 0)
            return;
        float l = (float)p.x, t = (float)p.y, r = l + w, b = t + h;
        if (!any)
            left = l, top = t, right = r, bottom = b;
        left   = std::min(left, l);
        top    = std::min(top, t);
        right  = std::max(right, r);
        bottom = std::max(bottom, b);
        any    = true;
    });
    if (any)
        x = left, y = top, width = right - left, height = bottom - top;
    return any;
}

std::string cssPixels(float value)
{
    char text[32];
    std::snprintf(text, sizeof text, "%gpx", value);
    return text;
}

} // namespace

// How far the content of a box reaches from its content box's corner, whether
// it is cut there or not (scrollWidth and scrollHeight). The margins of what is
// in the flow of a box that scrolls or cuts count too (`margins`).
void contentReach(const std::shared_ptr<render_item>& of, float x, float y, float& right, float& bottom, bool margins)
{
    for (const auto& ri : of->children())
    {
        const css_properties& css = ri->src_el()->css();
        if (ri->skip() || css.get_display() == display_none || css.get_position() == element_position_fixed)
            continue;
        const position& p = ri->pos();
        float left = x + (float)p.x, top = y + (float)p.y;
        if (p.width.value() > 0 || p.height.value() > 0)
        {
            const bool m = margins && !ri->src_el()->is_out_of_flow();
            right  = std::max(right, left + (float)(p.width + ri->padding_right() + ri->border_right() + (m ? std::max(ri->margin_right(), 0_px) : 0_px)));
            bottom = std::max(bottom, top + (float)(p.height + ri->padding_bottom() + ri->border_bottom() + (m ? std::max(ri->margin_bottom(), 0_px) : 0_px)));
        }
        ri->for_inline_boxes([&](const position& box, bool, bool) {
            right  = std::max(right, x + (float)(box.x + box.width));
            bottom = std::max(bottom, y + (float)(box.y + box.height));
            return true;
        });
        if (css.get_overflow() == overflow_visible)
            contentReach(ri, left, top, right, bottom, false);
    }
}

CardScript::Layout CardView::measure(const std::string& page, bool variables)
{
    CardScript::Layout boxes;
    auto start = std::chrono::steady_clock::now();
    if (!container->vg)
        container->vg = brls::Application::getNVGContext(); // not drawn yet
    if (!container->vg)
        return boxes;
    container->fontFaces = parseFontFaces(page);
    container->measureAsDrawn(scale());
    document::ptr doc = document::createFromString(page, container.get(), card_document::browserCss());
    if (!doc)
    {
        nvgRestore(container->vg);
        return boxes;
    }
    darkenTextOnLightBackgrounds(doc);
    doc->render(cssWidth());

    std::function<void(const element::ptr&)> visit = [&](const element::ptr& el) {
        if (const char* serial = el->get_attr("data-ankinx-node"))
        {
            CardScript::Box box;
            if (auto ri = el->get_render_item())
            {
                // get_placement() is the content box.
                position p       = el->get_placement();
                float padX       = ri->padding_left() + ri->padding_right();
                float padY       = ri->padding_top() + ri->padding_bottom();
                box.clientLeft   = ri->border_left();
                box.clientTop    = ri->border_top();
                box.x            = p.x - ri->padding_left() - ri->border_left();
                box.y            = p.y - ri->padding_top() - ri->border_top();
                box.clientWidth  = p.width + padX;
                box.clientHeight = p.height + padY;
                box.width        = box.clientWidth + ri->border_left() + ri->border_right();
                box.height       = box.clientHeight + ri->border_top() + ri->border_bottom();
                const css_properties& css = el->css();
                if (css.get_overflow() != overflow_visible || !css.get_height().is_predefined() ||
                    !css.get_max_height().is_predefined())
                {
                    float right = 0, bottom = 0;
                    contentReach(ri, 0, 0, right, bottom, css.get_overflow() != overflow_visible);
                    box.scrollWidth  = right > 0 ? right + padX : 0;
                    box.scrollHeight = bottom > 0 ? bottom + padY : 0;
                }
                // Inline elements: what their line fragments cover.
                renderedBox(el, box.x, box.y, box.width, box.height);
            }
            const css_properties& css = el->css();
            box.style = {
                { "display", cssName(style_display_strings, css.get_display()) },
                { "visibility", cssName(visibility_strings, css.get_visibility()) },
                { "position", cssName(element_position_strings, css.get_position()) },
                { "float", cssName(element_float_strings, css.get_float()) },
                { "text-align", cssName(text_align_strings, css.get_text_align()) },
                { "overflow", cssName(overflow_strings, css.get_overflow()) },
                { "font-size", cssPixels(css.get_font_size()) },
                { "color", cssColor(css.get_color()) },
                { "background-color", cssColor(css.get_bg().m_color) },
            };
            if (auto tag = variables ? std::dynamic_pointer_cast<html_tag>(el) : nullptr)
                for (auto& own : tag->custom_properties())
                    box.style.push_back(std::move(own));
            boxes[std::atoi(serial)] = std::move(box);
        }
        for (const auto& child : el->children())
            visit(child);
    };
    if (auto root = doc->root())
        visit(root);
    nvgRestore(container->vg);
    brls::Logger::debug("card measured for its scripts: {} ms",
                        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
    return boxes;
}

void CardView::layout(float width)
{
    auto start = std::chrono::steady_clock::now();
    container->beginLayout();
    container->fontFaces = parseFontFaces(html);
    layoutWidth = width / scale();
    container->measureAsDrawn(scale());
    document = document::createFromString(html, container.get(), card_document::browserCss());
    darkenTextOnLightBackgrounds(document);
    if (document)
        document->render(layoutWidth);
    nvgRestore(container->vg);
    container->endLayout();
    needsLayout = false;
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    brls::Logger::info("card layout: {} ms", ms);

    if (scrollToAnswer && document)
    {
        scrollToAnswer = false;
        if (auto root = document->root())
            if (auto hr = root->select_one("#answer"))
                scroll = std::clamp((float)hr->get_placement().y * scale() - 20.0f, 0.0f, maxScroll());
    }

    // Keep the highlight on the same element (scripts re-render the card).
    focusList = focusables();
    if (focusIndex >= 0)
    {
        int found = -1;
        for (size_t i = 0; i < focusList.size() && focusSerial; i++)
            if (const char* s = focusList[i]->get_attr("data-ankinx-node"); s && std::atoi(s) == focusSerial)
                found = (int)i;
        if (found < 0 && !focusList.empty())
            found = std::min(focusIndex, (int)focusList.size() - 1);
        focusIndex = found;
        if (found < 0)
            focusSerial = 0;
    }
}

namespace
{

// Placement in document coordinates, as plain floats.
struct Box
{
    float x, y, width, height;
};

Box placement(const element::ptr& el)
{
    Box box;
    if (renderedBox(el, box.x, box.y, box.width, box.height))
        return box;
    position p = el->get_placement();
    return { (float)p.x, (float)p.y, (float)p.width, (float)p.height };
}

bool isFocusable(const element::ptr& el)
{
    const char* tagName = el->get_tagName();
    if (!tagName || !*tagName)
        return false;
    std::string tag = tagName;
    const char* type = el->get_attr("type", "");
    bool candidate   = el->get_attr("data-ankinx-click") || el->get_attr("onclick") ||
                     (tag == "a" && el->get_attr("href")) || tag == "button" || tag == "select" ||
                     tag == "textarea" || tag == "label" || tag == "summary" ||
                     (tag == "input" && strcasecmp(type, "hidden") != 0);
    if (!candidate || el->css().get_visibility() != visibility_visible)
        return false;
    Box p = placement(el);
    return p.width > 0 && p.height > 0;
}

// Outermost focusable elements, in document order (a label, not also the
// checkbox inside it).
void collectFocusable(const element::ptr& el, std::vector<element::ptr>& out)
{
    if (isFocusable(el))
    {
        out.push_back(el);
        return;
    }
    for (const auto& child : el->children())
        collectFocusable(child, out);
}

} // namespace

std::vector<litehtml::element::ptr> CardView::focusables() const
{
    std::vector<element::ptr> out;
    if (document && document->root())
        collectFocusable(document->root(), out);
    return out;
}

bool CardView::moveFocus(int delta)
{
    if (focusList.empty())
        return false;
    int next;
    if (focusIndex < 0)
    {
        // Start at the first element on screen (or the last, going back).
        float top = scroll / scale(), bottom = (scroll + viewHeight) / scale();
        next      = delta > 0 ? 0 : (int)focusList.size() - 1;
        for (size_t i = 0; i < focusList.size(); i++)
        {
            size_t k   = delta > 0 ? i : focusList.size() - 1 - i;
            Box p = placement(focusList[k]);
            if (p.y + p.height > top && p.y < bottom)
            {
                next = (int)k;
                break;
            }
        }
    }
    else
    {
        next = focusIndex + delta;
        if (next < 0 || next >= (int)focusList.size())
            return false;
    }
    focusIndex          = next;
    const char* serial  = focusList[next]->get_attr("data-ankinx-node");
    focusSerial         = serial ? std::atoi(serial) : 0;

    // Scroll it into view, with a margin.
    Box p    = placement(focusList[next]);
    float top     = p.y * scale() - 24.0f;
    float bottom  = (p.y + p.height) * scale() + 24.0f;
    if (top < scroll || bottom - top > viewHeight)
        scroll = top;
    else if (bottom > scroll + viewHeight)
        scroll = bottom - viewHeight;
    scroll = std::clamp(scroll, 0.0f, maxScroll());
    return true;
}

void CardView::clearElementFocus()
{
    focusIndex  = -1;
    focusSerial = 0;
}

bool CardView::activateFocused()
{
    if (focusIndex < 0 || focusIndex >= (int)focusList.size())
        return false;
    Box p = placement(focusList[focusIndex]);
    tapAt(p.x + p.width / 2.0f, p.y + p.height / 2.0f);
    return true;
}

void CardView::drawFocus(NVGcontext* vg)
{
    if (focusIndex < 0 || focusIndex >= (int)focusList.size())
        return;
    Box p  = placement(focusList[focusIndex]);
    float pad   = 4.0f / scale();
    nvgBeginPath(vg);
    nvgRoundedRect(vg, p.x - pad, p.y - pad, p.width + 2 * pad, p.height + 2 * pad, 6.0f / scale());
    nvgStrokeColor(vg, nvgRGB(13, 182, 213)); // borealis' highlight colour
    nvgStrokeWidth(vg, 3.0f / scale());
    nvgStroke(vg);
}

void CardView::drawWhiteboard(NVGcontext* vg, float x, float y)
{
    if (!whiteboard || strokes.empty())
        return;
    bool dark = brls::Application::getThemeVariant() == brls::ThemeVariant::DARK;
    nvgSave(vg);
    nvgScissor(vg, x, y, this->getWidth(), this->getHeight());
    nvgStrokeColor(vg, dark ? nvgRGBA(240, 240, 240, 230) : nvgRGBA(30, 30, 30, 230));
    nvgStrokeWidth(vg, 4.0f);
    nvgLineCap(vg, NVG_ROUND);
    nvgLineJoin(vg, NVG_ROUND);
    for (const auto& stroke : strokes)
    {
        nvgBeginPath(vg);
        nvgMoveTo(vg, x + stroke[0].x, y + stroke[0].y);
        for (size_t i = 1; i < stroke.size(); i++)
            nvgLineTo(vg, x + stroke[i].x, y + stroke[i].y);
        nvgStroke(vg);
    }
    nvgRestore(vg);
}

void CardView::handleTap(brls::Point point)
{
    if (!document || whiteboard)
        return;
    // Screen point -> document coordinates.
    float x = (point.x - this->getX()) / scale(), y = (point.y - this->getY() + scroll) / scale();
    adjustTouch(x, y);
    tapAt(x, y);
}

// A finger tap that misses every tappable element but lands close to one goes
// to the nearest, as phone browsers do ("touch adjustment"): template words
// and buttons are small for a finger, and a near miss would flip the card.
void CardView::adjustTouch(float& x, float& y) const
{
    const float slop = 32.0f / scale(); // screen pixels, in document units
    float best       = slop;
    const element::ptr* nearest = nullptr;
    for (const element::ptr& el : focusList)
    {
        Box p    = placement(el);
        float dx = std::max({ p.x - x, 0.0f, x - (p.x + p.width) });
        float dy = std::max({ p.y - y, 0.0f, y - (p.y + p.height) });
        if (dx == 0 && dy == 0)
            return; // on one already
        float d = std::hypot(dx, dy);
        if (d < best)
        {
            best    = d;
            nearest = &el;
        }
    }
    if (!nearest)
        return;
    Box p = placement(*nearest);
    x     = std::clamp(x, p.x + 1, p.x + std::max(1.0f, p.width - 1));
    y     = std::clamp(y, p.y + 1, p.y + std::max(1.0f, p.height - 1));
}

void CardView::tapAt(float docX, float docY)
{
    if (!document)
        return;
    auto redraw   = [](const position&) {}; // the whole view is redrawn every frame anyway
    linkActivated = false;
    // litehtml acts on the element found by the last mouse-over; touch has no
    // hover, so move the pointer there first.
    document->on_mouse_over(docX, docY, docX, docY, redraw);
    // Card scripts first: the page runs its handlers and then the element's
    // default action (a link's included), as a browser would. The innermost
    // element with a node serial is the target.
    if (onElementTap)
        for (auto el = std::const_pointer_cast<litehtml::element>(document->get_over_element()); el; el = el->parent())
            if (const char* serial = el->get_attr("data-ankinx-node"))
            {
                if (onElementTap(std::atoi(serial), docX, docY))
                    return;
                break;
            }
    document->on_lbutton_down(docX, docY, docX, docY, redraw);
    document->on_lbutton_up(docX, docY, docX, docY, redraw); // may call on_anchor_click
    if (linkActivated)
        return;
    // Our links (replay, hints) can lose their <a> in broken card HTML, as in
    // `<div style=... {{Back}}</div>` without the tag's ">": the field's play
    // link then becomes attributes of the div, href included. Anki still plays
    // when that div is clicked (its onclick moves there too), so do the same.
    for (auto el = document->get_over_element(); el; el = el->parent())
        if (const char* href = el->get_attr("href"))
        {
            std::string url = href;
            if (url.rfind("playsound:", 0) == 0 || url.rfind("anki-hint:", 0) == 0)
            {
                if (onLink)
                    onLink(url);
                return;
            }
            break;
        }
    if (onTap)
    {
        float width = cssWidth();
        onTap(width > 0 ? std::clamp(docX / width, 0.0f, 1.0f) : 0.5f);
    }
}

void CardView::draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style, brls::FrameContext*)
{
    container->vg = vg;
    viewHeight    = height;
    if (needsLayout || std::fabs(width / scale() - layoutWidth) > 0.5f)
        layout(width);
    if (!document)
        return;
    scroll = std::clamp(scroll, 0.0f, maxScroll());

    nvgSave(vg);
    nvgScissor(vg, x, y, width, height);
    nvgTranslate(vg, x, y - scroll);
    // (from a whole pixel of the screen on, so that scrolling moves all alike)
    float xf[6];
    nvgCurrentTransform(vg, xf);
    nvgTranslate(vg, (std::round(xf[4]) - xf[4]) / xf[0], (std::round(xf[5]) - xf[5]) / xf[3]);
    nvgScale(vg, scale(), scale());
    position clip(0, scroll / scale(), width / scale(), height / scale());
    container->visible = clip;
    document->draw(0, 0, 0, &clip);
    container->finishText();
    drawFocus(vg);
    nvgRestore(vg);
    drawWhiteboard(vg, x, y);

    // Scroll indicator when the card scrolls: between the rounded corners,
    // and above what is drawn over the bottom (the Draw button).
    if (float range = maxScroll(); range > 1)
    {
        float top    = y + std::max(corner, 4.0f);
        float bottom = y + height - (bottomInset > 0 ? bottomInset : std::max(corner, 4.0f));
        float track  = bottom - top;
        float barH   = std::max(40.0f, track * height / (height + range));
        float barY   = top + (track - barH) * (scroll / range);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x + width - 6, barY, 4, barH, 2);
        nvgFillColor(vg, nvgRGBA(128, 128, 128, 160));
        nvgFill(vg);
    }
    drawCorners(vg, x, y, width, height);
}

void CardView::drawCorners(NVGcontext* vg, float x, float y, float width, float height)
{
    float r = std::min({ corner, width / 2, height / 2 });
    if (bandThickness > 0)
    {
        // The card's own shape, cut to its top: the band follows the corners.
        nvgSave(vg);
        nvgIntersectScissor(vg, x, y, width, bandThickness);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, width, height, r);
        nvgFillColor(vg, bandColor);
        nvgFill(vg);
        nvgRestore(vg);
    }
    if (r > 0)
    {
        // Each corner: the square minus the quarter circle, in the screen's
        // background. A hair of overlap hides the antialiased seam.
        const float k = 0.5523f; // circle by Bézier curves
        NVGcolor background = brls::Application::getTheme()["brls/background"];
        auto mask = [&](float cx, float cy, float sx, float sy) {
            // (cx, cy) the view's corner; (sx, sy) the directions into the view.
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - sx * 0.5f, cy - sy * 0.5f);
            nvgLineTo(vg, cx + sx * r, cy - sy * 0.5f);
            nvgLineTo(vg, cx + sx * r, cy);
            nvgBezierTo(vg, cx + sx * r * (1 - k), cy, cx, cy + sy * r * (1 - k), cx, cy + sy * r);
            nvgLineTo(vg, cx - sx * 0.5f, cy + sy * r);
            nvgClosePath(vg);
            nvgFillColor(vg, background);
            nvgFill(vg);
        };
        mask(x, y, 1, 1);
        mask(x + width, y, -1, 1);
        mask(x, y + height, 1, -1);
        mask(x + width, y + height, -1, -1);
    }
    if (outlineThickness > 0)
    {
        float t = outlineThickness;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x + t / 2, y + t / 2, width - t, height - t, std::max(0.0f, r - t / 2));
        nvgStrokeColor(vg, outlineColor);
        nvgStrokeWidth(vg, t);
        nvgStroke(vg);
    }
}
