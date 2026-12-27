// [sa] Skipping scenes: what a press of Cross may do now, and whether a scene runs fast. No game, no window: tools/pad_nav_check.py.
#pragma once

#include <cstdint>

namespace gtasa::sceneskip
{
    enum class Kind : uint8_t
    {
        None, // the player plays, or it cannot be helped
        Skip, // the game itself skips it on Cross
        Fast, // the game has no skip for it: it can run faster
    };

    struct Now
    {
        bool on = false;        // the setting, no other players
        bool scene = false;     // a script holds the controls with the black bars on, and no film runs
        bool skippable = false; // the game skips on Cross now
        bool cross = false;     // held
        uint32_t gameMs = 0;
    };

    class Machine
    {
    public:
        // Once a game frame. A fresh press after the scene starts toggles speed.
        // The player's last running press must not start the scene fast.
        void step(const Now &n)
        {
            const bool pressed = n.cross && !m_cross;
            m_cross = n.cross;
            if (!n.scene || !n.on)
            {
                m_inScene = m_fast = false;
                m_kind = n.on && n.skippable ? Kind::Skip : Kind::None;
                return;
            }
            if (!m_inScene)
                m_inScene = true, m_since = n.gameMs;
            m_kind = n.skippable ? Kind::Skip : Kind::Fast;
            if (n.skippable)
                m_fast = false; // the next scene can be skipped by the game itself
            if (pressed && !n.skippable && n.gameMs - m_since >= kFirstMs)
                m_fast = !m_fast;
        }
        Kind kind() const { return m_kind; }
        bool fast() const { return m_fast; }
        static constexpr uint32_t kFirstMs = 400;

    private:
        Kind m_kind = Kind::None;
        bool m_inScene = false, m_fast = false, m_cross = false;
        uint32_t m_since = 0;
    };

    // A spoken line in a fast scene: the script waits for its end, the sound plays at its own pace and unheard. `ran`: how long it has
    // played (ms), `extra`: how much further the game's clock has come than the real one since it began.
    inline bool lineOver(int ran, double extra, int length, float speed)
    {
        return length > 0 && speed > 0.1f && extra > 0.0 && ran >= 0 && ran + extra >= length / speed;
    }
}
