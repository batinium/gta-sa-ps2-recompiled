// [core] RenderWare's flip taken as soon as a picture is finished (flip_pacing.h). Was in both src/game/sa_timing.cpp and
// games/bully/pacing.cpp; the order of every step is theirs.
#include "core/rw/flip_pacing.h"

#include "core/guest/hook.h"
#include "ps2_runtime.h"
#include "runtime/ee_scheduler.h"
#include "runtime/ps2_chain_async.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_held_interrupts.h"
#include "runtime/ps2_memory.h"
#include "runtime/ps2_present.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace core::rw::flip
{
    namespace
    {
        constexpr uint32_t kIntcVBlankStart = 2u; // the interrupt's number (INTC cause)

        PS2Runtime *g_runtime = nullptr;
        uint8_t *g_ram = nullptr;
        Game g_game;
        bool g_raised = false; // a handler run for the pending flip is queued (game thread)
        std::atomic<uint64_t> g_raisedCount{0};
        std::atomic<uint64_t> g_heldRan{0}, g_heldStill{0}; // heldWaits

        // the VBlank-start handler: a flip it took ends the game's frame
        PS2_GUEST_CC void vblankHandler(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_raised = false;
            const bool pending = rdram[g_game.flipPending] != 0;
            // it looks which field is on show, which would wait until the renderer is done with everything asked of it so far
            // (the frame end posted at the flip is ordered after the frame's GS work in the renderer's queue anyway)
            const bool noFence = g_game.csrNoFence();
            const bool setFence = g_game.fenceEveryRun || noFence;
            if (setFence)
                ps2SetCsrReadNoFence(noFence);
            g_game.vblankOriginal(rdram, ctx, runtime);
            if (setFence)
                ps2SetCsrReadNoFence(false);
            // the flip path clears the flag and sets DISPFB before anything can unwind
            if (pending && !rdram[g_game.flipPending] && !(g_game.flipMuted && g_game.flipMuted(runtime)))
            {
                g_game.flipped();
                if (g_game.showAtFlip())
                    ps2PresentGameFrame();
                else if (g_game.vblankFlip)
                    g_game.vblankFlip();
            }
        }

        // the DMA queue processor: it may have stopped at a flip
        PS2_GUEST_CC void dmaQueue(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_game.beforeQueue)
                g_game.beforeQueue(rdram);
            g_game.dmaQueueOriginal(rdram, ctx, runtime);
            if (g_game.flipElsewhere && g_game.flipElsewhere(rdram, runtime))
                return;
            raise();
        }

        // `heldflush <n>`: the next n flushes of the game thread are each followed by what RenderWare's raster end does while a packet still
        // uses the raster (flush, flush, until its count is 0), with the checkpoints held back as a hook's call has them. It waits for the
        // packet just sent: a game that does not run the handlers itself (beforeFlush) stands still there, for good or until the
        // scheduler's bound cuts it.
        std::atomic<int> g_heldAsked{0}, g_heldDone{0}, g_heldCut{0}, g_heldUsed{0}, g_heldLeft{0};
        PS2_GUEST_CC void packetFlush(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
        void heldFlush(uint8_t *rdram, const R5900Context &game, uint32_t ra, PS2Runtime *runtime)
        {
            g_heldAsked.fetch_sub(1, std::memory_order_relaxed);
            const uint32_t *count = g_game.usedRaster ? g_game.usedRaster(rdram) : nullptr;
            if (count)
                g_heldUsed.fetch_add(1, std::memory_order_relaxed);
            const hook::CheckpointDefer defer(&runtime->eeScheduler());
            int rounds = 0;
            do
                for (int i = 0; i < 2; ++i)
                {
                    R5900Context ctx = game;
                    SET_GPR_U32(&ctx, 31, ra);
                    ctx.pc = g_game.packetFlush;
                    packetFlush(rdram, &ctx, runtime);
                    if (ctx.pc != ra)
                    {
                        g_heldCut.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }
                }
            while (count && *count && ++rounds < 64);
            (count && *count ? g_heldLeft : g_heldDone).fetch_add(1, std::memory_order_relaxed);
        }

        // the packet buffer flush: it waits until the other buffer is free, which may wait for a pending flip
        PS2_GUEST_CC void packetFlush(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!g_game.flipElsewhere || !g_game.flipElsewhere(rdram, runtime))
                raise();
            if (g_game.ownFlush && g_game.ownFlush(rdram, ctx, runtime))
                return;
            if (g_game.beforeFlush)
                g_game.beforeFlush(rdram, runtime);
            const uint32_t ra = GPR_U32(ctx, 31);
            g_game.packetFlushOriginal(rdram, ctx, runtime);
            if (g_game.afterFlush)
                g_game.afterFlush(rdram);
            if (g_heldAsked.load(std::memory_order_relaxed) > 0 && ctx->pc == ra && !ps2CheckpointsHeld(runtime->eeScheduler()))
                heldFlush(rdram, *ctx, ra, runtime);
        }
    }

    void raise()
    {
        if (!g_ram || g_raised || !g_ram[g_game.flipPending] || !g_game.mayRaise())
            return;
        if (g_runtime->eeScheduler().dispatchIrqHandler(false, kIntcVBlankStart, g_game.vblankHandler))
        {
            g_raised = true;
            g_raisedCount.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void frameStarted(const uint8_t *rdram)
    {
        if (!rdram[g_game.flipPending])
            g_raised = false;
        raise();
    }

    bool finishChainWalk(uint8_t *rdram, PS2Runtime *runtime)
    {
        if (!ps2chain::asyncWalkPending())
            return false;
        ps2chain::finishAsyncWalk();
        runtime->drainCompletedDmacHandlers(rdram);
        return true;
    }

    void runHeldHandlers(uint8_t *rdram, PS2Runtime *runtime, const PacketWait &at)
    {
        const auto word = [&](uint32_t a) {
            uint32_t v = 0;
            std::memcpy(&v, rdram + a, sizeof(v));
            return v;
        };
        const auto waits = [&] { return word(at.next) != word(at.end) || rdram[at.busy] != 0u; };
        EeScheduler &scheduler = runtime->eeScheduler();
        if (!ps2CheckpointsHeld(scheduler) || !waits())
            return;
        g_heldRan.fetch_add(1, std::memory_order_relaxed);
        for (int n = 0; n < 4096 && waits() && !runtime->isStopRequested(); ++n)
            if (!ps2RunQueuedInterrupt(rdram, runtime) && !finishChainWalk(rdram, runtime) &&
                (!rdram[g_game.flipPending] || !scheduler.dispatchIrqHandler(false, kIntcVBlankStart, g_game.vblankHandler))) // a picture to show: now
                break;
        if (waits() && g_heldStill.fetch_add(1, std::memory_order_relaxed) < 20u)
            std::fprintf(stderr, "[timing] the drawing waits in a hook and nothing comes: queue 0x%x of 0x%x, busy %u, flip %u\n", word(at.next), word(at.end),
                         rdram[at.busy], rdram[g_game.flipPending]);
    }

    HeldWaits heldWaits() { return {g_heldRan.load(std::memory_order_relaxed), g_heldStill.load(std::memory_order_relaxed)}; }

    uint64_t raisedCount() { return g_raisedCount.load(std::memory_order_relaxed); }

    void install(PS2Runtime &runtime, const Game &game)
    {
        g_runtime = &runtime;
        g_ram = runtime.memory().getRDRAM();
        g_game = game;
        runtime.replaceFunction(game.vblankHandler, &vblankHandler);
        runtime.replaceFunction(game.dmaQueue, &dmaQueue);
        runtime.replaceFunction(game.packetFlush, &packetFlush);
        ps2control::addCommand("heldflush", [](const std::string &args, ps2control::Reply reply) {
            if (!args.empty())
                g_heldAsked.store(std::clamp(std::atoi(args.c_str()), 0, 100000), std::memory_order_relaxed);
            reply("ok asked=" + std::to_string(g_heldAsked.load()) + " done=" + std::to_string(g_heldDone.load()) + " cut=" + std::to_string(g_heldCut.load()) +
                  " rasters=" + std::to_string(g_heldUsed.load()) + " still_used=" + std::to_string(g_heldLeft.load()));
        });
    }
}
