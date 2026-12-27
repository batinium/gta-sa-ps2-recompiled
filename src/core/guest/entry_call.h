// [core] Call a guest function from its own hook and resume the hook when the guest returns.
// A checkpoint or a scheduler transfer can unwind the host stack while the guest call is still live.
#pragma once

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ee_scheduler.h"

#include <atomic>
#include <cstdint>
#include <cstdio>

namespace core::hook
{
    struct EntryCallStats
    {
        std::atomic<uint32_t> calls{0}, cut{0}, dropped{0}, thrown{0};
    };
    struct EmptyEntryPayload {};

    template <class Payload = EmptyEntryPayload>
    struct EntryCall
    {
        static constexpr int kEntryCallRecords = 4;
        struct Rec
        {
            bool pending = false, cut = false;
            uint32_t sp = 0;
            int thread = 0;
            __m128i ra{}, a[4]{};
            float f[4]{};
            Payload payload{};
        };
        uint32_t entry;
        EntryCallStats &stats;
        bool enabled, premark;
        const char *label;
        Rec rec[kEntryCallRecords]{};

        EntryCall(uint32_t at, EntryCallStats &s, bool on = true, bool mark = true, const char *name = "guest")
            : entry(at), stats(s), enabled(on), premark(mark), label(name) {}

        bool anyPending() const
        {
            for (const Rec &r : rec)
                if (r.pending)
                    return true;
            return false;
        }
        // At installation of a new guest session, discard records without touching guest memory.
        void reset()
        {
            for (Rec &r : rec)
                r = Rec{};
        }
        void restore(const Rec &r, R5900Context *ctx) const
        {
            ctx->r[31] = r.ra;
            for (int i = 0; i < 4; ++i)
            {
                ctx->r[4 + i] = r.a[i];
                ctx->f[12 + i] = r.f[i];
            }
            ctx->pc = entry;
        }
        Rec *resumed(R5900Context *ctx, PS2Runtime *runtime)
        {
            if (GPR_U32(ctx, 31) != entry)
                return nullptr;
            const int thread = runtime->eeScheduler().currentThreadId();
            for (Rec &r : rec)
                if (r.pending && r.thread == thread && GPR_U32(ctx, 29) == r.sp)
                {
                    if (!r.cut)
                        stats.thrown.fetch_add(1, std::memory_order_relaxed);
                    r.pending = false;
                    restore(r, ctx);
                    return &r;
                }
            return nullptr;
        }
        Rec *recordFor(uint32_t sp, int thread)
        {
            for (Rec &r : rec)
                if (r.pending && r.sp == sp && r.thread == thread)
                    return &r;
            for (Rec &r : rec)
                if (!r.pending)
                    return &r;
            return nullptr;
        }
        // Callers that lend memory must check availability before changing guest state.
        bool available(R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!enabled)
                return false;
            const int thread = runtime->eeScheduler().currentThreadId();
            for (const Rec &r : rec)
                if (r.pending && r.sp == GPR_U32(ctx, 29) && r.thread == thread)
                    return false;
            return recordFor(GPR_U32(ctx, 29), thread) != nullptr;
        }
        // Returns false on a cut. The pending record survives both a checkpoint and an exception.
        bool call(PS2Runtime::RecompiledFunction fn, uint32_t target, uint32_t a0, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime,
                  uint32_t *v0, const Payload &payload = {})
        {
            stats.calls.fetch_add(1, std::memory_order_relaxed);
            const int thread = runtime->eeScheduler().currentThreadId();
            Rec *r = enabled ? recordFor(GPR_U32(ctx, 29), thread) : nullptr;
            if (!r)
            {
                const R5900Context saved = *ctx;
                ctx->pc = target;
                SET_GPR_U32(ctx, 4, a0);
                fn(rdram, ctx, runtime);
                const uint32_t back = static_cast<uint32_t>(_mm_cvtsi128_si32(saved.r[31]));
                const bool cut = g_checkpointUnwind || ctx->pc != back;
                if (v0)
                    *v0 = GPR_U32(ctx, 2);
                *ctx = saved;
                if (cut && stats.dropped.fetch_add(1) < 20u)
                    std::fprintf(stderr, "[%s] guest call 0x%x from 0x%x cut short (%s)\n", label, target, entry,
                                 enabled ? "no resume record" : "resume disabled");
                return true;
            }
            r->sp = GPR_U32(ctx, 29);
            r->thread = thread;
            r->ra = ctx->r[31];
            r->payload = payload;
            for (int i = 0; i < 4; ++i)
            {
                r->a[i] = ctx->r[4 + i];
                r->f[i] = ctx->f[12 + i];
            }
            SET_GPR_U32(ctx, 4, a0);
            SET_GPR_U32(ctx, 31, entry);
            ctx->pc = target;
            r->cut = false;
            r->pending = premark;
            fn(rdram, ctx, runtime);
            if (g_checkpointUnwind || ctx->pc != entry || GPR_U32(ctx, 29) != r->sp)
            {
                r->pending = true;
                r->cut = true;
                stats.cut.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            r->pending = false;
            if (v0)
                *v0 = GPR_U32(ctx, 2);
            restore(*r, ctx);
            return true;
        }
    };
}
