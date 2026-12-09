// When the study screen offers RWKV-Instant's speed options
// (util/rwkv_speed.cpp): run with `rwkv_speed_test`; prints the failures and
// exits 1 if any.

#include "util/rwkv_speed.hpp"

#include <cstdio>
#include <initializer_list>

using rwkv_speed::Offer;
using rwkv_speed::Watch;

static int failures = 0;

static void expect(const char* what, bool ok)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", what);
        failures++;
    }
}

int main()
{
    {
        // Three slow answers: Precompute, with their average wait.
        Watch watch;
        expect("1st slow", watch.next(3000, false, false) == Offer::None);
        expect("2nd slow", watch.next(3200, false, false) == Offer::None);
        expect("3rd slow offers precompute", watch.next(3400, false, false) == Offer::Precompute);
        expect("average", watch.averageMs() == 3200);
        // Not again this session (Not now), however slow.
        for (int i = 0; i < 9; i++)
            expect("precompute once a session", watch.next(4000, false, false) == Offer::None);
    }
    {
        // One slow answer among quick ones: nothing.
        Watch watch;
        for (long wait : { 200L, 9000L, 200L, 200L, 9000L, 200L })
            expect("one slow in three", watch.next(wait, false, false) == Offer::None);
        // Two of the last three: every other card waiting (Precompute on,
        // answered before the re-score was done) is slow too.
        expect("two of three", watch.next(14000, false, false) == Offer::Precompute);
        expect("slow answers' average", watch.averageMs() == 11500);
        Watch alternate;
        expect("alternate 1", alternate.next(14000, true, false) == Offer::None);
        expect("alternate 2", alternate.next(50, true, false) == Offer::None);
        expect("alternate 3", alternate.next(14000, true, false) == Offer::Approximate);
        expect("alternate average", alternate.averageMs() == 14000);
        // (just below the threshold is quick)
        Watch edge;
        for (int i = 0; i < 5; i++)
            expect("below the threshold", edge.next(rwkv_speed::slowMs - 1, false, false) == Offer::None);
    }
    {
        // Precompute turned on and still slow: Approximate, after a new run.
        Watch watch;
        for (int i = 0; i < 2; i++)
            watch.next(3000, false, false);
        expect("precompute", watch.next(3000, false, false) == Offer::Precompute);
        expect("new run 1", watch.next(2000, true, false) == Offer::None);
        expect("new run 2", watch.next(2000, true, false) == Offer::None);
        expect("then approximate", watch.next(2000, true, false) == Offer::Approximate);
        for (int i = 0; i < 6; i++)
            expect("approximate once a session", watch.next(2000, true, false) == Offer::None);
    }
    {
        // Both on: nothing left to offer.
        Watch watch;
        for (int i = 0; i < 6; i++)
            expect("both on", watch.next(5000, true, true) == Offer::None);
        // Approximate on without precompute: precompute is what's offered.
        Watch other;
        for (int i = 0; i < 2; i++)
            other.next(5000, false, true);
        expect("approximate without precompute", other.next(5000, false, true) == Offer::Precompute);
    }
    if (failures == 0)
        std::printf("rwkv_speed: all passed\n");
    return failures == 0 ? 0 : 1;
}
