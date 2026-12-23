// Which way up a photo is: cameras and phones save the picture as the sensor
// saw it and say in its EXIF data how to turn it, which browsers do (stb_image
// doesn't).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The EXIF orientation of a JPEG file, 1 (as it is) to 8; 1 when it says none.
inline int jpegOrientation(const std::string& data)
{
    auto byte = [&](size_t at) -> uint32_t { return at < data.size() ? (uint8_t)data[at] : 0; };
    if (byte(0) != 0xFF || byte(1) != 0xD8)
        return 1;
    size_t at = 2;
    while (at + 4 <= data.size() && byte(at) == 0xFF)
    {
        uint32_t marker = byte(at + 1);
        if (marker == 0xFF) // (padding)
        {
            at++;
            continue;
        }
        size_t length = byte(at + 2) << 8 | byte(at + 3);
        if (marker == 0xDA || marker == 0xD9 || length < 2)
            return 1; // the picture itself: no EXIF before it
        if (marker != 0xE1 || data.compare(at + 4, 6, std::string("Exif\0\0", 6)) != 0)
        {
            at += 2 + length;
            continue;
        }
        // A TIFF header and its first directory, in either byte order.
        const size_t tiff = at + 10, end = at + 2 + length;
        const bool little = byte(tiff) == 'I';
        auto u16          = [&](size_t i) { return little ? byte(i) | byte(i + 1) << 8 : byte(i) << 8 | byte(i + 1); };
        auto u32 = [&](size_t i) { return little ? u16(i) | u16(i + 2) << 16 : u16(i) << 16 | u16(i + 2); };
        const size_t dir = tiff + u32(tiff + 4);
        const size_t n   = dir + 2 <= end ? u16(dir) : 0;
        for (size_t i = 0; i < n && dir + 2 + (i + 1) * 12 <= end; i++)
            if (size_t entry = dir + 2 + i * 12; u16(entry) == 0x0112)
            {
                uint32_t value = u16(entry + 8);
                return value >= 1 && value <= 8 ? (int)value : 1;
            }
        return 1;
    }
    return 1;
}

// RGBA `pixels` (w x h) turned upright; w and h become the new size. Empty,
// and w and h as they were, when they are already.
inline std::vector<uint8_t> uprightRgba(const uint8_t* pixels, int& w, int& h, int orientation)
{
    if (!pixels || w <= 0 || h <= 0 || orientation < 2 || orientation > 8)
        return {};
    const bool turned = orientation >= 5; // a quarter turn: sides swapped
    const int toW = turned ? h : w, toH = turned ? w : h;
    std::vector<uint8_t> out((size_t)w * h * 4);
    uint8_t* to = out.data();
    for (int y = 0; y < toH; y++)
        for (int x = 0; x < toW; x++, to += 4)
        {
            int sx = turned ? y : x, sy = turned ? x : y;
            // (which of the picture's sides are the other way round)
            if (orientation == 2 || orientation == 3 || orientation == 7 || orientation == 8)
                sx = w - 1 - sx;
            if (orientation == 3 || orientation == 4 || orientation == 6 || orientation == 7)
                sy = h - 1 - sy;
            const uint8_t* from = pixels + ((size_t)sy * w + sx) * 4;
            for (int c = 0; c < 4; c++)
                to[c] = from[c];
        }
    w = toW;
    h = toH;
    return out;
}
