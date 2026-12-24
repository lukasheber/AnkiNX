// Host test for borealis' background task queue (brls::async), as patched by
// app/patches/borealis/0003-async-wake-on-task.patch and
// 0017-room-for-async-tasks.patch:
//  - a queued task starts at once, not after the loop's old 500 ms nap;
//  - tasks run in the order they were queued, one at a time;
//  - a task that throws doesn't stop the loop (or end the app);
//  - tasks have room for a formula, whatever the system gives a thread.
// The reviewer answers a card with one task and loads the next with another,
// so each task's wait was added to every card.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <pthread.h>
#include <stdexcept>
#include <vector>

#include <borealis/core/thread.hpp>

using Clock = std::chrono::steady_clock;

namespace
{

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        failures++;
}

// Wait until `done` is true, up to `limit`; true if it was in time.
bool waitFor(std::mutex& m, std::condition_variable& cv, const bool& done, std::chrono::milliseconds limit)
{
    std::unique_lock<std::mutex> l(m);
    return cv.wait_for(l, limit, [&] { return done; });
}

double msSince(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

} // namespace

int main()
{
    // Threads get 128 KB of stack unless told otherwise, as on the Switch.
    pthread_attr_t standard;
    pthread_attr_init(&standard);
    pthread_attr_setstacksize(&standard, 128 << 10);
    check(pthread_setattr_default_np(&standard) == 0, "threads start with the Switch's stack");
    pthread_attr_destroy(&standard);

    brls::Threading::start();
    std::mutex m;
    std::condition_variable cv;

    // 1. Latency: each task, queued while the loop is idle, starts within 50 ms
    // (it waited 0-500 ms before). The worst of 20, with idle gaps between.
    double worst = 0;
    for (int i = 0; i < 20; i++)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(i % 4 == 0 ? 120 : 15));
        bool ran        = false;
        auto queued     = Clock::now();
        double startedMs = -1;
        brls::async([&] {
            std::lock_guard<std::mutex> l(m);
            startedMs = msSince(queued);
            ran       = true;
            cv.notify_all();
        });
        if (!waitFor(m, cv, ran, std::chrono::seconds(2)))
        {
            check(false, "a queued task runs");
            break;
        }
        worst = std::max(worst, startedMs);
    }
    std::printf("     worst wait before a task started: %.1f ms\n", worst);
    check(worst < 50, "a queued task starts within 50 ms");

    // 2. Two tasks in a row, as answering a card and loading the next: both
    // done well within the old 500 ms (up to 1 s for the pair).
    {
        bool done   = false;
        auto queued = Clock::now();
        brls::async([&] {
            brls::async([&] {
                std::lock_guard<std::mutex> l(m);
                done = true;
                cv.notify_all();
            });
        });
        bool inTime = waitFor(m, cv, done, std::chrono::seconds(2));
        std::printf("     a task queued by a task finished after %.1f ms\n", msSince(queued));
        check(inTime && msSince(queued) < 100, "a task queued from a task runs straight after");
    }

    // 3. Order: tasks run one at a time, in the order they were queued.
    {
        std::vector<int> order;
        bool done = false;
        for (int i = 0; i < 100; i++)
            brls::async([&, i] {
                std::lock_guard<std::mutex> l(m);
                order.push_back(i);
                if (i == 99)
                {
                    done = true;
                    cv.notify_all();
                }
            });
        waitFor(m, cv, done, std::chrono::seconds(5));
        bool inOrder = order.size() == 100;
        for (int i = 0; inOrder && i < 100; i++)
            inOrder = order[i] == i;
        check(inOrder, "100 tasks run in the order queued");
    }

    // 4. A task that throws (a std::exception, or anything else) is logged and
    // the loop carries on with the next one.
    {
        bool after = false;
        brls::async([] { throw std::runtime_error("a task failed"); });
        brls::async([] { throw 42; });
        brls::async([&] {
            std::lock_guard<std::mutex> l(m);
            after = true;
            cv.notify_all();
        });
        check(waitFor(m, cv, after, std::chrono::seconds(2)), "tasks after one that throws still run");
    }

    // 5. Room: a formula takes over 100 KB of stack, one nested 16 deep 200 KB.
    {
        bool done   = false;
        size_t room = 0;
        brls::async([&] {
            pthread_attr_t mine;
            pthread_getattr_np(pthread_self(), &mine);
            pthread_attr_getstacksize(&mine, &room);
            pthread_attr_destroy(&mine);
            std::lock_guard<std::mutex> l(m);
            done = true;
            cv.notify_all();
        });
        waitFor(m, cv, done, std::chrono::seconds(2));
        std::printf("     a task has %zu KB of stack\n", room >> 10);
        check(room >= 1 << 20, "tasks have a megabyte of stack or more");
    }

    // 6. stop() wakes the idle loop and returns promptly.
    {
        auto t0 = Clock::now();
        brls::Threading::stop();
        std::printf("     stop() took %.1f ms\n", msSince(t0));
        check(msSince(t0) < 100, "stop() returns promptly when the loop is idle");
    }

    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
