// [sa] Small helpers for the std::atomic counters of the control-channel state lines (drawdist, density, lodlights ...).
// Header-only standard C++ (dedup stage 5, 2026-11-28).
#pragma once

#include <atomic>

namespace sa_atomic
{
    // m = max(m, v) (relaxed compare-exchange loop): a peak counter
    inline void atomicMax(std::atomic<int> &m, int v)
    {
        int cur = m.load(std::memory_order_relaxed);
        while (v > cur && !m.compare_exchange_weak(cur, v, std::memory_order_relaxed))
        {
        }
    }

    // every counter given set to 0 (seq_cst stores, left to right): a `<command> reset`
    template <class... A>
    void storeZero(A &...a)
    {
        (a.store(0), ...);
    }
}
