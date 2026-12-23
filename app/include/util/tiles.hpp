// Where the copies of a repeated background picture go, along one axis.
#pragma once

#include <cmath>
#include <vector>

struct Tile
{
    float from, to;
};

// The copies of one `size` long, the first at `start`, that show between
// `from` and `to`; without `repeat`, that one only.
inline std::vector<Tile> tiles(float start, float size, float from, float to, bool repeat)
{
    std::vector<Tile> out;
    if (!(size > 0) || !(to > from))
        return out;
    if (!repeat)
    {
        if (start < to && start + size > from)
            out.push_back({ start, start + size });
        return out;
    }
    // A strip of a gradient, a pixel or two wide: the same stretched. So is
    // one there would be too many of to draw at every frame.
    if (size <= 2 || (to - from) / size > 300)
        return { { from, to } };
    for (float at = start + std::floor((from - start) / size) * size; at < to; at += size)
        out.push_back({ at, at + size });
    return out;
}
