#include "util/png_smaller.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <zlib.h>

namespace
{

uint32_t number(const uint8_t* at) { return (uint32_t)at[0] << 24 | at[1] << 16 | at[2] << 8 | at[3]; }

// The pieces of a PNG, one after the other.
struct Chunks
{
    const uint8_t *at, *end;
    const uint8_t* body = nullptr;
    size_t size         = 0;

    explicit Chunks(const std::string& data)
        : at((const uint8_t*)data.data() + 8)
        , end((const uint8_t*)data.data() + data.size())
    {
    }
    // The next one's name; null at the end. One cut short is what is there of it.
    const char* next()
    {
        if (end - at < 8)
            return nullptr;
        const char* name = (const char*)at + 4;
        body             = at + 8;
        size             = std::min<size_t>(number(at), end - body);
        at               = (size_t)(end - body) >= size + 4 ? body + size + 4 : end;
        return name;
    }
};

bool is(const char* name, const char* what) { return std::memcmp(name, what, 4) == 0; }

// The picture's compressed rows, spread over any number of chunks.
class Rows
{
  public:
    explicit Rows(const Chunks& first)
        : chunks(first)
    {
        ok = inflateInit(&stream) == Z_OK;
        stream.next_in  = const_cast<uint8_t*>(chunks.body);
        stream.avail_in = (uInt)chunks.size;
    }
    ~Rows() { inflateEnd(&stream); }

    bool read(uint8_t* to, size_t size)
    {
        stream.next_out  = to;
        stream.avail_out = (uInt)size;
        while (ok && stream.avail_out > 0)
        {
            if (stream.avail_in == 0)
            {
                const char* name = chunks.next();
                if (!name || !is(name, "IDAT"))
                    return false;
                stream.next_in  = const_cast<uint8_t*>(chunks.body);
                stream.avail_in = (uInt)chunks.size;
                continue;
            }
            const int result = inflate(&stream, Z_NO_FLUSH);
            if (result == Z_STREAM_END)
                ok = false;
            else if (result != Z_OK)
                return ok = false;
        }
        return stream.avail_out == 0;
    }

  private:
    Chunks chunks;
    z_stream stream = {};
    bool ok         = false;
};

// Takes a row's filter off: what it says of the bytes to the left and above.
bool unfilter(int filter, uint8_t* row, const uint8_t* above, size_t size, size_t step)
{
    switch (filter)
    {
        case 0:
            return true;
        case 1:
            for (size_t i = step; i < size; i++)
                row[i] += row[i - step];
            return true;
        case 2:
            for (size_t i = 0; i < size; i++)
                row[i] += above[i];
            return true;
        case 3:
            for (size_t i = 0; i < size; i++)
                row[i] += ((i < step ? 0 : row[i - step]) + above[i]) / 2;
            return true;
        case 4:
            for (size_t i = 0; i < std::min(step, size); i++)
                row[i] += above[i];
            for (size_t i = step; i < size; i++)
            {
                const int a = row[i - step], b = above[i], c = above[i - step];
                const int pa = std::abs(b - c), pb = std::abs(a - c), pc = std::abs(a + b - 2 * c);
                row[i] += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            return true;
        default:
            return false;
    }
}

} // namespace

bool pngSize(const std::string& data, int& w, int& h)
{
    if (data.size() < 33 || data.compare(0, 8, "\x89PNG\r\n\x1a\n") != 0 || data.compare(12, 4, "IHDR") != 0)
        return false;
    const uint8_t* at = (const uint8_t*)data.data() + 16;
    // (more than anything has: the sums below stay small)
    if (number(at) == 0 || number(at) > 1u << 20 || number(at + 4) == 0 || number(at + 4) > 1u << 20)
        return false;
    w = (int)number(at), h = (int)number(at + 4);
    return true;
}

std::vector<uint8_t> readPngSmaller(const std::string& data, int longest, int& w, int& h)
{
    int fromW = 0, fromH = 0;
    if (longest <= 0 || !pngSize(data, fromW, fromH))
        return {};
    const uint8_t* header = (const uint8_t*)data.data() + 24;
    const int bits = header[0], kind = header[1];
    enum { GREY = 0, RGB = 2, PALETTE = 3, GREY_ALPHA = 4, RGBA = 6 };
    const int parts   = kind == RGB ? 3 : kind == GREY_ALPHA ? 2 : kind == RGBA ? 4 : 1;
    const bool narrow = (kind == GREY || kind == PALETTE) && (bits == 1 || bits == 2 || bits == 4);
    if ((bits != 8 && !narrow) || kind > 6 || kind == 1 || kind == 5 || header[2] || header[3] || header[4])
        return {};

    // Its colours: of a palette or the levels of grey, and the one that is clear.
    std::array<std::array<uint8_t, 4>, 256> colors {};
    for (int i = 0; i < 256; i++)
        colors[i] = { 0, 0, 0, 255 };
    if (kind == GREY)
        for (int i = 0; i < 1 << bits; i++)
            colors[i][0] = colors[i][1] = colors[i][2] = (uint8_t)(i * 255 / ((1 << bits) - 1));
    int clear[3] = { -1, -1, -1 };
    Chunks chunks(data);
    const char* name = nullptr;
    while ((name = chunks.next()) && !is(name, "IDAT"))
    {
        if (is(name, "PLTE") && kind == PALETTE)
            for (size_t i = 0; i < std::min<size_t>(chunks.size / 3, 256); i++)
                std::memcpy(colors[i].data(), chunks.body + i * 3, 3);
        else if (is(name, "tRNS") && kind == PALETTE)
            for (size_t i = 0; i < std::min<size_t>(chunks.size, 256); i++)
                colors[i][3] = chunks.body[i];
        else if (is(name, "tRNS") && kind == GREY && chunks.size >= 2)
            colors[chunks.body[1]][3] = 0;
        else if (is(name, "tRNS") && kind == RGB && chunks.size >= 6)
            clear[0] = chunks.body[1], clear[1] = chunks.body[3], clear[2] = chunks.body[5];
    }
    if (!name)
        return {};

    const int64_t side = std::max(fromW, fromH), into = std::min<int64_t>(longest, side);
    const int toW = (int)std::max<int64_t>(1, fromW * into / side), toH = (int)std::max<int64_t>(1, fromH * into / side);
    // Of a box of many pixels, some eight to sixteen each way are enough.
    const int stepX = std::max(1, fromW / toW / 8), stepY = std::max(1, fromH / toH / 8);

    const size_t step = std::max(1, parts * bits / 8), size = ((size_t)fromW * parts * bits + 7) / 8;
    std::vector<uint8_t> row(size + 1), above(size + 1);
    std::vector<uint8_t> out((size_t)toW * toH * 4);
    std::vector<uint32_t> sums((size_t)toW * 4);
    std::vector<int> lefts(toW + 1);
    for (int x = 0; x <= toW; x++)
        lefts[x] = (int)((int64_t)x * fromW / toW);

    Rows rows(chunks);
    int read = 0;
    for (int y = 0; y < toH; y++)
    {
        const int top = (int)((int64_t)y * fromH / toH), bottom = (int)((int64_t)(y + 1) * fromH / toH);
        std::fill(sums.begin(), sums.end(), 0);
        int taken = 0;
        for (int from = top; from < bottom; from++)
        {
            std::swap(row, above);
            if (!rows.read(row.data(), size + 1) || !unfilter(row[0], row.data() + 1, above.data() + 1, size, step))
            {
                if (read == 0)
                    return {};
                w = toW, h = toH;
                return out;
            }
            read++;
            if ((from - top) % stepY)
                continue;
            taken++;
            const uint8_t* pixels = row.data() + 1;
            uint32_t* sum         = sums.data();
            for (int x = 0; x < toW; x++, sum += 4)
                for (int at = lefts[x]; at < lefts[x + 1]; at += stepX)
                {
                    uint32_t r, g, b, a = 255;
                    if (parts >= 3)
                    {
                        const uint8_t* p = pixels + (size_t)at * parts;
                        r = p[0], g = p[1], b = p[2];
                        if (parts == 4)
                            a = p[3];
                        else if ((int)r == clear[0] && (int)g == clear[1] && (int)b == clear[2])
                            a = 0;
                    }
                    else if (parts == 2)
                        r = g = b = pixels[(size_t)at * 2], a = pixels[(size_t)at * 2 + 1];
                    else
                    {
                        const int index = bits == 8 ? pixels[at] : pixels[(size_t)at * bits / 8] >> (8 - bits - at * bits % 8) & ((1 << bits) - 1);
                        const auto& c   = colors[index];
                        r = c[0], g = c[1], b = c[2], a = c[3];
                    }
                    sum[0] += r * a, sum[1] += g * a, sum[2] += b * a, sum[3] += a;
                }
        }
        uint8_t* to = out.data() + (size_t)y * toW * 4;
        for (int x = 0; x < toW; x++, to += 4)
        {
            const uint32_t* sum = &sums[(size_t)x * 4];
            const uint32_t a = sum[3], count = (uint32_t)taken * ((lefts[x + 1] - lefts[x] + stepX - 1) / stepX);
            if (a == 0)
                continue; // (transparent: zeros)
            for (int i = 0; i < 3; i++)
                to[i] = (uint8_t)((sum[i] + a / 2) / a);
            to[3] = (uint8_t)((a + count / 2) / count);
        }
    }
    w = toW, h = toH;
    return out;
}
