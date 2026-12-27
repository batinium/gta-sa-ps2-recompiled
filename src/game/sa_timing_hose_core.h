// [sa] When the water of a hose takes its next point (sa_timing_hose.cpp), without the game: tests/engine_tick/check.cpp.
#pragma once

#include "game/sa_timing_engine_core.h"

#include <cstdint>

namespace gtasa::timing
{
    // CWaterCannon::Update_OncePerFrame(this, cannon) goes on to the next of the hose's 32 points in every frame and pushes people in the frames
    // whose number plus `cannon` is a multiple of 4. Here both go by PS2 frames.
    class HoseClock
    {
    public:
        struct Frame
        {
            bool next = true;    // on to the next point
            uint32_t cannon = 0; // the function's second argument: with this one it pushes when a push is due, and not in the frames between
        };

        Frame frame(uint32_t counter, uint32_t cannon, float step)
        {
            if (counter != m_counter || !m_started)
            {
                m_due = m_tick.due(counter, ps2FramePart(step));
                m_ticks += m_due ? 1u : 0u;
                m_counter = counter;
                m_started = true;
            }
            return {m_due, m_due ? m_ticks + cannon - counter : 1u - counter};
        }

    private:
        Ps2FrameTick m_tick;
        uint32_t m_counter = 0, m_ticks = 0;
        bool m_due = true, m_started = false;
    };
}
