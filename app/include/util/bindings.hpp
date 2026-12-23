#pragma once

#include <array>
#include <cstddef>

// The study screen's actions and how binding a button moves the others
// (nothing of the screen or the settings here: tests/bindings_test.cpp).
namespace controls
{

enum class Action
{
    ShowAnswer, // also "Good" on the answer side, as before
    Again,
    Hard,
    Good,
    Easy,
    Undo,
    ReplayAudio,
    Hints, // and "Toggle masks" on Image Occlusion answers
    ZoomOut,
    ZoomIn,
    _Count,
};

constexpr size_t ACTIONS = (size_t)Action::_Count;

// Whether one button can't do both: they are used on the same side of the
// card. (Hints and Undo share X on one Joy-Con: hints only where there are.)
inline bool clash(Action a, Action b)
{
    if ((a == Action::Undo && b == Action::Hints) || (a == Action::Hints && b == Action::Undo))
        return false;
    auto sides = [](Action x) { // 1: the question, 2: the answer
        return x == Action::ShowAnswer ? 1 : x >= Action::Again && x <= Action::Easy ? 2 : 3;
    };
    return (sides(a) & sides(b)) != 0;
}

// Bind `button` to `action`. What was on that button gets the old button of
// `action`; where that would leave two actions of one side on it (one Joy-Con's
// A shows the answer and is Good), it stays if it can share the button with
// `action`, else the one in its way moves to `button`.
// Returns the last action moved, or _Count.
template <typename Button>
Action bindButton(std::array<Button, ACTIONS>& b, Action action, Button button, Button unbound)
{
    const std::array<Button, ACTIONS> before = b;
    const Button old                         = b[(size_t)action];
    Action moved                             = Action::_Count;
    if (old == button)
        return moved;
    b[(size_t)action] = button;
    for (size_t i = 0; i < ACTIONS; i++)
    {
        if (before[i] != button)
            continue;
        std::array<bool, ACTIONS> inTheWay {};
        bool free = true;
        for (size_t j = 0; j < ACTIONS; j++)
            if (old != unbound && j != (size_t)action && before[j] == old && clash((Action)i, (Action)j))
            {
                inTheWay[j] = true;
                free        = false;
            }
        if (!free && !clash((Action)i, action))
            continue;
        for (size_t j = 0; j < ACTIONS; j++)
            if (inTheWay[j])
                b[j] = button;
        b[i]  = old;
        moved = (Action)i;
    }
    return moved;
}

} // namespace controls
