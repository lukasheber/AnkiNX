// Pictures larger than the screen can show, made smaller before they go to
// the GPU: a 12-megapixel photo is 48 MB there, and the console has little.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

// RGBA `pixels` (w x h) fitted into `longest` pixels each way: w and h become
// the new size. Empty, and w and h as they were, when they fit already. Each
// new pixel is the average of those it covers, by their opacity.
inline std::vector<uint8_t> downscaleRgba(const uint8_t* pixels, int& w, int& h, int longest)
{
    if (!pixels || w <= 0 || h <= 0 || std::max(w, h) <= longest)
        return {};
    const int64_t side = std::max(w, h);
    const int toW      = std::max<int64_t>(1, (int64_t)w * longest / side);
    const int toH      = std::max<int64_t>(1, (int64_t)h * longest / side);
    std::vector<uint8_t> out((size_t)toW * toH * 4);
    uint8_t* to = out.data();
    for (int y = 0; y < toH; y++)
    {
        const int top    = (int)((int64_t)y * h / toH);
        const int bottom = std::max(top + 1, (int)((int64_t)(y + 1) * h / toH));
        for (int x = 0; x < toW; x++, to += 4)
        {
            const int left  = (int)((int64_t)x * w / toW);
            const int right = std::max(left + 1, (int)((int64_t)(x + 1) * w / toW));
            uint64_t r = 0, g = 0, b = 0, a = 0;
            for (int sy = top; sy < bottom; sy++)
            {
                const uint8_t* from = pixels + ((size_t)sy * w + left) * 4;
                for (int sx = left; sx < right; sx++, from += 4)
                {
                    r += (uint32_t)from[0] * from[3];
                    g += (uint32_t)from[1] * from[3];
                    b += (uint32_t)from[2] * from[3];
                    a += from[3];
                }
            }
            if (a == 0)
                continue; // (transparent: zeros)
            const uint64_t count = (uint64_t)(bottom - top) * (right - left);
            to[0]                = (uint8_t)((r + a / 2) / a);
            to[1]                = (uint8_t)((g + a / 2) / a);
            to[2]                = (uint8_t)((b + a / 2) / a);
            to[3]                = (uint8_t)((a + count / 2) / count);
        }
    }
    w = toW;
    h = toH;
    return out;
}

// How many pixels long a picture (w x h) may be, with `left` bytes to spend on
// it and on all that follow: one takes an eighth of them at most. The first
// thirty photos or so are as sharp as the screen can show, the next ones less
// and less, and no number of them takes everything: with no graphics memory
// left the screen stops being drawn.
inline int pictureLongest(int w, int h, size_t left)
{
    int longest = 2048;
    while (longest > 64)
    {
        const double scale = std::min(1.0, (double)longest / std::max({ w, h, 1 }));
        if (w * scale * h * scale * 4 * 8 <= (double)left)
            break;
        longest /= 2;
    }
    return longest;
}
