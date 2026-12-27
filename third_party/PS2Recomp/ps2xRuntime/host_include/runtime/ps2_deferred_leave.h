// [sa] How often game code left by a wait or a thread switch (EeDispatcherTransfer) while a hook had checkpoints deferred
// (EeScheduler::deferCheckpoints). The hook asked for a short call that never waits: the exception skips everything it does after the
// call. The first ones are logged with their place (EeScheduler.cpp, noteDeferredLeave).
#pragma once

#include <atomic>
#include <cstdint>

inline std::atomic<uint32_t> g_ps2DeferredLeaves{0};
// Due checkpoints held back: the longest time in one go, ms, as runtime/ps2_hold_bound.h counts it, and how many calls were cut for it
inline std::atomic<uint32_t> g_ps2LongestHoldMs{0}, g_ps2HoldsCut{0};
