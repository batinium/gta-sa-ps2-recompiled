// [sa] BIKESTICK: the left stick on a bicycle. CJ stops pedalling when he leans forward more than 0.4 of the way (0x3DC190), which a stick pushed
// fully forward does: who steers by pushing the stick stands still, on the PS2 too. While he is pedalled along the ground the stick's way
// forward ends at half (a lean of 0.21). Plain C++ (no game): tests/pad_nav/pad_nav_check.cpp.
#pragma once

#include <algorithm>
#include <cstdint>

namespace gtasa::bikestick
{
    constexpr float kMost = 0.5f;      // half forward: as fast as with the stick at rest
    constexpr int64_t kTapMs = 400;    // between two taps he is still pedalling

    class Stick
    {
    public:
        // One pad poll. `ly`: the stick, forward is negative; `ground`: a bicycle with all wheels down; `pedal`: Cross; `other`: a button that
        // goes with leaning (brake: the stoppie; L1: the hop). Returns the stick for the game.
        float step(float ly, bool ground, bool pedal, bool other, int64_t ms)
        {
            if (pedal)
                m_pedalled = ms, m_ever = true;
            if (!ground || other || !m_ever || ms - m_pedalled > kTapMs)
                return ly;
            return std::max(ly, -kMost);
        }

    private:
        int64_t m_pedalled = 0;
        bool m_ever = false;
    };
}
