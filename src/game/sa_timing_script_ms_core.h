// [sa] The milliseconds a frame loses when the game cuts its step to whole ones (sa_timing_script_ms.cpp), free of the runtime: tests/engine_tick
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gtasa::timing
{
    class LostMs
    {
    public:
        // frame: the game's frame counter (several calls in one frame get one answer); exact: the frame's milliseconds; counted: what the
        // game makes of them. Returns the whole milliseconds to add in this frame, so that the sum follows the exact one.
        int32_t owed(uint32_t frame, double exact, int32_t counted)
        {
            if (m_started && frame == m_frame)
                return m_now;
            m_started = true;
            m_frame = frame;
            m_rest += exact - counted;
            m_now = static_cast<int32_t>(std::floor(m_rest + 1e-3)); // 1e-3: a step of 0.1 is a hair below 2 ms
            m_rest = std::clamp(m_rest - m_now, -1.0, 1.0);
            return m_now;
        }
        void clear() { *this = LostMs{}; }

        // What a counter of the game that went from `before` to `after` in this frame gets of `owed`: its own share when it moved by the
        // frame's `counted` milliseconds or a part of them (a wreck burns at a fifth), nothing when it was set, reset or at rest.
        static double share(double before, double after, int32_t counted, int32_t owed)
        {
            const double moved = after - before;
            return counted <= 0 || std::fabs(moved) > counted + 0.01 ? 0.0 : owed * moved / counted;
        }

        // The same for a counter of whole numbers that moves by `times` the counted milliseconds. A counter on its way down is left at 1: the
        // game itself ends it, with all that belongs to that. `edge`: the game acts once, when it counts past it: not stepped over here (0: none)
        static int32_t wholeShare(int32_t before, int32_t after, int32_t counted, int32_t owed, int32_t times = 1, int32_t edge = 0)
        {
            const int64_t moved = int64_t(after) - before, whole = int64_t(counted) * times;
            if (counted <= 0 || times <= 0 || (moved != whole && moved != -whole))
                return 0;
            const int32_t add = owed * times;
            if (moved < 0)
                return after > 0 ? -std::min(add, after - 1) : 0;
            return edge && after < edge && after + add >= edge ? 0 : add;
        }

        // The same for a counter that moves by a part of the time, cut to whole numbers again: `parts` are the shares it can take, `exact` the
        // frame's milliseconds. This object carries what is lost. `evenNone`: the game also counted when nothing was left after the cut
        int32_t partOwed(uint32_t frame, int32_t before, int32_t after, int32_t counted, double exact, const double *parts, int n, bool evenNone = false)
        {
            const int64_t moved = int64_t(after) - before;
            if (moved > 0 || (evenNone && moved == 0))
                for (int i = 0; i < n; ++i)
                    if (parts[i] > 0.0 && moved == static_cast<int64_t>(counted * parts[i] + 1e-6))
                        return owed(frame, exact * parts[i], static_cast<int32_t>(moved));
            return 0;
        }

    private:
        double m_rest = 0.0;
        uint32_t m_frame = 0;
        int32_t m_now = 0;
        bool m_started = false;
    };
}
