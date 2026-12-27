// [sa] A hook that does the work itself and leaves ctx->pc at the function's entry. A call from game code takes that as "returned"
// (dispatchGuestBranch: pc == entry goes on behind the call). When a checkpoint fell at the entry, or the function was jumped to, the
// scheduler calls the hook, saw pc still at the entry and called it again, for ever: the game stood still at full processor load.
// ps2SettleHookReturn gives the scheduler and the jumps the same rule: back to $ra. Only for functions a hook replaced, and not for a
// thread's own loop, which stays where it is on purpose: it has no $ra, or it sets g_ps2HookStays (EeScheduler::idleStep does).
//
// PS2X_HOOK_RETURN=1        enable hook return handling
// PS2X_HOOK_ENTRY_TEST=N    test: a checkpoint at every Nth call of a replaced function (with PS2X_FAST_DISPATCH=0: at all of them)
#pragma once

#include <cstdint>

struct R5900Context;

inline thread_local bool g_ps2HookStays = false; // game thread: this call of the hook is to come again

bool ps2HookReturnEnabled(); // opt-in until all games have been checked

// `entry`: ctx->pc when the function was called. Out of line, and only asked when pc has not moved.
void ps2SettleHookReturn(R5900Context &context, uint32_t entry);
