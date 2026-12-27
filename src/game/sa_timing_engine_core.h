// [sa] The 30-a-second step of the vehicle engine sounds (sa_timing_engine.cpp), free of the runtime: tests/engine_tick
#pragma once
#include <algorithm>
#include <cstdint>

namespace gtasa::timing
{
    // How much of the PS2's 30 fps frame a frame of `step` is (ms_fTimeStep, 1 = 20 ms); 1 at that step and above: nothing to correct
    inline float ps2FramePart(float step)
    {
        constexpr float kRefStep = 50.0f / 30.0f;
        return !(step > 0.0f) || step >= kRefStep * 0.999f ? 1.0f : step / kRefStep;
    }

    // Says in which game frames a thing that the PS2 does once per (30 fps) frame is due, from the game time of each frame
    class Ps2FrameTick
    {
    public:
        // frame: the game's frame counter (several calls in one frame get one answer); fraction: how much of a PS2 frame
        // this game frame is (1 at 30 fps or slower: due in every frame, as on the PS2)
        bool due(uint32_t frame, double fraction)
        {
            if (m_started && frame == m_frame)
                return m_due;
            m_acc = m_started ? m_acc + fraction : 1.0;
            m_started = true;
            m_frame = frame;
            m_due = m_acc >= 0.999;
            if (m_due)
                m_acc = std::clamp(m_acc - 1.0, 0.0, 0.999);
            return m_due;
        }

    private:
        double m_acc = 0.0;
        uint32_t m_frame = 0;
        bool m_started = false, m_due = true;
    };
}
