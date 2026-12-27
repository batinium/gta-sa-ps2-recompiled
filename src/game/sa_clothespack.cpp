// [sa] Room to pack a CJ in PC clothes: see sa_clothespack.h.
#include "game/sa_clothespack.h"
#include "core/guest/hook.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "util/env.h"

#include <cstdio>

namespace sa::clothes
{
    using namespace gtasa::addr::byfile::clothespack;
    namespace
    {
        PS2Runtime::RecompiledFunction g_origOpen = nullptr, g_origClose = nullptr;
        uint32_t g_block = 0; // game thread: the heap block in use

        // a short call of a game function on a copy of the hook's registers; its result, 0 when it did not finish
        uint32_t callCopy(uint32_t function, uint32_t argument, uint8_t *rdram, const R5900Context *ctx, PS2Runtime *runtime)
        {
            R5900Context copy = *ctx;
            const uint32_t back = GPR_U32(ctx, 31);
            SET_GPR_U32(&copy, 4, argument);
            core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            const bool done = core::hook::callGuest(runtime->lookupFunction(function), function, back, rdram, &copy, runtime) ||
                              core::hook::finishGuestCall(back, rdram, &copy, runtime);
            return done ? GPR_U32((&copy), 2) : 0u;
        }
        void freeBlock(uint8_t *rdram, const R5900Context *ctx, PS2Runtime *runtime)
        {
            if (const uint32_t block = g_block; block)
            {
                g_block = 0;
                callCopy(kFnOperatorDeleteArray, block, rdram, ctx, runtime);
            }
        }

        // RwStreamOpen(type, access, {memory, bytes}): the builder opens the streaming buffer to write the clump in $s0
        PS2_GUEST_CC void packOpenHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t memory = GPR_U32(ctx, 6);
            if (ctx->pc == kFnStreamOpen && GPR_U32(ctx, 31) == kRaPackOpen && GPR_U32(ctx, 4) == 3u && GPR_U32(ctx, 5) == 3u &&
                sa_guest::rd32(memory) == sa_guest::rd32(kStreamingBuffer))
            {
                freeBlock(rdram, ctx, runtime); // a trip that was cut short
                const uint32_t room = sa_guest::rd32(memory + 4u), size = callCopy(kFnClumpStreamSize, GPR_U32(ctx, 16), rdram, ctx, runtime);
                if (size + 4096u > room)
                {
                    const uint32_t bytes = size + size / 8u + 4096u;
                    g_block = callCopy(gtasa::addr::worldrender::drawdist::kFnOperatorNewArray, bytes, rdram, ctx, runtime);
                    std::fprintf(stderr, "[sa-clothes] CJ is %u KB, the game's buffer %u KB: %s\n", size / 1024u, room / 1024u,
                                 g_block ? "packed in the heap" : "no memory to pack him elsewhere");
                    if (g_block)
                    {
                        sa_guest::wr32(memory, g_block);
                        sa_guest::wr32(memory + 4u, bytes);
                    }
                }
            }
            g_origOpen(rdram, ctx, runtime);
        }
        PS2_GUEST_CC void packCloseHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const bool last = g_block && ctx->pc == kFnStreamClose && GPR_U32(ctx, 31) == kRaPackDone;
            g_origClose(rdram, ctx, runtime);
            if (last && !g_checkpointUnwind && ctx->pc == kRaPackDone)
                freeBlock(rdram, ctx, runtime);
        }
    }

    void installPacker(PS2Runtime &runtime)
    {
        if (!sa_env::defaultOn("SA_CLOTHES_MESHES"))
            return;
        if (core::hook::replace(runtime, kFnStreamOpen, &packOpenHook, g_origOpen, "clothes"))
            core::hook::replace(runtime, kFnStreamClose, &packCloseHook, g_origClose, "clothes");
    }
}
