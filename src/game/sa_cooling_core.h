// [sa] When the game holds 30 fps because the phone is hot: the decision only, no clock, settings or platform calls
// (sa_cooling.cpp does those; tests/cooling checks this header on a computer, tools/cooling_check.py).
#pragma once

#include <cstdint>

namespace gtasa::cooling
{
    constexpr int kHeldFps = 30;
    // AThermalStatus severe. Not moderate (2): a fast phone sits there in normal 60 fps play.
    constexpr int kHotStatus = 3;
    constexpr int64_t kCoolForMs = 60000; // below severe this long before the player's rate comes back

    struct Input
    {
        int64_t nowMs = 0;  // a steady clock
        int status = -1;    // AThermalStatus; below 0: not known (neither hot nor cool)
        bool enabled = true; // the setting
        int savedCap = 0;   // the frame rate setting as stored (a rate, "Match display" or "Unlimited")
        int runningCap = 0; // the rate the game runs at now
    };

    enum class Action
    {
        None,
        Engage,      // hold kHeldFps
        Release,     // cooled down, or the setting went off: back to the player's rate
        PlayerChose, // the frame rate setting was changed while held: theirs stays, the hold is dropped
    };

    class Hold
    {
    public:
        bool held() const { return m_held; }

        Action step(const Input &in)
        {
            if (in.status >= 0 && in.status < kHotStatus)
            {
                if (m_coolSince < 0)
                    m_coolSince = in.nowMs;
            }
            else
                m_coolSince = -1;
            const bool cooled = m_coolSince >= 0 && in.nowMs - m_coolSince >= kCoolForMs;
            if (cooled || !in.enabled)
                m_playerChose = false; // armed again
            if (m_held)
            {
                if (!in.enabled || cooled)
                {
                    m_held = false;
                    return Action::Release;
                }
                if (in.savedCap != m_capAtEngage)
                {
                    m_held = false;
                    m_playerChose = true; // not again until the phone has cooled
                    return Action::PlayerChose;
                }
                return Action::None;
            }
            if (!in.enabled || m_playerChose || in.status < kHotStatus || in.runningCap == kHeldFps)
                return Action::None;
            m_held = true;
            m_capAtEngage = in.savedCap;
            return Action::Engage;
        }

    private:
        bool m_held = false;
        bool m_playerChose = false;
        int m_capAtEngage = 0;
        int64_t m_coolSince = -1;
    };
}
