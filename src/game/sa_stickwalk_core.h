// [sa] STICKWALK: how far CJ is told to go for a push of the left stick (controls.foot_stick "Easier walking"). Plain C++ (no game):
// tests/pad_nav/pad_nav_check.cpp. The game's own way: each axis loses its first 42 of 128 steps, the rest is stretched, and the length of the
// two, over 60, is the walk (under 1) or the run (up to 2.1). So he walks only from 35 to 65 % of the way, on a diagonal from 50 to 75 %.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gtasa::stickwalk
{
    constexpr float kWalkFrom = 0.12f, kRunFrom = 0.70f, kFullAt = 0.94f; // shares of the stick's way
    constexpr float kUnit = 60.0f, kMostUnits = 127.0f;                    // the game's: its steps for "1", the most it reads

    // The share of the way -> the game's measure (under 1 walks).
    inline float pace(float way)
    {
        if (way < kWalkFrom)
            return 0.0f;
        const float walk = 0.1f + (way - kWalkFrom) / (kRunFrom - kWalkFrom) * 0.86f;
        if (way < kRunFrom)
            return walk;
        const float most = kMostUnits / kUnit;
        return std::min(most, 1.02f + (way - kRunFrom) / (kFullAt - kRunFrom) * (most - 1.02f));
    }

    struct Steps
    {
        int16_t x = 0, y = 0; // as the game holds a stick once its own dead zone is off
    };

    // The same share of the way gives the same pace in every direction, and the direction stays the stick's.
    // `sprint`: the sprint button is held. The game stops and starts again and again when it sprints under a third of a walk's pace.
    inline Steps shape(float x, float y, bool sprint = false)
    {
        const float way = std::hypot(x, y);
        const float to = pace(std::min(way, 1.0f));
        if (!(to > 0.0f))
            return {};
        const float k = (sprint ? std::max(to, 0.6f) : to) * kUnit / way;
        return {static_cast<int16_t>(std::lround(x * k)), static_cast<int16_t>(std::lround(y * k))};
    }

    // The touch stick stands still on the screen, so a thumb that comes down off its middle is a push at once. Until it has moved it counts as
    // a walk, for a moment at most: a thumb that rests far out means it.
    class SoftLanding
    {
    public:
        // The touch stick now -> the stick to use (nothing touched: 0, 0).
        void step(float &x, float &y, int64_t nowMs)
        {
            const float way = std::hypot(x, y);
            if (!(way > 0.0f))
            {
                m_down = false;
                return;
            }
            if (!m_down)
                m_down = true, m_free = false, m_x = x, m_y = y, m_ms = nowMs;
            m_free = m_free || std::hypot(x - m_x, y - m_y) > 0.15f || nowMs - m_ms >= 300;
            if (!m_free && way > kMost)
                x *= kMost / way, y *= kMost / way;
        }

    private:
        static constexpr float kMost = 0.6f;
        bool m_down = false, m_free = false;
        float m_x = 0.0f, m_y = 0.0f;
        int64_t m_ms = 0;
    };
}
