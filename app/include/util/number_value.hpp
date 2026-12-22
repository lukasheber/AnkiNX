#pragma once

#include <string>

// The numbers a setting takes and how they are changed and typed, without the
// interface (view/number_input shows them; tests/number_test checks them).
struct NumberSpec
{
    double min = 0, max = 9999;
    // Left/right and up/down.
    double step = 1, bigStep = 10;
    // The decimals shown (more when the value has more), 0 for whole numbers.
    int decimals = 0;
};

namespace number_value
{

// "0.90", "20".
std::string format(const NumberSpec& spec, double value);

// The value one press away (direction -1 or 1), within the limits: the next
// multiple of the step, so an odd value joins the round ones. `held`: how many
// times the held button has repeated; long ranges then go faster.
double move(const NumberSpec& spec, double value, int direction, bool big, int held = 0);

// What was typed, within the limits: "0.92", ".92", "0,92" and, where a
// number that large isn't allowed, "92" are all 0.92. False: not a number.
bool parse(const NumberSpec& spec, const std::string& text, double& value);

// The same number, as far as it is shown and saved.
bool same(double a, double b);

} // namespace number_value
