// [core] Translate host samples to elapsed simulation time on the game thread.
// The adapter owns the guest timer, the wait and the conversion to game units.
#pragma once

#include <algorithm>
#include <cstdint>

namespace core::timing
{
    class SimulationClock
    {
    public:
        // A long interruption advances at most one bounded step. The first
        // sample has no previous host timestamp, so seed it from the cap or
        // the game's nominal rate when uncapped. A zero host timestamp is valid.
        explicit SimulationClock(unsigned nominalHz = 60, uint64_t maximumNs = 50000000)
            : m_nominalHz(std::max(1u, nominalHz)), m_maximumNs(maximumNs) {}

        bool started() const { return m_started; }

        // Give a pause and its end the current timestamp. No paused time is
        // charged to the next update, even if the host sent no ticks meanwhile.
        void rebase(uint64_t nowNs)
        {
            m_previousNs = nowNs;
            m_started = true;
        }

        uint64_t sampleNs(uint64_t nowNs, int capHz, unsigned slowDivisor = 1)
        {
            const uint64_t elapsed = m_started ? (nowNs >= m_previousNs ? nowNs - m_previousNs : 0)
                                               : 1000000000u / (capHz > 0 ? unsigned(capHz) : m_nominalHz);
            rebase(nowNs);
            return slowDivisor ? std::min(elapsed, m_maximumNs) / slowDivisor : 0;
        }

    private:
        unsigned m_nominalHz;
        uint64_t m_maximumNs;
        uint64_t m_previousNs = 0;
        bool m_started = false;
    };
}
