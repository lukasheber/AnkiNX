// Binding buttons (util/bindings.hpp): whatever is bound, no button may end
// up with two actions of the same side of the card, one of which could then
// never be used. Prints the failures and exits 1 if any.

#include "util/bindings.hpp"

#include <cstdio>
#include <vector>

using controls::Action;
using controls::ACTIONS;
using Bindings = std::array<int, ACTIONS>;

constexpr int NONE = -1;
static const char* NAMES[] = { "show answer", "again", "hard", "good", "easy", "undo", "replay", "hints", "zoom out", "zoom in" };
// The defaults of util/controls.cpp, with a number for each button.
enum { A, X, Y, L, R, ZL, ZR, MINUS, LSTICK, RSTICK, LEFT, RIGHT, BUTTONS };
static const Bindings STANDARD   = { A, ZL, L, R, ZR, MINUS, Y, X, LSTICK, RSTICK };
static const Bindings ONE_JOYCON = { A, L, Y, A, R, X, LSTICK, X, NONE, NONE };

static int failures = 0;

static void check(bool ok, const char* what)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", what);
        failures++;
    }
}

static int clashes(const Bindings& b)
{
    int n = 0;
    for (size_t i = 0; i < ACTIONS; i++)
        for (size_t j = i + 1; j < ACTIONS; j++)
            if (b[i] != NONE && b[i] == b[j] && controls::clash((Action)i, (Action)j))
                n++;
    return n;
}

int main()
{
    check(clashes(STANDARD) == 0 && clashes(ONE_JOYCON) == 0, "the defaults have no clash");

    // Every binding, and every second one after it.
    for (const Bindings& start : { STANDARD, ONE_JOYCON })
        for (size_t a = 0; a < ACTIONS; a++)
            for (int button = 0; button < BUTTONS; button++)
            {
                Bindings once = start;
                controls::bindButton(once, (Action)a, button, NONE);
                check(once[a] == button, "the action gets the button");
                if (clashes(once))
                {
                    std::printf("FAIL %s on button %d: two actions on one button\n", NAMES[a], button);
                    failures++;
                    continue;
                }
                for (size_t a2 = 0; a2 < ACTIONS; a2++)
                    for (int button2 = 0; button2 < BUTTONS; button2++)
                    {
                        Bindings twice = once;
                        controls::bindButton(twice, (Action)a2, button2, NONE);
                        if (twice[a2] != button2 || clashes(twice))
                        {
                            std::printf("FAIL %s on %d, then %s on %d\n", NAMES[a], button, NAMES[a2], button2);
                            failures++;
                        }
                    }
            }

    // Two buttons swap where nothing is in the way, as before.
    Bindings b = STANDARD;
    check(controls::bindButton(b, Action::Again, (int)ZR, NONE) == Action::Easy, "says what moved");
    check(b[(size_t)Action::Easy] == ZL, "Easy gets Again's button");
    // One Joy-Con: show the answer with SR. Easy stays there, not on Good's A.
    b = ONE_JOYCON;
    controls::bindButton(b, Action::ShowAnswer, (int)R, NONE);
    check(b[(size_t)Action::Easy] == R && b[(size_t)Action::Good] == A, "Easy keeps SR, Good keeps A");
    // The same button again changes nothing.
    b = ONE_JOYCON;
    check(controls::bindButton(b, Action::Good, (int)A, NONE) == Action::_Count && b == ONE_JOYCON, "bound already");

    if (failures == 0)
        std::printf("bindings: all passed\n");
    return failures ? 1 : 0;
}
