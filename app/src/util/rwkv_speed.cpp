#include "util/rwkv_speed.hpp"

namespace rwkv_speed
{

Offer Watch::next(long waitMs, bool precompute, bool approximate)
{
    if (waitMs < slowMs)
    {
        run      = 0;
        runTotal = 0;
        return Offer::None;
    }
    run++;
    runTotal += waitMs;
    if (run < slowInARow)
        return Offer::None;
    Offer offer = Offer::None;
    if (!precompute && !offeredPrecompute)
    {
        offer             = Offer::Precompute;
        offeredPrecompute = true;
    }
    // (only once precompute is on: it alone keeps the queue exact)
    else if (precompute && !approximate && !offeredApproximate)
    {
        offer              = Offer::Approximate;
        offeredApproximate = true;
    }
    lastAverage = runTotal / run;
    // A new run of slow answers for the next offer (after the option is on).
    run      = 0;
    runTotal = 0;
    return offer;
}

} // namespace rwkv_speed
