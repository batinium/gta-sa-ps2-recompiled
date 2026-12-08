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
}
