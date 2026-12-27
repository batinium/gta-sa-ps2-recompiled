// [core] Adaptive frame pacing from measured thread and presentation times.
// Supply positive rates in descending order. The host chooses the cap and
// the supported rates and resets the history when that list changes.
//
// Two reasons to step down to a lower, steady rate:
// - busy: the game thread itself no longer fits the period. Judged on the last 24 frames, as it says what the next ones do;
// - whole: the game thread fits, but whole frames are late (the render worker, the GS stage, the GPU). Busy time can't say
//   when that has passed, so this one is slow to act: kWholeWin frames, all of them since the last change (a phone's GPU
//   clocks down at the lower rate and is late for a moment after every step up). And where the next level is far below (60 to
//   30 on a 60 Hz screen) most of them must be late, and nearer to it than to this level: a game at 52 fps was held at 30.
#pragma once

#include <algorithm>

namespace core::timing
{
    class EvenPace
    {
    public:
        static constexpr int kWin = 128, kBusyWin = 24, kWholeWin = 120;

        void reset() { *this = EvenPace(); }
        int level() const { return m_level; }
        double busyP80() const { return percentile(m_busy, kBusyWin, 0.80); }
        double wholeP80() const { return percentile(m_whole, kWholeWin, 0.80); }

        static bool farBelow(double period, double nextPeriod) { return nextPeriod > 1.5 * period; }

        // How late whole frames may be (ms: the slowest fifth's, or half of them when the next level is far below) before this level is given up for the next
        static double wholeLimit(double period, double nextPeriod)
        {
            return std::max(1.15 * period, std::min(0.5 * (period + nextPeriod), 1.5 * period));
        }

        // One frame; levels: the rates from the cap down. True when the level changed.
        bool frame(const double *levels, int count, float wholeMs, float busyMs)
        {
            if (!levels || count <= 0)
                return false;
            m_level = std::min(m_level, count - 1);
            m_busy[m_head] = busyMs;
            m_whole[m_head] = wholeMs;
            m_head = (m_head + 1) % kWin;
            m_filled = std::min(m_filled + 1, kWin);
            ++m_sinceChange;
            if (m_filled < kBusyWin || m_sinceChange < kBusyWin)
                return false;
            const auto period = [&](int l) { return 1000.0 / levels[l]; };
            const int before = m_level;
            const bool lower = m_level + 1 < count;
            const bool far = lower && farBelow(period(m_level), period(m_level + 1));
            const double p80 = busyP80(), late = percentile(m_whole, kWholeWin, far ? 0.50 : 0.80);
            const bool byBusy = p80 > 0.95 * period(m_level);
            const bool byWhole = lower && m_filled >= kWholeWin && m_sinceChange >= kWholeWin &&
                                 late > wholeLimit(period(m_level), period(m_level + 1));
            if ((byBusy || byWhole) && lower)
            {
                // the highest level they fit
                const double need = std::max(p80 / 0.95, byWhole ? late / 1.15 : 0.0);
                int l = m_level + 1;
                while (l + 1 < count && need > period(l))
                    ++l;
                m_level = l;
                if (!byBusy) // the way back up waits 8 s after such a step (doubling while it repeats, 60 s at most)
                    m_upWait = std::min(std::max(m_upWait * 2, static_cast<int>(levels[l] * 8.0)), static_cast<int>(levels[l] * 60.0));
            }
            // up: the last 2 s (at least 90 frames) all but 5% within 80% of the next level's period
            else if (m_level > 0 && m_sinceChange >= std::max({90, static_cast<int>(levels[m_level] * 2.0), m_upWait}) &&
                     percentile(m_busy, kWin, 0.95) < 0.80 * period(m_level - 1))
            {
                --m_level;
                m_upWait /= 2;
            }
            if (m_level == before)
                return false;
            m_sinceChange = 0;
            return true;
        }

    private:
        double percentile(const float *src, int n, double q) const
        {
            n = std::min(n, m_filled);
            if (n <= 0)
                return 0.0;
            float v[kWin];
            for (int i = 0; i < n; ++i)
                v[i] = src[(m_head + kWin - 1 - i) % kWin];
            const int k = std::min(n - 1, static_cast<int>(q * (n - 1) + 0.5));
            std::nth_element(v, v + k, v + n);
            return static_cast<double>(v[k]);
        }

        float m_busy[kWin] = {}, m_whole[kWin] = {};
        int m_head = 0, m_filled = 0, m_sinceChange = 0, m_level = 0;
        int m_upWait = 0; // frames before a step up may follow a step down for the whole frame
    };
}
