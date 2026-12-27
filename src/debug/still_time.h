// [shared] How long a counter (the game's frames) stood still, for the freeze watch: time that does not count starts it again at 0
// (a new frame, the window away, paused on purpose), and time in which nobody asked is left out (a computer that slept, a phone
// that stopped the app's threads). Standard library only: tests/still_time/still_time_check.cpp.
#pragma once

#include <cstdint>

namespace sa_debug
{
    struct StillTime
    {
        static constexpr double kAsleep = 3.0; // asked about once a second or more often: a longer gap was sleep

        // `now` in seconds, always rising. Returns the seconds the counter has stood still.
        double step(uint64_t counter, bool doesNotCount, double now)
        {
            if (!m_started || counter != m_counter || doesNotCount)
                m_since = now;
            else if (now - m_asked > kAsleep)
                m_since += now - m_asked;
            m_started = true;
            m_counter = counter;
            m_asked = now;
            return now - m_since;
        }

    private:
        bool m_started = false;
        uint64_t m_counter = 0;
        double m_since = 0.0, m_asked = 0.0;
    };
}
