// Host test for util/downscale.hpp, util/orientation.hpp and util/png_smaller.hpp. Built with the
// desktop preview; run by app/test_scripts.sh. Exits non-zero if anything failed.
#include <cstdio>
#include <cstdlib>
#include <zlib.h>

#include "util/downscale.hpp"
#include "util/orientation.hpp"
#include "util/png_smaller.hpp"

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    failures += !ok;
}

// A JPEG's start with an EXIF orientation, in either byte order.
static std::string jpeg(int orientation, bool little)
{
    std::string tiff = little ? std::string("II*\0\x08\0\0\0\x01\0\x12\x01\x03\0\x01\0\0\0", 18)
                              : std::string("MM\0*\0\0\0\x08\0\x01\x01\x12\0\x03\0\0\0\x01", 18);
    tiff += little ? std::string { (char)orientation, 0, 0, 0 } : std::string { 0, (char)orientation, 0, 0 };
    std::string exif = std::string("Exif\0\0", 6) + tiff;
    std::string jfif = std::string("\xFF\xE0\0\x04xx", 6);
    return "\xFF\xD8" + jfif + "\xFF\xE1" + std::string { 0, (char)(exif.size() + 2) } + exif + "\xFF\xDA";
}

static void memory()
{
    const size_t total = 512u << 20;
    check(pictureLongest(4032, 3024, total) == 2048, "a photo is as sharp as the screen can show");
    check(pictureLongest(300, 200, 2u << 20) == 2048, "a small picture stays whole when memory is short");
    // Any number of photos: smaller and smaller, down to 64 pixels (16 KB).
    size_t used = 0;
    int sharp   = 0;
    for (int i = 0; i < 2000; i++)
    {
        const int longest = pictureLongest(4000, 4000, total - std::min(total, used));
        sharp += longest == 2048;
        used += (size_t)longest * longest * 4;
    }
    check(sharp >= 20, "the first photos on a card are sharp");
    check(used <= total + total / 10, "2000 photos stay near the memory set aside");
}

static void orientations()
{
    bool read = true;
    for (int i = 1; i <= 8; i++)
        read = read && jpegOrientation(jpeg(i, true)) == i && jpegOrientation(jpeg(i, false)) == i;
    check(read, "EXIF orientations are read");
    std::string whole = jpeg(6, true);
    bool safe         = jpegOrientation("") == 1 && jpegOrientation("\x89PNG") == 1 && jpegOrientation(jpeg(9, true)) == 1;
    for (size_t n = 0; n + 8 < whole.size(); n++)
        safe = safe && jpegOrientation(whole.substr(0, n)) == 1;
    check(safe, "none, wrong or cut short: as it is");

    // The picture 1 2 3 / 4 5 6, upright, saved in each of the eight ways.
    const char* saved[] = { "123456", "321654", "654321", "456123", "142536", "362514", "635241", "415263" };
    bool upright        = true;
    for (int i = 1; i <= 8; i++)
    {
        int w = i >= 5 ? 2 : 3, h = i >= 5 ? 3 : 2;
        std::vector<uint8_t> in;
        for (const char* c = saved[i - 1]; *c; c++)
            in.insert(in.end(), { (uint8_t)*c, 0, 0, 255 });
        auto out = uprightRgba(in.data(), w, h, i);
        if (i == 1)
            out = in;
        std::string got;
        for (size_t p = 0; p < out.size(); p += 4)
            got += (char)out[p];
        if (w != 3 || h != 2 || got != "123456")
            std::printf("     %d: %s\n", i, got.c_str()), upright = false;
    }
    check(upright, "and the picture is turned upright");
}

// A PNG of `pixels` (rows of w * parts * bits), each row with another filter,
// its data in chunks of `piece` bytes.
static std::string png(int w, int h, int bits, int kind, int parts, const std::vector<uint8_t>& pixels, size_t piece, const std::string& more = "")
{
    auto number = [](uint32_t n) { return std::string { (char)(n >> 24), (char)(n >> 16), (char)(n >> 8), (char)n }; };
    auto chunk  = [&](const std::string& name, const std::string& body) { return number(body.size()) + name + body + "crc!"; };
    const int size = (w * parts * bits + 7) / 8, step = std::max(1, parts * bits / 8);
    std::vector<uint8_t> rows;
    for (int y = 0; y < h; y++)
    {
        rows.push_back(y % 5);
        for (int i = 0; i < size; i++)
        {
            auto at = [&](int x, int row) { return x < 0 || row < 0 ? 0 : (int)pixels[(size_t)row * size + x]; };
            const int a = at(i - step, y), b = at(i, y - 1), c = i < step ? 0 : at(i - step, y - 1), p = a + b - c;
            const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
            const int guess[] = { 0, a, b, (a + b) / 2, pa <= pb && pa <= pc ? a : pb <= pc ? b : c };
            rows.push_back((uint8_t)(at(i, y) - guess[y % 5]));
        }
    }
    uLongf length = compressBound(rows.size());
    std::string packed(length, 0);
    compress((Bytef*)packed.data(), &length, rows.data(), rows.size());
    packed.resize(length);
    std::string ret = "\x89PNG\r\n\x1a\n" + chunk("IHDR", number(w) + number(h) + std::string { (char)bits, (char)kind, 0, 0, 0 }) + more;
    for (size_t i = 0; i < packed.size(); i += piece)
        ret += chunk("IDAT", packed.substr(i, piece));
    return ret + chunk("IEND", "");
}

static void smallerPngs()
{
    const int w = 150, h = 91;
    auto chunk = [](const char* name, const std::string& body) { return std::string { 0, 0, (char)(body.size() >> 8), (char)body.size() } + name + body + "crc!"; };
    // the bytes of each kind, and the same picture as RGBA
    auto matches = [&](int bits, int kind, int parts, const std::string& more, auto&& rgba, int longest) {
        const int size = (w * parts * bits + 7) / 8;
        std::vector<uint8_t> bytes((size_t)size * h), whole((size_t)w * h * 4);
        std::srand(7);
        for (int i = 0; i < size * h; i++)
            bytes[i] = (uint8_t)(i % size * 2 + std::rand() % 90);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                const uint8_t* row = &bytes[(size_t)y * size];
                rgba(bits == 8 ? row + x * parts : row, x, &whole[((size_t)y * w + x) * 4]);
            }
        int toW = w, toH = h, gotW = 0, gotH = 0;
        auto expected = downscaleRgba(whole.data(), toW, toH, longest);
        auto got      = readPngSmaller(png(w, h, bits, kind, parts, bytes, 97, more), longest, gotW, gotH);
        return gotW == toW && gotH == toH && got == (expected.empty() ? whole : expected);
    };
    auto put = [](uint8_t* to, int r, int g, int b, int a) { to[0] = r, to[1] = g, to[2] = b, to[3] = a; };
    std::string colors, clear;
    for (int i = 0; i < 256; i++)
        colors += { (char)i, (char)(255 - i), (char)(i * 3) }, clear += (char)(i < 100 ? i : 255);
    check(matches(8, 6, 4, "", [&](const uint8_t* p, int, uint8_t* to) { put(to, p[0], p[1], p[2], p[3]); }, 40), "a PNG with transparency, smaller");
    check(matches(8, 2, 3, "", [&](const uint8_t* p, int, uint8_t* to) { put(to, p[0], p[1], p[2], 255); }, 31), "one without");
    check(matches(8, 4, 2, "", [&](const uint8_t* p, int, uint8_t* to) { put(to, p[0], p[0], p[0], p[1]); }, 40), "grey and transparency");
    check(matches(8, 0, 1, "", [&](const uint8_t* p, int, uint8_t* to) { put(to, p[0], p[0], p[0], 255); }, 149), "grey");
    check(matches(8, 3, 1, chunk("PLTE", colors) + chunk("tRNS", clear),
                  [&](const uint8_t* p, int, uint8_t* to) { put(to, p[0], 255 - p[0], (uint8_t)(p[0] * 3), p[0] < 100 ? p[0] : 255); }, 40),
          "a palette with clear colours");
    for (int bits : { 1, 2, 4 })
        check(matches(bits, 0, 1, "",
                      [&](const uint8_t* row, int x, uint8_t* to) {
                          const int most = (1 << bits) - 1, level = (row[x * bits / 8] >> (8 - bits - x * bits % 8) & most) * 255 / most;
                          put(to, level, level, level, 255);
                      },
                      40),
              "few levels of grey");

    // (of a box of many pixels some are left out, so an even one tells)
    std::vector<uint8_t> even((size_t)3000 * 40 * 4);
    for (size_t i = 0; i < even.size(); i++)
        even[i] = (uint8_t)(i % 4 * 50 + 40);
    const std::string wide = png(3000, 40, 8, 6, 4, even, 1000);
    int gotW = 0, gotH = 0;
    auto got = readPngSmaller(wide, 30, gotW, gotH);
    bool same = gotW == 30 && gotH == 1 && got.size() == 120;
    for (size_t i = 0; same && i < got.size(); i++)
        same = got[i] == i % 4 * 50 + 40;
    check(same, "a very wide one");
    got = readPngSmaller(wide.substr(0, wide.size() / 2), 300, gotW, gotH);
    check(gotW == 300 && gotH == 4 && !got.empty() && got[3] == 190 && got.back() == 0, "one cut short: what there is of it");

    check(readPngSmaller(wide.substr(0, 60), 30, gotW, gotH).empty(), "nothing of one cut before its picture");
    std::string interlaced = wide, deep = wide;
    interlaced[28] = 1, deep[24] = 16;
    check(readPngSmaller(interlaced, 30, gotW, gotH).empty() && readPngSmaller(deep, 30, gotW, gotH).empty(), "other kinds are left to the usual reader");
    check(!pngSize("\xFF\xD8 a photo, not a PNG, and long enough", gotW, gotH) && pngSize(wide, gotW, gotH) && gotW == 3000 && gotH == 40, "the size of a PNG");
}

int main()
{
    smallerPngs();
    orientations();
    memory();
    {
        std::vector<uint8_t> small(8 * 4 * 4, 7);
        int w = 8, h = 4;
        check(downscaleRgba(small.data(), w, h, 8).empty() && w == 8 && h == 4, "a picture that fits is left alone");
        check(downscaleRgba(nullptr, w, h, 2).empty(), "no picture, nothing to do");
    }
    {
        // Left half red, right half blue.
        int w = 400, h = 300;
        std::vector<uint8_t> photo;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                for (int v : { x < 200 ? 255 : 0, 0, x < 200 ? 0 : 255, 255 })
                    photo.push_back((uint8_t)v);
        auto out     = downscaleRgba(photo.data(), w, h, 100);
        auto at      = [&](int x, int y, int c) { return out[((size_t)y * w + x) * 4 + c]; };
        check(w == 100 && h == 75 && out.size() == 100u * 75 * 4, "its shape is kept");
        check(at(49, 74, 0) == 255 && at(49, 74, 2) == 0 && at(50, 0, 0) == 0 && at(50, 0, 2) == 255, "and what is where");
    }
    {
        // A clear pixel's hidden colour doesn't show at the edges.
        int w                      = 2, h = 2;
        std::vector<uint8_t> edges = { 200, 100, 50, 255, 0, 255, 0, 0, 200, 100, 50, 255, 0, 255, 0, 0 };
        auto out                   = downscaleRgba(edges.data(), w, h, 1);
        check(out == std::vector<uint8_t>({ 200, 100, 50, 128 }), "opacity is averaged, colours by it");
    }
    {
        // Far wider than tall: at least one pixel high.
        int w = 5000, h = 2;
        std::vector<uint8_t> strip((size_t)w * h * 4, 255);
        auto out = downscaleRgba(strip.data(), w, h, 2048);
        check(w == 2048 && h == 1 && out.size() == 2048u * 4 && out.front() == 255 && out.back() == 255, "a strip keeps a row");
    }
    std::puts(failures ? "IMAGE TESTS FAILED" : "All image tests passed.");
    return failures != 0;
}
