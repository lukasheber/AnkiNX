// Host test for util/downscale.hpp and util/orientation.hpp. Built with the desktop preview; run by
// app/test_scripts.sh. Exits non-zero if anything failed.
#include <cstdio>

#include "util/downscale.hpp"
#include "util/orientation.hpp"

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

int main()
{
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
