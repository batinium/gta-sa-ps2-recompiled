// [core] Replacing a guest function with a host hook: THE lookup + replace + "cannot hook" step (cleanup stages 3 and 5; was a
// file-local `hook()` in sa_glyphs, sa_drawdist, sa_population, sa_rwcheck, sa_texarena, sa_language, sa_lua, ...).
// replace() prints "[sa-<tag>] cannot hook 0x..." on a failure (and reports a plugin health error when given a plugin and the game
// has set a failure reporter: setFailureReporter);
// tryReplace() prints nothing, for callers whose own log line says what is off (sa_controls, sa_trainer, sa_language, ...).
#pragma once

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ee_scheduler.h" // [sa] CheckpointDefer
#include "runtime/ps2_hook_return.h"

#include <cstdint>
#include <cstdio>

namespace core::hook
{
    // The game's plugin health table (San Andreas: gtasa::diag::health::error). Optional: with none set, replace() only prints.
    // Constant-initialised, so a game may set it from a static initialiser.
    using FailureReporter = void (*)(const char *plugin, const char *what);
    inline FailureReporter g_failureReporter = nullptr;
    inline void setFailureReporter(FailureReporter fn) { g_failureReporter = fn; }

    // Guest function `addr` runs `fn` from now on; `orig` is the function it replaced (call it from the hook). False when
    // the address has no function or the runtime refuses: then orig = nullptr and nothing is printed.
    inline bool tryReplace(PS2Runtime &runtime, uint32_t addr, PS2Runtime::RecompiledFunction fn, PS2Runtime::RecompiledFunction &orig)
    {
        orig = runtime.lookupFunction(addr);
        if (!orig || !runtime.replaceFunction(addr, fn))
        {
            orig = nullptr;
            return false;
        }
        return true;
    }

    // tryReplace, and on a failure the line "[sa-<tag>] cannot hook 0x<addr>" on stderr and, with a plugin name, that
    // plugin's health error "cannot hook a game function" (docs/REPORTING.md)
    inline bool replace(PS2Runtime &runtime, uint32_t addr, PS2Runtime::RecompiledFunction fn, PS2Runtime::RecompiledFunction &orig,
                        const char *tag, const char *plugin = nullptr)
    {
        if (tryReplace(runtime, addr, fn, orig))
            return true;
        std::fprintf(stderr, "[sa-%s] cannot hook 0x%x\n", tag, addr);
        if (plugin && g_failureReporter)
            g_failureReporter(plugin, "cannot hook a game function");
        return false;
    }

    // One call of guest function `fn` (at `entry`) from a hook, returning to guest address `ra` (arguments already in ctx).
    // False: an EE checkpoint cut it short (g_checkpointUnwind, or pc not back at ra); the hook must return at once and leave
    // it to the scheduler, which resumes the call later and then continues at `ra`.
    inline bool callGuest(PS2Runtime::RecompiledFunction fn, uint32_t entry, uint32_t ra, uint8_t *rdram, R5900Context *ctx,
                          PS2Runtime *runtime)
    {
        SET_GPR_U32(ctx, 31, ra);
        ctx->pc = entry;
        fn(rdram, ctx, runtime);
        if (ps2HookReturnEnabled() && ctx->pc == entry)
            ps2SettleHookReturn(*ctx, entry);
        return !g_checkpointUnwind && ctx->pc == ra;
    }

    // [sa] TREEFLICK: a guest call can come back to the hook with pc neither at `ra` nor cut by a checkpoint. A function that
    // calls itself (CStreaming::RequestModel 0x2C1420 requesting a model's TXD) is generated with the inner call as a goto, so
    // the inner `jr $ra` leaves the C function with pc at the outer call's return address (inside the callee); the generated
    // callers then return one by one and the scheduler's loop finishes the call from there, past the hook. This runs it on to
    // `ra` here the way that loop does (lookupFunction(pc), call). False when a checkpoint or a stop interrupts it (the hook
    // must return at once and leave it to the scheduler, as before) or after `maxSteps` functions.
    inline bool finishGuestCall(uint32_t ra, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, int maxSteps = 4096)
    {
        for (int i = 0; i < maxSteps; ++i)
        {
            if (g_checkpointUnwind || ctx->pc == 0u || runtime->isStopRequested())
                return false;
            if (ctx->pc == ra)
                return true;
            PS2Runtime::RecompiledFunction fn = runtime->lookupFunction(ctx->pc);
            const uint32_t entry = ctx->pc;
            fn(rdram, ctx, runtime);
            if (ps2HookReturnEnabled() && ctx->pc == entry)
                ps2SettleHookReturn(*ctx, entry); // [sa] a hook that did the work and left the pc
        }
        return !g_checkpointUnwind && ctx->pc == ra;
    }

    // [sa] FREEZE: EE checkpoints deferred while this lives (EeScheduler::deferCheckpoints), so a short guest call a hook makes on a
    // copy of its context runs to its end instead of being cut short and dropped half done. Resumed on every way out (a dispatcher
    // transfer is an exception). nullptr: nothing deferred (the switch that turns it off).
    struct CheckpointDefer
    {
        EeScheduler *s;
        explicit CheckpointDefer(EeScheduler *sched) : s(sched)
        {
            if (s)
                s->deferCheckpoints();
        }
        ~CheckpointDefer()
        {
            if (s)
                s->resumeCheckpoints();
        }
        CheckpointDefer(const CheckpointDefer &) = delete;
        CheckpointDefer &operator=(const CheckpointDefer &) = delete;
    };
}
