// [sa] See sa_clothes_colors.h.
#include "game/sa_clothes_colors.h"

#include "core/guest/hook.h"
#include "game/sa_addr.h"
#include "game/sa_clothes_mix.h"
#include "runtime/ps2_overlay_table.h"
#include "util/env.h"
#include "util/strfmt.h"

#include <cstdio>

namespace gtasa::clothescolors
{
    namespace
    {
        namespace l = ::gtasa::addr::look;
        using Fn = PS2Runtime::RecompiledFunction;
        constexpr Places kPlaces{l::kColourPool, l::kColourDepth, l::kColourFull, l::kColourFold, l::kColourFoldPixels, l::kColourNodeTable, l::kFnRootAdd, l::kFnNodeAdd, l::kColourTree, l::kColourClear};

        Way g_way = sa_env::defaultOn("SA_CLOTHES_COLORS") ? Way::Ours : Way::Game; // game thread, as everything here
        Fn g_add = nullptr, g_find = nullptr;
        uint64_t g_pixels = 0, g_checked = 0, g_differed = 0;

        // all the two functions write (tools/clothes_colors_check.py compares the rest of memory too)
        struct Written
        {
            uint8_t pad[PS2_SCRATCHPAD_SIZE], tree[l::kColourClear + 4u - l::kColourPool], work[l::kColourFoldPixels + 4u - l::kColourDepth];
            void copy(uint8_t *rdram, bool back)
            {
                const auto one = [back](uint8_t *here, uint8_t *there, size_t bytes) { back ? std::memcpy(there, here, bytes) : std::memcpy(here, there, bytes); };
                one(pad, g_ps2ScratchpadHost, sizeof pad), one(tree, rdram + l::kColourPool, sizeof tree), one(work, rdram + l::kColourDepth, sizeof work);
            }
        };

        // what the pixel loops need of the console
        struct Guest
        {
            uint8_t *rdram;
            R5900Context *ctx;
            uint32_t reg(int k) const { return getRegU32(ctx, k); }
            void setReg(int k, uint32_t v) { SET_GPR_U32(ctx, k, v); }
            float weight(int k) const { return ctx->f[22 - k]; }
            uint8_t *span(uint32_t at, uint32_t bytes) const
            {
                if ((at >> 28) == 7u)
                    return (at & 0x0FFFFFFFu) + bytes <= PS2_SCRATCHPAD_SIZE && g_ps2ScratchpadHost ? g_ps2ScratchpadHost + (at & 0x0FFFFFFFu) : nullptr;
                const uint32_t here = at & 0x1FFFFFFFu;
                return here < PS2_RAM_SIZE && bytes <= PS2_RAM_SIZE - here ? rdram + here : nullptr;
            }
            static float mul(float a, float b) { return FPU_MUL_S(a, b); }
            static float add(float a, float b) { return FPU_ADD_S(a, b); }
            static int32_t whole(float a) { return FPU_CVT_W_S(a); }
        };
        // one of the builder's loops asks for its first pixel: all the others too. False: nothing done
        bool wholeLoop(uint8_t *rdram, R5900Context *ctx, uint32_t ra, bool add, uint32_t colour, uint32_t &answer, bool &mustAsk)
        {
            for (const Loop &loop : kLoops)
                if (loop.back == ra && loop.adds == add)
                {
                    Tree tree(rdram, PS2_RAM_MASK, g_ps2ScratchpadHost, kPlaces);
                    Guest guest{rdram, ctx};
                    if (!g_ps2ScratchpadHost || !tree.fits() || colour != guest.reg(kStackRegister) + loop.colour)
                        return false;
                    const uint32_t from = guest.reg(loop.counter);
                    const int done = restOfLoop(guest, tree, loop, answer);
                    g_pixels += guest.reg(loop.counter) - from;
                    mustAsk = done < 0;
                    return done != 0;
                }
            return false;
        }

        // false: nothing done, the game's code has to run
        bool answerOf(uint8_t *rdram, uint32_t colour, bool add, uint32_t &answer)
        {
            Tree tree(rdram, PS2_RAM_MASK, g_ps2ScratchpadHost, kPlaces);
            if (!g_ps2ScratchpadHost || !tree.fits())
                return false;
            if (!add)
                return tree.find(colour, answer);
            return answer = tree.add(colour), true;
        }

        void either(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t start, Fn game, bool add)
        {
            uint32_t answer = 0;
            const uint32_t ra = getRegU32(ctx, 31), colour = getRegU32(ctx, 4);
            if (g_way == Way::Game || ctx->pc != start)
                return game(rdram, ctx, runtime);
            if (g_way == Way::Ours)
            {
                bool mustAsk = false;
                if (!wholeLoop(rdram, ctx, ra, add, colour, answer, mustAsk) && !answerOf(rdram, colour, add, answer))
                    mustAsk = true;
                if (mustAsk)
                    return game(rdram, ctx, runtime);
                ++g_pixels;
                SET_GPR_U32(ctx, 2, answer);
                ctx->pc = ra;
                return;
            }
            static Written before, mine, theirs;
            before.copy(rdram, false);
            const bool did = answerOf(rdram, colour, add, answer);
            mine.copy(rdram, false), before.copy(rdram, true);
            const core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            if (!core::hook::callGuest(game, start, ra, rdram, ctx, runtime) || !did)
                return;
            theirs.copy(rdram, false), ++g_checked;
            if (std::memcmp(&mine, &theirs, sizeof mine) != 0 || answer != getRegU32(ctx, 2))
                if (++g_differed <= 5)
                    std::fprintf(stderr, "[sa-look] colours DIFFER: %s, the game's %u, ours %u\n", add ? "add" : "find", getRegU32(ctx, 2), answer);
        }

        Fn g_toRows = nullptr, g_toPixels = nullptr;
        void orderOf(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t start, Fn game, bool toRows)
        {
            Guest guest{rdram, ctx};
            if (g_way != Way::Ours || ctx->pc != start || !changeOrder(guest, getRegU32(ctx, 4), toRows))
                return game(rdram, ctx, runtime);
            ctx->pc = getRegU32(ctx, 31);
        }
        PS2_GUEST_CC void toRowsHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) { orderOf(rdram, ctx, runtime, l::kFnPixelsToRows, g_toRows, true); }
        PS2_GUEST_CC void toPixelsHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) { orderOf(rdram, ctx, runtime, l::kFnRowsToPixels, g_toPixels, false); }
        PS2_GUEST_CC void colourAddHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) { either(rdram, ctx, runtime, l::kFnColourAdd, g_add, true); }
        PS2_GUEST_CC void colourFindHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) { either(rdram, ctx, runtime, l::kFnColourFind, g_find, false); }
    }

    void installPixelOrder(PS2Runtime &runtime)
    {
        if (g_way == Way::Game)
            return;
        core::hook::replace(runtime, l::kFnPixelsToRows, &toRowsHook, g_toRows, "look");
        core::hook::replace(runtime, l::kFnRowsToPixels, &toPixelsHook, g_toPixels, "look");
    }
    void clothesOverlayLoaded(PS2Runtime &runtime, const char *name)
    {
        static bool tried = false;
        if (tried || std::strcmp(name, "clothes.nm") != 0)
            return;
        tried = true;
        g_add = runtime.lookupFunction(l::kFnColourAdd), g_find = runtime.lookupFunction(l::kFnColourFind);
        if (!g_add || !g_find || !ps2_overlay::wrap(g_add, &colourAddHook) || !ps2_overlay::wrap(g_find, &colourFindHook))
            std::fprintf(stderr, "[sa-look] cannot hook the colours of CLOTHES.NM: the game's own\n");
    }
    void setColourWay(Way way) { g_way = way, g_pixels = g_checked = g_differed = 0; }
    std::string coloursReport()
    {
        return sa_str::fmt<128>("colours=%d pixels=%llu checked=%llu differed=%llu", g_way == Way::Game ? 0 : g_way == Way::Ours ? 1 : 2, static_cast<unsigned long long>(g_pixels),
                                static_cast<unsigned long long>(g_checked), static_cast<unsigned long long>(g_differed));
    }
}
