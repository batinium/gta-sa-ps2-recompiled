// [core] A key that works while it is held, or that one press switches on and the next off (aim, walk slowly). Plain C++ (no game, no
// SDL): tests/pad_nav/pad_nav_check.cpp.
#pragma once

namespace core::input
{
    class HoldToggle
    {
    public:
        // One poll. `down`: the key; `toggles`: a press switches now (false: held, and what was switched on is forgotten). Returns: on now.
        bool step(bool down, bool toggles)
        {
            if (!toggles)
            {
                m_on = m_was = false;
                return down;
            }
            if (down && !m_was)
                m_on = !m_on;
            m_was = down;
            return m_on;
        }

    private:
        bool m_on = false, m_was = false;
    };
}
