#include "util/number_value.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace number_value
{
namespace
{

// The backend keeps 32-bit numbers (0.9 comes back as 0.8999999762).
constexpr int MAX_DECIMALS = 4;

double rounded(double value)
{
    double scale = std::pow(10.0, MAX_DECIMALS);
    return std::round(value * scale) / scale;
}

} // namespace

std::string format(const NumberSpec& spec, double value)
{
    char buf[48];
    if (spec.decimals <= 0)
    {
        std::snprintf(buf, sizeof buf, "%lld", (long long)std::llround(value));
        return buf;
    }
    std::snprintf(buf, sizeof buf, "%.*f", MAX_DECIMALS, rounded(value));
    std::string text = buf;
    size_t shortest  = text.find('.') + 1 + spec.decimals;
    while (text.size() > shortest && text.back() == '0')
        text.pop_back();
    return text;
}

double move(const NumberSpec& spec, double value, int direction, bool big, int held)
{
    double step = big ? spec.bigStep : spec.step;
    // Held: ten and then a hundred steps at a time, in ranges with room for it.
    for (int factor : { 100, 10 })
        if (held >= (factor == 100 ? 30 : 12) && step * factor <= (spec.max - spec.min) / 20)
        {
            step *= factor;
            break;
        }
    // (from the value as shown, with a hair of tolerance for the division)
    double at   = rounded(value) / step;
    double next = direction > 0 ? std::floor(at + 1e-6) + 1 : std::ceil(at - 1e-6) - 1;
    return rounded(std::clamp(next * step, spec.min, spec.max));
}

bool parse(const NumberSpec& spec, const std::string& text, double& value)
{
    std::string plain;
    for (char c : text)
        if (c != ' ')
            plain += c == ',' ? '.' : c;
    bool digit = false;
    int points = 0;
    for (char c : plain)
    {
        if (c >= '0' && c <= '9')
            digit = true;
        else if (c == '.')
            points++;
        else
            return false;
    }
    if (!digit || points > 1)
        return false;
    // (by hand: strtod reads the decimal point of the system's language)
    double number = 0, place = 0;
    for (char c : plain)
    {
        if (c == '.')
            place = 1;
        else if (place > 0)
            number += (c - '0') * (place /= 10);
        else
            number = number * 10 + (c - '0');
    }
    if (spec.decimals > 0 && points == 0 && number > spec.max && number / 100 >= spec.min && number / 100 <= spec.max)
        number /= 100;
    if (spec.decimals <= 0)
        number = std::round(number);
    value = rounded(std::clamp(number, spec.min, spec.max));
    return true;
}

bool same(double a, double b) { return std::fabs(a - b) < 0.5 * std::pow(10.0, -MAX_DECIMALS); }

} // namespace number_value
