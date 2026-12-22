#pragma once

#include <string>
#include <vector>

// Learning steps as Anki writes them ("1m 10m 1d"), and the steps window's
// moves. No borealis: tests/number_test.cpp.
namespace steps_value
{

struct Step
{
    double seconds = 60;
    std::string text; // as typed, until it is changed
};

// s, m, h and d, minutes without a unit; false if any step isn't a duration
// above zero (`out` is left as it was).
bool parse(const std::string& text, std::vector<Step>& out);
std::string join(const std::vector<Step>& steps);
// The next usual duration, longer (1) or shorter (-1); the same at the end.
Step move(const Step& step, int direction);
// The step to add after `index` (the first one if there are none).
Step after(const std::vector<Step>& steps, int index);

} // namespace steps_value
