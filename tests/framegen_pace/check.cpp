// The frame generation pacing (src/rhi/framegen_pace.h): where the generated and the real picture of each real frame go in
// time, the rate counters and the limit's wait. Plain C++, no GPU. Run by tools/framegen_pace_check.py.
#include "rhi/framegen_pace.h"

#include <cmath>
#include <cstdio>
#include <vector>

static int g_checks = 0, g_failures = 0;
static void check(bool ok, const char *what)
{
    ++g_checks;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++g_failures;
}

int main()
{
    using namespace rhi::fgpace;
    // steady 60 real fps: the first frame has nothing between, then generated at the frame's time and real half a frame later
    {
        Pacer p;
        const double dt = 1.0 / 60.0;
        Plan a = p.plan(1.0);
        check(!a.generate && a.realAt == 1.0, "first frame: only the real one, now");
        std::vector<double> shown;
        double now = 1.0;
        Plan last;
        for (int i = 0; i < 120; ++i)
        {
            now += dt;
            last = p.plan(now);
            if (i >= 2)
            {
                shown.push_back(last.generatedAt);
                shown.push_back(last.realAt);
            }
        }
        check(last.generate, "steady: a picture is generated");
        check(std::fabs(last.generatedAt - now) < 1e-3, "steady: the generated picture is shown when the frame is ready");
        check(std::fabs(last.realAt - (now + dt * 0.5)) < 1e-3, "steady: the real picture half a real interval later");
        double worst = 0.0;
        for (size_t i = 1; i < shown.size(); ++i)
            worst = std::fmax(worst, std::fabs((shown[i] - shown[i - 1]) - dt * 0.5));
        check(worst < 1e-3, "steady: shown pictures evenly spaced at 120 per second");
        bool ordered = true;
        for (size_t i = 1; i < shown.size(); ++i)
            ordered = ordered && shown[i] > shown[i - 1];
        check(ordered, "steady: the shown times only go forward");
    }
    // a jittery producer (+-3 ms around 16.7 ms): the shown spacing stays within half an interval +- 4 ms and never reorders
    {
        Pacer p;
        double now = 0.0;
        double prevShown = -1.0;
        bool ordered = true;
        double minGap = 1e9, maxGap = 0.0;
        for (int i = 0; i < 300; ++i)
        {
            now += 1.0 / 60.0 + (i % 3 == 0 ? 0.003 : i % 3 == 1 ? -0.003 : 0.0);
            const Plan pl = p.plan(now);
            for (double t : {pl.generatedAt, pl.realAt})
            {
                if (pl.generate || t == pl.realAt)
                {
                    if (prevShown >= 0.0)
                    {
                        ordered = ordered && t >= prevShown;
                        if (i > 10 && t > prevShown)
                            minGap = std::fmin(minGap, t - prevShown), maxGap = std::fmax(maxGap, t - prevShown);
                    }
                    prevShown = t;
                }
            }
        }
        check(ordered, "jitter: never shown out of order");
        check(maxGap < 0.0167, "jitter: no gap between shown pictures beyond one real interval");
        std::printf("     jitter: shown gaps %.2f .. %.2f ms\n", minGap * 1000.0, maxGap * 1000.0);
    }
    // a pause (a loading screen: > 0.25 s) and a cut: nothing is made between, the real one at once, the rate learned again
    {
        Pacer p;
        double now = 0.0;
        for (int i = 0; i < 10; ++i)
            p.plan(now += 0.02);
        const Plan pause = p.plan(now += 1.0);
        check(!pause.generate && pause.realAt == now, "a pause: no generated picture, the real one at once");
        const Plan after = p.plan(now += 0.02);
        check(after.generate && std::fabs(after.interval - 0.02) < 1e-9, "after a pause the interval is learned from the first gap");
        const Plan cut = p.plan(now += 0.02, true);
        check(!cut.generate, "a scene cut: no generated picture");
        const Plan next = p.plan(now += 0.02);
        check(next.generate, "the frame after a cut is interpolated again");
    }
    // the interval is clamped: a 1 ms producer is paced as 2 ms, a 200 ms one as 100 ms
    {
        Pacer p;
        double now = 0.0;
        Plan pl;
        for (int i = 0; i < 20; ++i)
            pl = p.plan(now += 0.001);
        check(std::fabs(pl.interval - Pacer::kMinInterval) < 1e-9, "interval clamped from below");
        Pacer q;
        now = 0.0;
        for (int i = 0; i < 6; ++i)
            pl = q.plan(now += 0.2);
        check(std::fabs(pl.interval - Pacer::kMaxInterval) < 1e-9, "interval clamped from above");
    }
    // a slow frame: late real frame, the generated picture is not shown in the past of the previous real one
    {
        Pacer p;
        double now = 0.0;
        for (int i = 0; i < 30; ++i)
            p.plan(now += 1.0 / 60.0);
        const Plan prev = p.plan(now += 1.0 / 60.0);
        const Plan slow = p.plan(now += 0.060);
        check(slow.generatedAt >= prev.realAt && slow.generatedAt >= now - 1e-12, "a slow frame: generated after the previous real, not before now");
        check(slow.realAt - slow.generatedAt > 0.0 && slow.realAt - now < 0.06, "a slow frame: the real one soon after");
    }
    // the rate window: 60 events over a second reads 60
    {
        RateWindow w;
        for (int i = 0; i <= 180; ++i)
            w.note(1.0 + i / 60.0);
        check(std::fabs(w.rate() - 60.0) < 1.5, "rate window: 60 per second read as 60");
    }
    // the limit: the period is the limit, not the limit plus the work; a late frame is not waited for; a long stall starts again
    {
        LimitClock c;
        check(c.wait(1.0, 0) == 0.0, "limit 0: no wait");
        double now = 10.0, worstDrift = 0.0, t0 = 0.0;
        c.wait(now, 33333); // the first frame sets the schedule
        t0 = now;
        for (int i = 1; i <= 100; ++i)
        {
            now += 0.012; // 12 ms of work a frame
            const double w = c.wait(now, 33333);
            now += w;
            worstDrift = std::fmax(worstDrift, std::fabs((now - t0) - i * 0.033333));
        }
        check(worstDrift < 0.002, "limit 33.3 ms, 12 ms of work: 100 frames end 3.33 s after the first (drift < 2 ms)");
        LimitClock late;
        late.wait(1.0, 33333);
        const double w = late.wait(1.2, 33333);
        check(w == 0.0, "a frame 200 ms late is not waited for");
        const double w2 = late.wait(1.2 + 0.01, 33333);
        check(w2 > 0.02 && w2 < 0.034, "and the schedule starts again from it (next release about 33 ms later)");
        LimitClock off;
        off.wait(1.0, 16667);
        check(off.wait(1.001, 0) == 0.0, "limit turned off: no wait");
    }
    // the frame cap's meaning with frame generation (realLimitUs)
    {
        using rhi::fgpace::realLimitUs;
        check(realLimitUs(60, 60.0, 2, true) == 16666, "cap 60, 2x, cap = real frames: 60 real (16.7 ms)");
        check(realLimitUs(60, 60.0, 3, true) == 16666 && realLimitUs(60, 60.0, 4, true) == 16666, "cap 60, 3x / 4x: still 60 real");
        check(realLimitUs(60, 60.0, 2, false) == 33333, "old reading (SA_FG_CAP_REAL=0): cap 60 with 2x = 30 real");
        check(realLimitUs(60, 60.0, 4, false) == 66666, "old reading: 4x = 15 real");
        check(realLimitUs(0, 240.0, 2, true) == 0 && realLimitUs(0, 240.0, 4, false) == 0, "Unlimited: no limit either way");
        check(realLimitUs(1, 240.0, 2, true) == static_cast<uint32_t>(1e6 / (240.0 * 0.97 / 2)), "Match display: the shown rate split over the multiplier");
        check(realLimitUs(1, 0.0, 2, true) == 0, "Match display without a refresh rate: no limit");
        check(realLimitUs(120, 240.0, 1, true) == 8333 && realLimitUs(120, 240.0, 0, true) == 8333, "no frame generation: the cap as it is");
    }
    // [sa] AAA policy: the output limiter (shown <= what the display shows), the real-frame cap, the base guard, Reflex, the queue
    {
        using namespace rhi::fgpace;
        check(outputLimitUs(240.0, false, true, 2) == 0, "fixed refresh, tearing allowed: no output limit");
        check(outputLimitUs(240.0, true, true, 2) == static_cast<uint32_t>(1e6 / ((240.0 - 3.0) / 2.0)), "VRR 240 Hz, 2x: shown 237, real 118.5");
        check(outputLimitUs(240.0, true, true, 4) == static_cast<uint32_t>(1e6 / ((240.0 - 3.0) / 4.0)), "VRR 240 Hz, 4x: real 59.25");
        check(outputLimitUs(240.0, false, false, 2) == 8333, "fixed refresh without tearing (V-sync): the refresh, real 120");
        check(outputLimitUs(60.0, true, true, 2) == 0, "a 60 Hz reading is not trusted (Dynamic Refresh Rate): no limit");
        check(outputLimitUs(240.0, true, true, 1) == 0 && outputLimitUs(240.0, true, true, 0) == 0, "no generation: no output limit");
        check(outputLimitUs(240.0, true, true, 2, false) == 0, "SA_FG_OUTPUT_LIMIT=0: off");
        const uint32_t capReal = realLimitUs(60, 240.0, 2, true); // 60 real
        const uint32_t out = outputLimitUs(240.0, true, true, 2); // 118.5 real
        check(strictestLimitUs(capReal, out) == capReal, "cap 60 real is stricter than the VRR limit (118.5 real)");
        const uint32_t cap240 = realLimitUs(240, 240.0, 2, true); // 240 real asked: the display only shows 237 / 2
        check(strictestLimitUs(cap240, out) == out, "cap 240 real with 2x on VRR: held to 118.5 real (237 shown)");
        check(strictestLimitUs(0, out) == out && strictestLimitUs(out, 0) == out && strictestLimitUs(0, 0) == 0, "Unlimited cap: the output limit alone");
        {
            BaseGuard g;
            double t = 0.0;
            bool off = false;
            for (int i = 0; i < 15; ++i)
                off = g.update(t += 0.1, 29.0, 30, true);
            check(!off, "guard: 1.5 s below 30 is not enough");
            for (int i = 0; i < 10; ++i)
                off = g.update(t += 0.1, 29.0, 30, true);
            check(off, "guard: 2.5 s below 30 turns frame generation off");
            for (int i = 0; i < 100; ++i)
                off = g.update(t += 0.1, 33.0, 30, true);
            check(off, "guard: 33 real (inside the hysteresis band 30 .. 37.5) stays off");
            for (int i = 0; i < 20; ++i)
                off = g.update(t += 0.1, 40.0, 30, true);
            check(off, "guard: 2 s above 37.5 is not enough to come back");
            for (int i = 0; i < 15; ++i)
                off = g.update(t += 0.1, 40.0, 30, true);
            check(!off, "guard: 3 s above 37.5 turns it back on");
            for (int i = 0; i < 10; ++i)
                off = g.update(t += 0.1, 25.0, 30, true);
            off = g.update(t += 0.1, 45.0, 30, true);
            for (int i = 0; i < 10; ++i)
                off = g.update(t += 0.1, 25.0, 30, true);
            check(!off, "guard: two 1 s dips with a recovery between do not trip it");
            BaseGuard h;
            t = 0.0;
            for (int i = 0; i < 15; ++i)
                h.update(t += 0.1, 5.0, 30, i < 10);
            check(!h.suppressed(), "guard: a loading screen at 5 fps does not count");
            BaseGuard z;
            for (int i = 0; i < 50; ++i)
                z.update(t += 0.1, 10.0, 0, true);
            check(!z.suppressed(), "guard: minimum 0 = guard off");
            check(BaseGuard::reenableFps(30) == 37.5 && BaseGuard::reenableFps(60) == 75.0 && BaseGuard::reenableFps(10) == 15.0, "guard: re-enable thresholds");
        }
        check(reflexModeFor(0, true, true) == 1, "Reflex: frame generation forces at least On");
        check(reflexModeFor(2, true, true) == 2 && reflexModeFor(0, false, true) == 0 && reflexModeFor(1, false, true) == 1, "Reflex: Off / On / Boost kept");
        check(reflexModeFor(2, true, false) == 0 && reflexModeFor(9, false, true) == 2, "Reflex: unavailable = 0, out of range clamped");
        const QueuePlan norm = queuePlan(false, true, false, 2, 8), low = queuePlan(true, true, false, 2, 8);
        check(norm.framesInFlight == 2 && norm.images == 3, "queue: normal = 2 frames in flight, 3 images");
        check(low.framesInFlight == 1 && low.images == 2, "queue: low latency + FIFO = 1 frame in flight, 2 images");
        check(queuePlan(true, false, false, 2).images == 3 && queuePlan(true, false, false, 2).framesInFlight == 1, "queue: low latency + mailbox keeps 3 images");
        check(queuePlan(true, true, true, 2).framesInFlight == 2, "queue: frame generation keeps the normal queue");
        check(queuePlan(true, true, false, 3).images == 3 && queuePlan(false, true, false, 2, 2).images == 2, "queue: the surface minimum and maximum win");
    }
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
