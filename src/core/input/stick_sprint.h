// [core] STICKSPRINT: sprint on a click of the left stick, as in newer games: a click while the stick is pushed sprints until the stick
// comes back, a second click, or the game's own reason (aiming, a vehicle, a menu). Standing still, or with any other button down,
// the click is the game's own (crouch, a mod's key combination). Plain C++ (no game, no SDL): tests/pad_nav/pad_nav_check.cpp.
#pragma once

#include <cstdint>

namespace core::input
{
    class StickSprint
    {
    public:
        static constexpr float kPushed = 0.6f, kBack = 0.3f; // how far the stick is out, 0..1

        // One pad poll. `btns`: the pad report, active low; a click taken here is hidden from the game until it is let go. `usable`: the
        // player walks or swims and holds the controls; `keep`: buttons (active high) that are not this pad's (touch controls). Returns: sprint now.
        bool step(uint16_t &btns, float lx, float ly, bool usable, uint16_t keep = 0)
        {
            constexpr uint16_t kL3 = 0x0002u;
            const uint16_t down = static_cast<uint16_t>(~btns);
            const float push = lx * lx + ly * ly;
            const bool click = (down & kL3) != 0 && (keep & kL3) == 0;
            if (!usable || push < kBack * kBack)
                m_on = false;
            if (!click)
                m_taken = false;
            else if (!m_was && usable && push >= kPushed * kPushed && down == kL3)
            {
                m_taken = true;
                m_on = !m_on;
            }
            m_was = click;
            if (m_taken)
                btns |= kL3;
            return m_on;
        }

    private:
        bool m_was = false, m_taken = false, m_on = false;
    };
}
