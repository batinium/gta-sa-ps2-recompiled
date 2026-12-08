// [sa] Sun / moon discs outside the middle 4:3 of a wider (or taller) picture.
//
// CClouds::Render draws the glow, disc and mask of the sun and moon with CSprite::RenderOneXLUSprite (0x11DA20) in
// pixels of the PS2's 640x448 picture; that function clips its quad to 0..640 x 0..448 on the CPU. The host shows a wider
// view (Hor+; the guest's 4:3 picture is squeezed into the middle), so a disc outside the middle was cut at its edge and
// gone beyond it (user report; the cut sits at 78.6% of a 21:9 picture, 87.5% at 16:9).
//
// The wrapper places the three calls from CClouds::Render the way the host's squeeze would, before the guest clips: centre
// and size compressed about the picture's middle by aspect / (4:3) (horizontally above 4:3, vertically below it), so the
// clip sees the quad where it will be on screen; the classifier (sa_hud.cpp) then keeps these sprites out of the squeeze
// (GSHwAnchorKeep). At 4:3 nothing changes. SA_SKY_SPRITES=0 / `skysprites 0`: as before (host squeeze + its clip).
#include "game/sa_skysprites.h"
#include "game/sa_addr.h" // [sa] game addresses (cleanup F1: the named constants of this file)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace gtasa::skysprites
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::skysprites; // kFnSprite, kRaDiscs (CClouds::Render's disc calls): src/game/sa_addr.h
        PS2Runtime::RecompiledFunction g_orig = nullptr;
        std::atomic<bool> g_on{true};
        uint32_t g_calls = 0;

        PS2_GUEST_CC void sprite(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            if (g_on.load(std::memory_order_relaxed) && (ra == kRaDiscs[0] || ra == kRaDiscs[1] || ra == kRaDiscs[2]))
            {
                const float m = std::max(0.25f, std::min(8.0f, present::displayAspect(true))) / (4.0f / 3.0f);
                if (m > 1.0001f) // wider: x and the half-width f15
                {
                    ctx->f[12] = 320.0f + (ctx->f[12] - 320.0f) / m;
                    ctx->f[15] /= m;
                    ++g_calls;
                }
                else if (m < 0.9999f) // taller: y and the half-height f16
                {
                    ctx->f[13] = 224.0f + (ctx->f[13] - 224.0f) * m;
                    ctx->f[16] *= m;
                    ++g_calls;
                }
            }
            g_orig(rdram, ctx, runtime);
        }
    }

    bool enabled() { return g_on.load(std::memory_order_relaxed); }

    void install(PS2Runtime &runtime)
    {
        if (sa_env::off("SA_SKY_SPRITES"))
            g_on = false;
        if ((g_orig = runtime.lookupFunction(kFnSprite)))
            runtime.replaceFunction(kFnSprite, &sprite);
        std::fprintf(stderr, "[skysprites] sun / moon discs in the wide view: %s\n", g_orig ? (g_on ? "on" : "off (SA_SKY_SPRITES=0)") : "not hooked");
        ps2control::addCommand("skysprites", [](const std::string &args, ps2control::Reply reply) {
            if (!args.empty() && (args[0] == '0' || args[0] == '1'))
                g_on = args[0] == '1';
            reply("ok skysprites=" + std::to_string(g_on ? 1 : 0) + " calls=" + std::to_string(g_calls));
        });
    }
}
