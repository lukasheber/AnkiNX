#include "util/steps_value.hpp"


namespace steps_value
{
namespace
{

constexpr double M = 60, H = 3600, D = 86400;

// Durations people use, shortest first.
const std::vector<double> LADDER = {
    1,      5,      10,     15,     20,     30,     45,     1 * M,  2 * M,  3 * M,  4 * M,  5 * M,
    6 * M,  8 * M,  10 * M, 12 * M, 15 * M, 20 * M, 25 * M, 30 * M, 40 * M, 45 * M, 50 * M, 1 * H,
    2 * H,  3 * H,  4 * H,  5 * H,  6 * H,  8 * H,  10 * H, 12 * H, 18 * H, 1 * D,  2 * D,  3 * D,
    4 * D,  5 * D,  6 * D,  7 * D,  10 * D, 14 * D, 21 * D, 30 * D,
};
// A new step's, after a shorter one.
const std::vector<double> USUAL = { 1 * M, 10 * M, 1 * H, 1 * D, 3 * D, 7 * D };

Step make(double seconds)
{
    long long whole  = (long long)(seconds + 0.5);
    const char* unit = "s";
    if (whole % (long long)D == 0)
        whole /= (long long)D, unit = "d";
    else if (whole % (long long)H == 0)
        whole /= (long long)H, unit = "h";
    else if (whole % (long long)M == 0)
        whole /= (long long)M, unit = "m";
    return { seconds, std::to_string(whole) + unit };
}

bool parseOne(const std::string& word, Step& out)
{
    // (by hand: strtod reads the decimal point of the system's language)
    double number = 0, place = 0;
    size_t i   = 0;
    bool digit = false;
    for (; i < word.size(); i++)
    {
        char c = word[i];
        if (c >= '0' && c <= '9')
        {
            digit = true;
            if (place > 0)
                number += (c - '0') * (place /= 10);
            else
                number = number * 10 + (c - '0');
        }
        else if (c == '.' && place == 0)
            place = 1;
        else
            break;
    }
    std::string unit = word.substr(i);
    double seconds   = unit.empty() || unit == "m" ? M : unit == "s" ? 1 : unit == "h" ? H : unit == "d" ? D : 0;
    if (!digit || number <= 0 || seconds == 0)
        return false;
    out = { number * seconds, unit.empty() ? word + "m" : word };
    return true;
}

} // namespace

bool parse(const std::string& text, std::vector<Step>& out)
{
    std::vector<Step> steps;
    std::string word;
    for (size_t i = 0; i <= text.size(); i++)
    {
        if (i < text.size() && text[i] != ' ')
        {
            word += text[i];
            continue;
        }
        Step step;
        if (!word.empty() && !parseOne(word, step))
            return false;
        if (!word.empty())
            steps.push_back(step);
        word.clear();
    }
    out = steps;
    return true;
}

std::string join(const std::vector<Step>& steps)
{
    std::string text;
    for (const Step& step : steps)
        text += (text.empty() ? "" : " ") + step.text;
    return text;
}

Step move(const Step& step, int direction)
{
    // (with a hair of tolerance: "0.5m" is 30 seconds)
    if (direction > 0)
    {
        for (double next : LADDER)
            if (next > step.seconds + 0.01)
                return make(next);
    }
    else
        for (size_t i = LADDER.size(); i-- > 0;)
            if (LADDER[i] < step.seconds - 0.01)
                return make(LADDER[i]);
    return step;
}

Step after(const std::vector<Step>& steps, int index)
{
    if (steps.empty() || index < 0 || index >= (int)steps.size())
        return make(USUAL.front());
    for (double next : USUAL)
        if (next > steps[index].seconds + 0.01)
        {
            // (shorter than the one that follows, if it can be)
            if (index + 1 < (int)steps.size() && next >= steps[index + 1].seconds)
                break;
            return make(next);
        }
    return move(steps[index], 1);
}

} // namespace steps_value
