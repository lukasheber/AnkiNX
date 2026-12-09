#include "util/rwkv_speed.hpp"

namespace rwkv_speed
{

Offer Watch::next(long waitMs, bool precompute, bool approximate)
{
    if (count == window)
    {
        for (int i = 1; i < window; i++)
            waits[i - 1] = waits[i];
        count--;
    }
    waits[count++] = waitMs;
    int slow       = 0;
    long slowTotal = 0;
    for (int i = 0; i < count; i++)
        if (waits[i] >= slowMs)
        {
            slow++;
            slowTotal += waits[i];
        }
    if (count < window || slow < slowOfWindow)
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
    if (offer == Offer::None)
        return offer;
    lastAverage = slowTotal / slow;
    // New answers for the next offer (after the option is on).
    count = 0;
    return offer;
}

} // namespace rwkv_speed
