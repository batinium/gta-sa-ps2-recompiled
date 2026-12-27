// [sa] SPRINTHOLD: a held sprint button counts as fast tapping (sa_sprint.h). The arithmetic alone, on the game's own numbers.
// Plain C++ (no game): tests/pad_nav/pad_nav_check.cpp.
//
// The game keeps a counter per player: a press adds `tap`, up to `most`; it falls by `held` a step with the button down (not under
// 1) and by `loose` with it up. Above `full` CJ sprints faster, up to 1 + `extra` times at `most`, and tires at `fastCost` a step; at
// or under it he sprints at 1.0 and tires at `slowCost`. So holding is slower than tapping AND tires him twice as fast on foot.
#pragma once

#include <algorithm>
#include <cmath>

namespace gtasa::sprint
{
    // PLAYER_SPRINT_SET, one row of eight floats per kind: on foot, bicycle, swimming, under water
    struct Kind
    {
        float tap, held, loose, full, most, slowCost, fastCost, extra;
    };
    constexpr float kEmpty = -150.0f; // the energy at which the game ends a sprint

    class Hold
    {
    public:
        // Before the game's own count of this frame: the counter to leave in its place. `counter`, `energy`: the game's now; `press`: the
        // button went down this frame; `barred`: the game's own "may not sprint" flag; `step`: CTimer's.
        float before(const Kind &k, float counter, float energy, bool held, bool press, bool barred, bool on, float step)
        {
            // what tapping alone would have left: ours while the counter is as we left it, else the game's (tired out, reset)
            float own = m_boost && std::fabs(counter - k.most) < 0.01f ? m_own : counter;
            m_boost = false;
            const bool free = k.slowCost <= 0.0f && k.fastCost > 0.0f; // holding costs nothing (bicycle): tired out, go on as the game does
            if (press)
                m_tired = false;
            else if (free && energy <= kEmpty + 2.0f * k.fastCost * step)
                m_tired = true;
            if (!on || !held || barred || (own <= 0.0f && energy <= 0.0f) || (free && m_tired))
                return own;
            m_own = press ? std::min(k.most, own + k.tap) : std::max(1.0f, own - k.held * step);
            m_boost = true;
            return press ? k.most : k.most + k.held * step; // the game's own fall this frame then ends at `most`
        }

    private:
        bool m_boost = false, m_tired = false;
        float m_own = 0.0f;
    };
}
