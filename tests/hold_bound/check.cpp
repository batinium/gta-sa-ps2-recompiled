// The bound on held-back checkpoints (runtime/ps2_hold_bound.h) with a made-up clock: a call that waits is cut, healthy ones never are.
#include "runtime/ps2_hold_bound.h"

#include <cstdio>

using namespace std::chrono_literals;

namespace
{
    int g_failed = 0;
    void check(bool ok, const char *what)
    {
        std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
        g_failed += !ok;
    }

    struct Run
    {
        HoldBound bound;
        HoldBound::Time now{};
        int cuts = 0;
        // `n` refusals at one stack pointer, `each` apart; the time of the first cut from the start, or 0
        std::chrono::nanoseconds hold(uint32_t sp, int n, std::chrono::nanoseconds each, std::chrono::milliseconds limit = 3000ms)
        {
            const auto start = now;
            for (int i = 0; i < n; ++i)
            {
                now += each;
                if (bound.refuse(sp, limit, [&] { return now; }))
                {
                    ++cuts;
                    return now - start;
                }
            }
            return 0ns;
        }
    };
}

int main()
{
    {
        Run r;
        const auto after = r.hold(0x1000, 100000000, 1us);
        check(r.cuts == 1 && after >= 3s && after < 3100ms, "a waiting loop is cut after three seconds");
        check(r.hold(0x1000, 100, 1us) == 0ns, "and the count starts again");
    }
    {
        Run r;
        const auto after = r.hold(0x1000, 100000, 1ms);
        check(r.cuts == 1 && after < 6s, "a waiting loop that comes by once a millisecond is cut within six seconds");
    }
    {
        Run r; // the second drawing thread is busy: between the holds checkpoints are put off, and each of them ends the count
        for (int i = 0; i < 100000; ++i)
        {
            r.hold(0x1000, 20, 50us);
            r.bound.ended();
        }
        check(r.cuts == 0, "100,000 short holds, 100 s in all, with a checkpoint put off between them");
    }
    {
        Run r;
        for (int i = 0; i < 100000; ++i)
            r.hold(0x1000 + 0x10u * (i % 3), 20, 50us);
        check(r.cuts == 0, "short holds of different calls, one after the other with no checkpoint between them");
    }
    {
        Run r;
        r.hold(0x1000, 4000, 100ms);
        check(r.cuts == 0, "400 s on a computer that hardly runs the game: too few refusals");
    }
    {
        Run r;
        r.hold(0x1000, 100, 1us);
        r.now += 8h;
        r.hold(0x1000, 100, 1us);
        check(r.cuts == 0, "a computer that slept in the middle of a call");
    }
    {
        Run r;
        r.hold(0x1000, 10000000, 1us, 0ms);
        check(r.cuts == 0, "bound 0: never");
    }
    return g_failed ? 1 : 0;
}
