// [core] A hook that goes on after the game function it called: the function has to be finished by then.
//
// A game function returns early when an EE checkpoint is due at one of its calls or loops: the scheduler finishes it later from the guest's
// registers and never comes back to the hook. Whatever the hook does after such a call then works with half an answer: it reads a register
// the function has not set yet, puts a value back that the function still needs, or writes registers the unfinished function goes on with.
// callWhole() makes checkpoints wait for the length of the call. ONLY for short functions that never wait: a wait (semaphore, sleep, VSync,
// disc) leaves by a C++ exception, checkpoints or not, and a long one holds up sound and streaming. A loop that looks at memory until an
// interrupt handler has changed it is a wait too, and the worst one: handlers run at checkpoints, so held back it never ends. Every loop on
// the DMA is one: the flush of the drawing packet, and the end of a texture or raster, which flushes until no packet uses it. Many ends of
// models, vehicles and textures lead there through a pointer. Two nets below that: the game's flush runs the handlers it waits for in place
// (runtime/ps2_held_interrupts.h), and after three seconds a checkpoint is let through (runtime/ps2_hold_bound.h): the call counts as cut.
// `python3 tools/hookcut.py` lists the calls that need a look, `--callee` says what a function can reach, `--whole` judges these places.
//
// callWhole() is for the game's own sources. src/core is compiled without the unwind flag per thread (ps2_side_scratchpad.h): there,
// CheckpointDefer with wholeMode().on, as core/rw/widescreen.cpp does.
//
// PS2X_HOOK_WHOLE=0        checkpoints do not wait (as before)
// PS2X_HOOK_CUT_TEST=1     test: a checkpoint is due at every such call
// PS2X_HOOK_TIME=1         test: the longest call is measured
#pragma once

#include "core/guest/hook.h"
#include "runtime/ps2_deferred_leave.h"
#include "util/env.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>

namespace core::hook
{
    struct WholeMode
    {
        bool on = sa_env::defaultOn("PS2X_HOOK_WHOLE");
        bool cutTest = sa_env::is1("PS2X_HOOK_CUT_TEST");
        bool time = sa_env::is1("PS2X_HOOK_TIME");
    };
    inline const WholeMode &wholeMode()
    {
        static const WholeMode mode;
        return mode;
    }

    // One place that calls a game function and goes on afterwards, with its counters (wholeCallReport). Lives as long as the program.
    struct WholeSite
    {
        enum class Kind
        {
            Whole, // short and never waits: checkpoints wait
            Watch, // long, or it can wait: only counted
        };
        const char *name;
        Kind kind;
        std::atomic<uint64_t> calls{0}, cut{0}, waited{0}, longestNs{0}; // cut: not finished when it came back; waited: left by exception
        WholeSite *next;

        static std::atomic<WholeSite *> &first()
        {
            static std::atomic<WholeSite *> head{nullptr};
            return head;
        }
        explicit WholeSite(const char *n, Kind k = Kind::Whole) : name(n), kind(k), next(first().load())
        {
            while (!first().compare_exchange_weak(next, this))
            {
            }
        }
        WholeSite(const WholeSite &) = delete;
        WholeSite &operator=(const WholeSite &) = delete;
    };

    // `fn` with the arguments in ctx, returning to its $ra. False: it is not finished (a stop, or a Watch site that was cut) and the hook
    // must return at once without touching a register. With PS2X_HOOK_WHOLE=0 always true, as the hooks went on before.
    inline bool callWhole(WholeSite &site, PS2Runtime::RecompiledFunction fn, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        struct Seen // a wait inside is an exception through here
        {
            WholeSite &site;
            bool time, back = false;
            std::chrono::steady_clock::time_point start{};
            ~Seen()
            {
                if (!back)
                    site.waited.fetch_add(1, std::memory_order_relaxed);
                if (!time)
                    return;
                const auto took = std::chrono::steady_clock::now() - start;
                const uint64_t ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(took).count());
                if (ns > site.longestNs.load(std::memory_order_relaxed))
                    site.longestNs.store(ns, std::memory_order_relaxed);
            }
        };
        const WholeMode &mode = wholeMode();
        EeScheduler &scheduler = runtime->eeScheduler();
        const uint32_t ra = GPR_U32(ctx, 31);
        site.calls.fetch_add(1, std::memory_order_relaxed);
        if (mode.cutTest)
            scheduler.postEvent(EeEvent{});
        const bool whole = mode.on && site.kind == WholeSite::Kind::Whole;
        {
            const CheckpointDefer defer(whole ? &scheduler : nullptr);
            Seen seen{site, mode.time};
            if (mode.time)
                seen.start = std::chrono::steady_clock::now();
            const uint32_t entry = ctx->pc;
            fn(rdram, ctx, runtime);
            if (ps2HookReturnEnabled() && ctx->pc == entry)
                ps2SettleHookReturn(*ctx, entry);
            if (whole && ctx->pc != ra) // a function that calls itself comes back inside itself
                finishGuestCall(ra, rdram, ctx, runtime);
            seen.back = true;
        }
        if (!g_checkpointUnwind && ctx->pc == ra)
            return true;
        if (site.cut.fetch_add(1, std::memory_order_relaxed) == 0u && whole)
            std::fprintf(stderr, "[hook] \"%s\" was not finished with the checkpoints held back (pc 0x%08x, ra 0x%08x)\n", site.name, ctx->pc, ra);
        return !mode.on;
    }

    inline std::string wholeCallReport()
    {
        const WholeMode &mode = wholeMode();
        std::string out = std::string("ok whole=") + (mode.on ? "1" : "0") + " cut_test=" + (mode.cutTest ? "1" : "0") +
                          " deferred_leaves=" + std::to_string(g_ps2DeferredLeaves.load()) +
                          " longest_hold_ms=" + std::to_string(g_ps2LongestHoldMs.load()) + " holds_cut=" + std::to_string(g_ps2HoldsCut.load());
        for (const WholeSite *s = WholeSite::first().load(); s; s = s->next)
        {
            char line[200];
            std::snprintf(line, sizeof line, " | %s%s calls=%llu cut=%llu waited=%llu longest_us=%.1f", s->name,
                          s->kind == WholeSite::Kind::Watch ? "(watch)" : "", static_cast<unsigned long long>(s->calls.load()),
                          static_cast<unsigned long long>(s->cut.load()), static_cast<unsigned long long>(s->waited.load()),
                          static_cast<double>(s->longestNs.load()) / 1000.0);
            out += line;
        }
        return out;
    }
}
