// [sa] The sky in a picture wider than 4:3: the sun / moon discs, and the sky's own colour out to the picture's edges.
//
// CClouds::Render draws the glow, disc and mask of the sun and moon with CSprite::RenderOneXLUSprite (0x11DA20) in
// pixels of the PS2's 640x448 picture; that function clips its quad to 0..640 x 0..448 on the CPU. The host shows a wider
// view (Hor+; the guest's 4:3 picture is squeezed into the middle), so a disc outside the middle was cut at its edge and
// gone beyond it (user report; the cut sits at 78.6% of a 21:9 picture, 87.5% at 16:9).
//
// CalcScreenCoors projects camera position + (0, -100, 15) through the current RenderWare view (kOccMatrix), already
// widened by CameraSize. Compressing that centre about the screen middle again makes the moon follow a camera pan.
// Only the sprite sizes and the phase mask's offset are in the original picture's pixels. Scale them before clipping,
// then sa_hud.cpp keeps the three draws out of the HUD squeeze (GSHwAnchorKeep). At 4:3 nothing changes.
// SA_SKY_SPRITES=0 / `skysprites 0`: as before (host squeeze + its clip).
//
// The sky's colour is five upright quads 30 units in front of the camera, 1.4 x 30 to each side (CClouds::RenderSkyPolys, 0x2EDC40):
// enough for a 109 degree view. The colour buffer is never cleared, the quads are what covers the last frame. The wide view shows more
// than that when the FOV is high (speed in a vehicle at 16:9, always at 32:9): there the last frame stayed, and the colour grade
// brightened it frame by frame to a flat bright patch at the edges. Each quad is made wider about its middle by what the view was
// widened (core/rw/widescreen.h), so its sides stand in the picture where they do at 4:3. SA_SKY_WIDE=0 / `skysprites wide 0`: as before.
#include "game/sa_skysprites.h"
#include "core/guest/whole_call.h"
#include "core/rw/widescreen.h"
#include "game/sa_addr.h" // [sa] game addresses (cleanup F1: the named constants of this file)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <atomic>
#include <bit>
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
                // Only the middle call adds a phase offset. Its two adds leave the projected centre in f2 (x), f1 (y).
                const bool mask = ra == kRaDiscs[1];
                if (m > 1.0001f)
                {
                    if (mask)
                        ctx->f[12] = ctx->f[2] + (ctx->f[12] - ctx->f[2]) / m;
                    ctx->f[15] /= m;
                    ++g_calls;
                }
                else if (m < 0.9999f)
                {
                    if (mask)
                        ctx->f[13] = ctx->f[1] + (ctx->f[13] - ctx->f[1]) * m;
                    ctx->f[16] *= m;
                    ++g_calls;
                }
            }
            g_orig(rdram, ctx, runtime);
        }

        PS2Runtime::RecompiledFunction g_origPoly = nullptr;
        std::atomic<bool> g_wide{true};
        uint32_t g_quads = 0;
        core::hook::WholeSite g_polySite{"sky quad"};

        // SetUpOneSkyPoly(left, right of the upper edge, left, right of the lower edge: a0..a3 point at the caller's vectors, ...). The
        // caller uses some of them again for the next quad, so they are put back.
        PS2_GUEST_CC void skyPoly(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            float sx = 1.0f, sy = 1.0f;
            core::rw::widescreen::viewScale(sx, sy);
            if (!g_wide.load(std::memory_order_relaxed) || !(sx > 1.0001f))
                return g_origPoly(rdram, ctx, runtime);
            const uint32_t corner[4] = {GPR_U32(ctx, 4), GPR_U32(ctx, 5), GPR_U32(ctx, 6), GPR_U32(ctx, 7)};
            uint32_t kept[4][2];
            for (int i = 0; i < 4; ++i)
                for (uint32_t axis = 0; axis < 2; ++axis)
                    kept[i][axis] = FAST_READ32(corner[i] + axis * 4u);
            for (int left = 0; left < 4; left += 2)
                for (uint32_t axis = 0; axis < 2; ++axis) // x and y: the edges are level
                {
                    const float a = std::bit_cast<float>(kept[left][axis]), b = std::bit_cast<float>(kept[left + 1][axis]);
                    const float middle = (a + b) * 0.5f, half = (b - a) * 0.5f * sx;
                    FAST_WRITE32(corner[left] + axis * 4u, std::bit_cast<uint32_t>(middle - half));
                    FAST_WRITE32(corner[left + 1] + axis * 4u, std::bit_cast<uint32_t>(middle + half));
                }
            ++g_quads;
            core::hook::callWhole(g_polySite, g_origPoly, rdram, ctx, runtime);
            for (int i = 0; i < 4; ++i)
                for (uint32_t axis = 0; axis < 2; ++axis)
                    FAST_WRITE32(corner[i] + axis * 4u, kept[i][axis]);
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
        if (sa_env::off("SA_SKY_WIDE"))
            g_wide = false;
        if ((g_origPoly = runtime.lookupFunction(kFnSkyPoly)))
            runtime.replaceFunction(kFnSkyPoly, &skyPoly);
        std::fprintf(stderr, "[skysprites] sky colour to the edges of the wide view: %s\n",
                     g_origPoly ? (g_wide ? "on" : "off (SA_SKY_WIDE=0)") : "not hooked");
        ps2control::addCommand("skysprites", [](const std::string &args, ps2control::Reply reply) {
            if (args == "wide 0" || args == "wide 1")
                g_wide = args.back() == '1';
            else if (!args.empty() && (args[0] == '0' || args[0] == '1'))
                g_on = args[0] == '1';
            reply("ok skysprites=" + std::to_string(g_on ? 1 : 0) + " calls=" + std::to_string(g_calls) +
                  " wide=" + std::to_string(g_wide ? 1 : 0) + " quads=" + std::to_string(g_quads));
        });
    }
}
