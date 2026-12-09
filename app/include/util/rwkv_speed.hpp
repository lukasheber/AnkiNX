#pragma once

// When RWKV-Instant makes the study screen slow: after each answer it
// re-scores the queue, which on the console takes seconds with many cards.
// The study screen times RWKV's part of each answer's wait for the next card
// and, when most of the last few were slow, offers the preset option that
// would make it faster
// (the desktop's own options; the app never changes them by itself).
namespace rwkv_speed
{

enum class Offer
{
    None,
    // "Precompute next card": the next card at once, the queue re-scored
    // while it is shown (still exact).
    Precompute,
    // "Faster, approximate queue updates": only the answered and the most
    // urgent cards re-scored (approximate order).
    Approximate,
};

// A wait this long (ms) is slow...
constexpr long slowMs = 1500;
// ...and this many of the last `window` answers slow make an offer. (Not
// all in a row: with "Precompute next card", answering before the re-score
// is done makes every other card wait.)
constexpr int window   = 3;
constexpr int slowOfWindow = 2;

// One study session's answers. Each option is offered at most once a session.
class Watch
{
  public:
    // After an answer, the next card of an RWKV-Instant deck came: `waitMs`
    // of the wait was RWKV's (re-scoring the queue), with the preset's
    // options as they are now.
    // Returns what to offer, if anything; `averageMs()` is then the slow
    // answers' average wait.
    Offer next(long waitMs, bool precompute, bool approximate);
    long averageMs() const { return lastAverage; }

  private:
    // The last answers' waits, oldest first (`count` of them).
    long waits[window] = {};
    int count          = 0;
    long lastAverage   = 0;
    bool offeredPrecompute  = false;
    bool offeredApproximate = false;
};

} // namespace rwkv_speed
