// CSS filters on pictures (filter: brightness(0.8), invert(1), blur(20px)...),
// worked into their pixels when they are loaded.
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "util/downscale.hpp"

namespace picture_filter
{

// What a pixel's red, green and blue become: a row each, the fourth number of
// it added (1 is full).
using Colors = std::array<float, 12>;

struct Filter
{
    std::vector<Colors> steps; // one after the other
    float blur = 0;            // CSS pixels

    bool any() const { return blur > 0 || !steps.empty(); }

    void then(const Colors& next)
    {
        if (next != Colors { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 })
            steps.push_back(next);
    }

    // The functions of a filter property, after what is there. Those that
    // don't change a picture's own pixels (opacity, drop-shadow, url) are
    // left out.
    void add(const std::string& css)
    {
        size_t at = 0;
        while (at < css.size())
        {
            size_t open = css.find('(', at);
            if (open == std::string::npos)
                break;
            size_t start = open;
            while (start > at && (std::isalpha((unsigned char)css[start - 1]) || css[start - 1] == '-'))
                start--;
            std::string name = css.substr(start, open - start);
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            size_t close = open + 1;
            for (int depth = 1; close < css.size(); close++)
                if ((depth += css[close] == '(' ? 1 : css[close] == ')' ? -1 : 0) == 0)
                    break;
            std::string text = css.substr(open + 1, close - open - 1);
            at               = close + 1;

            const char* from = text.c_str();
            char* end        = nullptr;
            float value      = std::strtof(from, &end);
            bool given       = end != from;
            std::string unit = end;
            unit.erase(std::remove_if(unit.begin(), unit.end(), [](unsigned char c) { return std::isspace(c); }), unit.end());
            if (!given && text.find_first_not_of(" \t\n") != std::string::npos)
                continue;
            if (unit == "%")
                value /= 100;

            // https://www.w3.org/TR/filter-effects-1/#filter-functions
            float amount  = given ? std::max(0.0f, value) : 1;
            float upTo1   = std::min(amount, 1.0f), rest = 1 - upTo1;
            auto lumaMix  = [](float r, float g, float b, float s) { // (s: how much of a colour's own stays)
                return Colors { r + (1 - r) * s, g - g * s, b - b * s, 0, r - r * s, g + (1 - g) * s, b - b * s, 0,
                                               r - r * s, g - g * s, b + (1 - b) * s, 0 };
            };
            if (name == "brightness")
                then({ amount, 0, 0, 0, 0, amount, 0, 0, 0, 0, amount, 0 });
            else if (name == "contrast")
            {
                float add = 0.5f - amount / 2;
                then({ amount, 0, 0, add, 0, amount, 0, add, 0, 0, amount, add });
            }
            else if (name == "invert")
            {
                float k = 1 - 2 * upTo1;
                then({ k, 0, 0, upTo1, 0, k, 0, upTo1, 0, 0, k, upTo1 });
            }
            else if (name == "grayscale")
                then(lumaMix(0.2126f, 0.7152f, 0.0722f, rest));
            else if (name == "saturate")
                then(lumaMix(0.213f, 0.715f, 0.072f, amount));
            else if (name == "sepia")
                then({ 0.393f + 0.607f * rest, 0.769f - 0.769f * rest, 0.189f - 0.189f * rest, 0, 0.349f - 0.349f * rest,
                       0.686f + 0.314f * rest, 0.168f - 0.168f * rest, 0, 0.272f - 0.272f * rest, 0.534f - 0.534f * rest,
                       0.131f + 0.869f * rest, 0 });
            else if (name == "hue-rotate" && given)
            {
                float turn = unit == "rad" ? value : unit == "turn" ? value * 6.2831853f : unit == "grad" ? value * 0.01570796f
                                                                                                         : value * 0.01745329f;
                float c = std::cos(turn), s = std::sin(turn);
                then({ 0.213f + c * 0.787f - s * 0.213f, 0.715f - c * 0.715f - s * 0.715f, 0.072f - c * 0.072f + s * 0.928f, 0,
                       0.213f - c * 0.213f + s * 0.143f, 0.715f + c * 0.285f + s * 0.140f, 0.072f - c * 0.072f - s * 0.283f, 0,
                       0.213f - c * 0.213f - s * 0.787f, 0.715f - c * 0.715f + s * 0.715f, 0.072f + c * 0.928f + s * 0.072f, 0 });
            }
            else if (name == "blur" && given)
                blur += amount * (unit == "em" || unit == "rem" ? 16 : 1);
        }
    }

    // As part of a name, and back.
    std::string text() const
    {
        char number[24];
        std::snprintf(number, sizeof number, "%.3g", blur);
        std::string out = number;
        for (const Colors& step : steps)
            for (float v : step)
            {
                std::snprintf(number, sizeof number, ",%.4g", v);
                out += number;
            }
        return out;
    }
    static Filter fromText(const std::string& text)
    {
        std::vector<float> numbers;
        for (const char* at = text.c_str(); *at;)
        {
            char* end   = nullptr;
            float value = std::strtof(at, &end);
            if (end == at)
                break;
            numbers.push_back(value);
            at = *end == ',' ? end + 1 : end;
        }
        Filter f;
        f.blur = numbers.empty() ? 0 : numbers[0];
        for (size_t i = 1; i + 12 <= numbers.size(); i += 12)
        {
            Colors step;
            std::copy_n(numbers.begin() + i, 12, step.begin());
            f.steps.push_back(step);
        }
        return f;
    }

    void recolor(uint8_t* pixels, int width, int height, int stride) const
    {
        for (const Colors& step : steps)
        {
            int m[12];
            for (int i = 0; i < 12; i++)
                m[i] = (int)std::lround(std::clamp(step[i], -100.0f, 100.0f) * (i % 4 == 3 ? 255 * 1024 : 1024));
            auto byte = [](int v) { return (uint8_t)std::clamp((v + 512) >> 10, 0, 255); };
            for (int y = 0; y < height; y++)
                for (uint8_t *p = pixels + (size_t)y * stride, *end = p + (size_t)width * 4; p < end; p += 4)
                {
                    int r = p[0], g = p[1], b = p[2];
                    p[0] = byte(m[0] * r + m[1] * g + m[2] * b + m[3]);
                    p[1] = byte(m[4] * r + m[5] * g + m[6] * b + m[7]);
                    p[2] = byte(m[8] * r + m[9] * g + m[10] * b + m[11]);
                }
        }
    }

    // `pixels` blurred: a small picture (w and h become its size), smooth when
    // it is drawn at the original's. `shown` is about how many CSS pixels long
    // it is on the card.
    std::vector<uint8_t> blurred(const uint8_t* pixels, int& w, int& h, float shown) const
    {
        const float texel = std::max(1.0f, blur / 2); // CSS pixels each new pixel stands for
        int longest       = std::clamp((int)std::lround(shown / texel), 8, 1024);
        auto out          = downscaleRgba(pixels, w, h, longest);
        if (out.empty())
            out.assign(pixels, pixels + (size_t)w * h * 4);
        const float sigma = std::max(0.3f, blur * std::max(w, h) / std::max(1.0f, shown));
        const int reach   = std::max(1, (int)std::ceil(sigma * 2.5f));
        std::vector<float> weight(reach + 1);
        float sum = 0;
        for (int i = 0; i <= reach; i++)
        {
            weight[i] = std::exp(-(float)(i * i) / (2 * sigma * sigma));
            sum += weight[i] * (i ? 2 : 1);
        }
        std::vector<float> from(out.size()), to(out.size());
        for (size_t i = 0; i < out.size(); i += 4)
        {
            float a = out[i + 3];
            for (int k = 0; k < 3; k++)
                from[i + k] = out[i + k] * a / 255;
            from[i + 3] = a;
        }
        for (int pass = 0; pass < 2; pass++)
        {
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                    for (int k = 0; k < 4; k++)
                    {
                        float total = 0;
                        for (int i = -reach; i <= reach; i++)
                        {
                            int sx = pass ? x : std::clamp(x + i, 0, w - 1), sy = pass ? std::clamp(y + i, 0, h - 1) : y;
                            total += from[((size_t)sy * w + sx) * 4 + k] * weight[std::abs(i)];
                        }
                        to[((size_t)y * w + x) * 4 + k] = total / sum;
                    }
            from.swap(to);
        }
        for (size_t i = 0; i < out.size(); i += 4)
        {
            float a = from[i + 3];
            for (int k = 0; k < 3; k++)
                out[i + k] = (uint8_t)std::clamp(a > 0 ? from[i + k] * 255 / a + 0.5f : 0.0f, 0.0f, 255.0f);
            out[i + 3] = (uint8_t)std::clamp(a + 0.5f, 0.0f, 255.0f);
        }
        return out;
    }
};

} // namespace picture_filter
