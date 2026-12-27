// [sa] The bound on EeScheduler::deferCheckpoints: a hook holds checkpoints back for a short call that never waits. If the call does wait,
// in a loop for what an interrupt handler or another thread does, it never ends, and the game stands still for good. Then one checkpoint is
// let through: the call is cut like any other, and what the hook does after it may be lost.
//
// A false cut damages a healthy game, a late one costs a few seconds. So a call counts as stuck only when for three seconds
// - every checkpoint was due and refused, with none reached in between that was not held back (ended()), and
// - the game's stack pointer stayed the same at every refusal: a waiting loop stays in one function, a tick does not, and
// - there were thousands of refusals: 8 of them count 5 ms at most, so a loaded computer or one that slept only makes it later.
// No game, no clock of its own: tests/hold_bound/check.cpp.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

class HoldBound
{
public:
    using Time = std::chrono::steady_clock::time_point;
    static constexpr uint32_t kStep = 8u;
    static constexpr std::chrono::milliseconds kStepWorth{5};

    // A checkpoint was reached with nothing held back, or one was let through.
    void ended()
    {
        m_refused = 0;
        m_held = {};
    }

    // A due checkpoint is refused, the game's stack pointer at `sp`. `now` is asked once in kStep refusals. True: let it through.
    template <class Now>
    bool refuse(uint32_t sp, std::chrono::milliseconds limit, Now &&now)
    {
        if (sp != m_sp)
        {
            m_sp = sp;
            ended();
        }
        if (m_refused++ % kStep != 0u)
            return false;
        const Time t = now();
        if (m_refused > 1u)
            m_held += std::min<std::chrono::nanoseconds>(t - m_last, kStepWorth);
        m_last = t;
        if (limit.count() <= 0 || m_held < limit)
            return false;
        ended();
        return true;
    }

    std::chrono::nanoseconds held() const { return m_held; }

private:
    uint32_t m_sp = 0, m_refused = 0;
    std::chrono::nanoseconds m_held{0};
    Time m_last{};
};
