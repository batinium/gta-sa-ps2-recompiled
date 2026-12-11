// [sa] Frame generation pacing (docs/UPSCALING.md "MetalFX frame generation"): when the generated picture and the real one of a
// frame are shown, the real frame rate seen from the display, the real / shown rates for the FPS counter, and the sleep that
// holds the real frames to a limit (the frame cap divided by the multiplier). Plain C++ on seconds so a headless test can check
// it (tests/framegen_pace, tools/framegen_pace_check.py); the Metal device (rhi/metal/rhi_metal.mm) feeds it CACurrentMediaTime.
#pragma once

#include <algorithm>
#include <cstdint>

namespace rhi::fgpace
{
    // One real frame in, the display times of the pictures out. The generated picture (between the previous real frame and this
    // one) goes first, the real one half a real interval later: the generated frame appears when this frame is ready, the real
    // frame after it. Times are in the clock's seconds (CACurrentMediaTime for presentDrawable:atTime:).
    struct Plan
    {
        bool generate = false;  // false: no picture between (first frame, after a pause, a cut): only the real one, at `realAt`
        double generatedAt = 0.0;
        double realAt = 0.0;
        double interval = 0.0;  // the smoothed real frame interval used
    };

    class Pacer
    {
    public:
        static constexpr double kMaxGap = 0.25;      // a longer gap between real frames is a pause: nothing interpolated across it
        static constexpr double kMinInterval = 0.002;
        static constexpr double kMaxInterval = 0.100;

        // `now`: when this real frame was ready to be shown. `cut`: the frame follows a scene cut (no picture between).
        Plan plan(double now, bool cut = false)
        {
            Plan p;
            p.realAt = now;
            const double dt = now - m_last;
            const bool gap = !m_have || dt <= 0.0 || dt > kMaxGap;
            if (gap || cut)
            {
                m_have = true;
                m_last = now;
                m_shown = now;
                if (gap)
                    m_interval = 0.0; // the rate is learned again
                p.interval = m_interval;
                return p;
            }
            // the smoothed interval (a real frame to the next): 4 / 5 of the old, 1 / 5 of the new, within sane bounds
            m_interval = m_interval > 0.0 ? m_interval * 0.8 + dt * 0.2 : dt;
            m_interval = std::clamp(m_interval, kMinInterval, kMaxInterval);
            const double half = m_interval * 0.5;
            // the schedule: the generated picture half an interval after the last real one was shown (when the producer keeps
            // its rate that is `now`), never earlier than now, never more than half an interval later than now
            p.generate = true;
            p.generatedAt = std::clamp(m_shown + half, now, now + half);
            p.realAt = p.generatedAt + half;
            p.interval = m_interval;
            m_last = now;
            m_shown = p.realAt;
            return p;
        }

        void reset() { *this = Pacer{}; }
        double interval() const { return m_interval; }

    private:
        bool m_have = false;
        double m_last = 0.0;     // when the previous real frame was ready
        double m_shown = 0.0;    // when the previous real frame was (to be) shown
        double m_interval = 0.0; // smoothed real frame interval
    };

    // Events per second over the last full second (the FPS counter's real and shown rates).
    class RateWindow
    {
    public:
        void note(double now, int n = 1)
        {
            if (m_start <= 0.0)
                m_start = now;
            if (now - m_start >= 1.0)
            {
                m_rate = static_cast<double>(m_count) / (now - m_start);
                m_start = now;
                m_count = 0;
            }
            m_count += n;
        }
        double rate() const { return m_rate; }
        void reset() { *this = RateWindow{}; }

    private:
        double m_start = 0.0;
        int m_count = 0;
        double m_rate = 0.0;
    };

    // Holds the real frames to a limit (the frame cap divided by the multiplier): a deadline clock, so the period is the limit and
    // not the limit plus the time the frame's work took. wait(now, limitUs) is called when a real frame is done (at the end of its
    // present) and returns the seconds to sleep before the next one may start; 0: no limit, or already late. After a long delay
    // (more than two limits behind) the schedule starts again from now.
    class LimitClock
    {
    public:
        double wait(double now, uint32_t limitUs)
        {
            if (!limitUs)
            {
                m_next = 0.0;
                return 0.0;
            }
            const double limit = static_cast<double>(limitUs) * 1e-6;
            double sleep = 0.0;
            if (m_next <= 0.0 || now - m_next > 2.0 * limit)
                m_next = now;
            else if (now < m_next)
                sleep = std::min(m_next - now, 0.5);
            m_next += limit;
            return sleep;
        }
        void reset() { m_next = 0.0; }

    private:
        double m_next = 0.0; // when the frame just finished may be released
    };

    // [sa] The Reflex / limiter interval (microseconds) for the REAL frames, from the game's frame cap. `cap`: fps (>= 2), 0 Unlimited,
    // 1 Match display (`displayHz` x `matchFactor` is then the SHOWN rate, split over the multiplier). `multiplier` 0 / 1: no generation.
    // capIsReal (default; SA_FG_CAP_REAL=0 = the old reading): a numeric cap counts the game's own frames, so 60 with 2x is 60 real
    // (120 shown); the old reading counted shown frames (60 with 2x = 30 real, 3x = 20, 4x = 15). Unlimited: 0 (no limit).
    inline uint32_t realLimitUs(int cap, double displayHz, int multiplier, bool capIsReal, double matchFactor = 0.97)
    {
        const int m = std::max(multiplier, 1);
        double real = 0.0;
        if (cap > 1)
            real = capIsReal ? static_cast<double>(cap) : static_cast<double>(cap) / m;
        else if (cap == 1 && displayHz > 1.0)
            real = displayHz * matchFactor / m;
        return real > 1.0 ? static_cast<uint32_t>(1e6 / real) : 0u;
    }
    // ---- [sa] AAA frame generation policy (docs/UPSCALING.md "Frame generation, the way shipping games do it") -------------------
    // Plain arithmetic, so the headless check (tests/framegen_pace) covers it; sa_upscale.cpp and the Vulkan device feed it.

    // [sa] Output limiter: the generator must never present above what the display shows. The limit is on the SHOWN rate and comes
    // back as the interval of the REAL frames (shown / multiplier) in microseconds (Reflex's frameLimitUs), 0 = no limit.
    //  - a VRR (G-Sync / FreeSync) display: refresh minus kVrrMarginFps (the frame rate stays inside the VRR window, as games do);
    //  - a fixed refresh with tearing allowed (the Vulkan DLSS-G path presents immediate): left alone, nothing to hold;
    //  - a fixed refresh without tearing (V-sync): the refresh itself;
    //  - a refresh below `trustedHz` is not trusted (a Dynamic Refresh Rate panel reads 60 while it idles at 240): no limit.
    constexpr double kVrrMarginFps = 3.0;
    constexpr double kTrustedHz = 100.0;
    inline uint32_t outputLimitUs(double displayHz, bool vrr, bool tearingAllowed, int multiplier, bool enabled = true,
                                  double trustedHz = kTrustedHz)
    {
        const int m = std::max(multiplier, 1);
        if (!enabled || m < 2 || displayHz < trustedHz)
            return 0u;
        double shown = 0.0;
        if (vrr)
            shown = displayHz - kVrrMarginFps;
        else if (!tearingAllowed)
            shown = displayHz;
        else
            return 0u;
        const double real = shown / m;
        return real > 1.0 ? static_cast<uint32_t>(1e6 / real) : 0u;
    }

    // The stricter of two limits (intervals in microseconds; 0 = none; the larger interval is the lower rate).
    inline uint32_t strictestLimitUs(uint32_t a, uint32_t b)
    {
        if (!a)
            return b;
        if (!b)
            return a;
        return std::max(a, b);
    }

    // [sa] Base frame rate guard: frame generation on a low real rate gives lag and artifacts, so it is held off below `minFps` real
    // frames per second (2 s below) and comes back above reenableFps (3 s above): hysteresis, no flapping at the edge. `measuring`
    // false (a loading screen, a movie, the window not focused): the timers restart and the state is kept. minFps 0: the guard is off.
    class BaseGuard
    {
    public:
        static constexpr double kOffAfter = 2.0;
        static constexpr double kOnAfter = 3.0;
        static double reenableFps(int minFps) { return std::max(minFps * 1.25, minFps + 5.0); }

        // returns true while frame generation must stay off
        bool update(double now, double realFps, int minFps, bool measuring)
        {
            if (minFps <= 0)
            {
                reset();
                return false;
            }
            if (!measuring || realFps <= 0.0)
            {
                m_below = m_above = -1.0;
                return m_off;
            }
            if (!m_off)
            {
                if (realFps < minFps)
                {
                    if (m_below < 0.0)
                        m_below = now;
                    if (now - m_below >= kOffAfter)
                    {
                        m_off = true;
                        m_below = m_above = -1.0;
                    }
                }
                else
                    m_below = -1.0;
            }
            else
            {
                if (realFps >= reenableFps(minFps))
                {
                    if (m_above < 0.0)
                        m_above = now;
                    if (now - m_above >= kOnAfter)
                    {
                        m_off = false;
                        m_below = m_above = -1.0;
                    }
                }
                else
                    m_above = -1.0;
            }
            return m_off;
        }
        bool suppressed() const { return m_off; }
        void reset() { *this = BaseGuard{}; }

    private:
        bool m_off = false;
        double m_below = -1.0, m_above = -1.0;
    };

    // [sa] Reflex is its own setting (0 Off, 1 On, 2 On + Boost), independent of frame generation; frame generation forces at least On
    // (DLSS-G needs Reflex); without the Reflex plugin the mode is 0.
    inline int reflexModeFor(int setting, bool frameGenOn, bool available)
    {
        if (!available)
            return 0;
        const int m = std::clamp(setting, 0, 2);
        return frameGenOn ? std::max(m, 1) : m;
    }

    // [sa] The queue the swapchain and the frames in flight add (no frame generation): "Low latency" takes the minimum that keeps
    // full speed: one frame in flight and, with FIFO (V-sync On), two swapchain images instead of three (a mailbox needs three).
    // Frame generation keeps the normal queue (Streamline owns the swapchain buffers then).
    struct QueuePlan
    {
        uint32_t framesInFlight = 2;
        uint32_t images = 3;
    };
    inline QueuePlan queuePlan(bool lowLatency, bool fifo, bool frameGenActive, uint32_t minImages, uint32_t maxImages = 0u)
    {
        QueuePlan q;
        if (lowLatency && !frameGenActive)
        {
            q.framesInFlight = 1;
            q.images = std::max(minImages, fifo ? 2u : 3u);
        }
        else
            q.images = std::max(minImages, 3u);
        if (maxImages)
            q.images = std::min(q.images, maxImages);
        return q;
    }
}
