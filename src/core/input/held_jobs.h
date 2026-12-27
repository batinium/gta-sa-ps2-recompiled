// [shared] What a button of the pad does when its job depends on the situation (on foot, driving, a menu): a button that is held keeps the
// job it had when it went down until it is let go, so getting out with the brake held does not aim. The table of jobs is the game's
// (GTA Stories: games/stories/common/pad_modern.h). Plain C++, no game: tests/held_jobs/held_jobs_check.cpp.
//
// San Andreas' Modern layout (src/game/sa_padlayout_core.h, class Layout) still has its own copy of this rule and moves over later.
#pragma once

#include <cstdint>

namespace core::input
{
    // One button of the pad. Jobs and situations are the game's own numbers; a job of 0 is none.
    class HeldJob
    {
    public:
        // The button's state at this poll. `now`: its job in the situation `where`; `maySwitch`: a button that is held since another
        // situation takes the new job at once (the triggers become the pedals when the player sits down). Returns the job it does, 0 when up.
        uint32_t step(bool down, uint32_t now, int where, bool maySwitch = false)
        {
            if (!down)
                m_down = false, m_job = 0;
            else if (!m_down || (maySwitch && where != m_where))
                m_down = true, m_job = now, m_where = where;
            return m_job;
        }
        bool down() const { return m_down; }
        int where() const { return m_where; } // the situation its job is from, while it is down

    private:
        uint32_t m_job = 0;
        int m_where = 0;
        bool m_down = false;
    };
}
