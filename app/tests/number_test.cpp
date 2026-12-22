// The number window's values (util/number_value.cpp): run with `number_test`;
// prints the failures and exits 1 if any.

#include "util/number_value.hpp"

#include <cstdio>
#include <string>

static int failures = 0;

static void expect(const std::string& what, const std::string& got, const std::string& wanted)
{
    if (got != wanted)
    {
        std::printf("FAIL %s: got \"%s\", wanted \"%s\"\n", what.c_str(), got.c_str(), wanted.c_str());
        failures++;
    }
}

static std::string typed(const NumberSpec& spec, const std::string& text)
{
    double value = 0;
    return number_value::parse(spec, text, value) ? number_value::format(spec, value) : "none";
}

static std::string moved(const NumberSpec& spec, double value, int direction, bool big = false, int held = 0)
{
    return number_value::format(spec, number_value::move(spec, value, direction, big, held));
}

int main()
{
    const NumberSpec retention { 0.7, 0.99, 0.01, 0.05, 2 };
    const NumberSpec days { 1, 36500, 1, 10, 0 };
    const NumberSpec modifier { 0.5, 2, 0.05, 0.25, 2 };

    // Shown: the backend's 32-bit numbers, and decimals set elsewhere.
    expect("0.9f", number_value::format(retention, 0.9f), "0.90");
    expect("0.875", number_value::format(retention, 0.875), "0.875");
    expect("20", number_value::format(days, 20), "20");

    // Typed: any way of writing the same retention.
    for (const char* text : { "0.92", ".92", "0,92", ",92", "92", " 0.92 " })
        expect(std::string("typing ") + text, typed(retention, text), "0.92");
    expect("typing 100", typed(retention, "100"), "0.99");
    expect("typing 0.5", typed(retention, "0.5"), "0.70");
    expect("typing 0.925", typed(retention, "0.925"), "0.925");
    expect("typing 90 for a multiplier", typed(modifier, "90"), "0.90");
    expect("typing 2 for a multiplier", typed(modifier, "2"), "2.00");
    expect("typing 50000 days", typed(days, "50000"), "36500");
    expect("typing 0 days", typed(days, "0"), "1");
    for (const char* text : { "", " ", ".", "1.2.3", "abc", "-5", "1e3", "nan" })
        expect(std::string("typing ") + text, typed(retention, text), "none");

    // Moved: by steps, never off by one from rounding, and within the limits.
    double value = 0.7;
    for (int i = 71; i <= 99; i++)
    {
        value = number_value::move(retention, value, 1, false);
        expect("up to " + std::to_string(i), number_value::format(retention, value), "0." + std::to_string(i));
    }
    expect("above the limit", moved(retention, value, 1), "0.99");
    for (int i = 98; i >= 70; i--)
    {
        value = number_value::move(retention, value, -1, false);
        expect("down to " + std::to_string(i), number_value::format(retention, value), "0." + std::to_string(i));
    }
    expect("below the limit", moved(retention, value, -1), "0.70");
    expect("0.9f up", moved(retention, 0.9f, 1), "0.91");
    expect("0.9f down", moved(retention, 0.9f, -1), "0.89");
    expect("0.92 a big step up", moved(retention, 0.92, 1, true), "0.95");
    expect("0.92 a big step down", moved(retention, 0.92, -1, true), "0.90");
    expect("0.95 a big step up", moved(retention, 0.95, 1, true), "0.99");
    expect("1 day a big step up", moved(days, 1, 1, true), "10");
    expect("36500 up", moved(days, 36500, 1), "36500");

    // Held: faster in long ranges only.
    expect("held a little", moved(days, 20, 1, false, 5), "21");
    expect("held", moved(days, 23, 1, false, 12), "30");
    expect("held long", moved(days, 230, 1, false, 30), "300");
    expect("held in a short range", moved(retention, 0.8, 1, false, 50), "0.81");

    expect("0.9f is 0.9", number_value::same(0.9f, 0.9) ? "same" : "other", "same");
    expect("0.91 isn't 0.9", number_value::same(0.91, 0.9) ? "same" : "other", "other");

    if (failures == 0)
        std::printf("number_test: all passed\n");
    return failures == 0 ? 0 : 1;
}
