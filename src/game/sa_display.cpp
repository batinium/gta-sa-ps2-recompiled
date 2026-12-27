// [sa] The 3D view in a picture wider (Hor+) or narrower (Vert+) than 4:3.
//
// The host shows the game's 640x448 frame at the display aspect (present::displayAspect, `display.aspect` / Match window)
// and squeezes the 2D (HUD, sprites) back to its 4:3 shape. The 3D view is the game's own: every frame
// DoRWStuffStartOfFrame (0x245F00, and its three variants in 0x246610) calls CDraw::CalculateAspectRatio (0x1130D0:
// 16:9 with the pause menu's Widescreen on, 5:4 while the camera's cinematic bars are up, else 4:3, kept in CDraw's
// aspect $gp+0xFC) and then CameraSize (0x111F50) with the view window's half width tan(FOV / 2) in f12 and that aspect
// in f13 (half height = f12 / f13). Nothing there knew the display aspect, so a wide picture showed the 4:3 view
// stretched across (1.68 times too wide at 2420x1080; with the menu's Widescreen on the 16:9 view, 1.26 times).
//
// With a display aspect other than 4:3 (widening w = aspect / (4/3)):
//  * CalculateAspectRatio: the menu's 16:9 is taken back to 4:3 (the host's widening replaces it; the cinematic 5:4
//    stays), so the game's own screen maths (sprites, coronas, aiming) keep their 4:3 frame, which the host squeezes.
//  * CameraSize, from the four start-of-frame calls only: half width x max(w, 1), aspect x w, so the half height stays
//    the 4:3 view's above 4:3 (Hor+: more to the sides) and grows by 1 / w below it (Vert+: more above and below).
//  * CCamera::CalculateDerivedValues (0x21EDB0): its frustum planes (IsSphereVisible: square, at FOV / 2 from the
//    middle) are built for a FOV widened to max(w, 1 / w) times the half width, so nothing in the wider view is culled.
//    CDraw's FOV (0x664B80) is put back right after; the LOD distances (70 / FOV) do not change.
// At 4:3 nothing changes (the menu's Widescreen still gives its anamorphic 16:9 view, as on the PS2).
// SA_HORPLUS=0 / `horplus 0`: the game's view as before (stretched).
// The cinematic bars (Display > Cutscene black bars, SA_CUTSCENE_BARS, off by default): CCamera::DrawBordersForWideScreen
// (0x21A800, while the camera's kCameraBars is set) fills 0..45 and 367..448 black over a finished full picture. Off leaves out
// the two fills only: the flag, the 5:4 view above and everything else that asks for the flag stay as they are.
// The CameraSize and CalculateDerivedValues hooks are shared with Bully: src/core/rw/widescreen (Width::Display, the addresses
// handed in below). CalculateAspectRatio, the switch and the `horplus` command are San Andreas' own and stay here.
#include "game/sa_display.h"
#include "game/sa_addr.h" // [sa] game addresses (cleanup F1: the named constants of this file)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "core/rw/widescreen.h" // [sa] the CameraSize / planes hooks, shared with Bully
#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>

namespace gtasa::display
{
    namespace
    {
        // kFnCalcAspect, kFnCameraSize, kFnDerived, kDrawFov, kDegToRad, kRaFrameStart: src/game/sa_addr.h
        using namespace ::gtasa::addr::worldrender::display;
        using ::gtasa::addr::kDrawAspect; // CDraw's aspect ($gp + 0xFC)

        PS2Runtime::RecompiledFunction g_origAspect = nullptr;
        PS2Runtime::RecompiledFunction g_origBorders = nullptr;
        std::atomic<bool> g_on{true};
        std::atomic<bool> g_bars{false};
        std::atomic<uint32_t> g_menuWide{0};

        float rdf(const uint8_t *rdram, uint32_t a)
        {
            float f;
            std::memcpy(&f, rdram + a, 4);
            return f;
        }
        void wrf(uint8_t *rdram, uint32_t a, float f) { std::memcpy(rdram + a, &f, 4); }

        // the display's widening over 4:3 (1 when off or at 4:3)
        float widening()
        {
            if (!g_on.load(std::memory_order_relaxed))
                return 1.0f;
            const float w = std::clamp(present::displayAspect(true), 0.5f, 4.0f) / (4.0f / 3.0f);
            return std::fabs(w - 1.0f) < 1e-3f ? 1.0f : w;
        }

        PS2_GUEST_CC void calcAspect(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_origAspect(rdram, ctx, runtime);
            if (widening() == 1.0f)
                return;
            const float a = rdf(rdram, kDrawAspect);
            if (std::fabs(a - 16.0f / 9.0f) < 1e-3f)
            {
                wrf(rdram, kDrawAspect, 4.0f / 3.0f);
                ctx->f[0] = 4.0f / 3.0f;
                g_menuWide.fetch_add(1, std::memory_order_relaxed);
            }
        }

        // CCamera::DrawBordersForWideScreen(camera a0)
        PS2_GUEST_CC void drawBorders(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_bars.load(std::memory_order_relaxed))
            {
                g_origBorders(rdram, ctx, runtime);
                return;
            }
            // what it does besides the bars: the camera's blur strength of a scene
            const uint32_t camera = GPR_U32(ctx, 4);
            const uint32_t kind = FAST_READ32(camera + kCameraBlurType);
            if (kind == 0u || kind == 2u)
                FAST_WRITE32(camera + kCameraBlurAlpha, 80u);
            ctx->pc = GPR_U32(ctx, 31);
        }
    }

    void setCutsceneBars(bool on) { g_bars.store(on, std::memory_order_relaxed); }

    void install(PS2Runtime &runtime)
    {
        g_origBorders = runtime.lookupFunction(kFnDrawBorders);
        if (!g_origBorders || !runtime.replaceFunction(kFnDrawBorders, &drawBorders))
            std::fprintf(stderr, "[display] cutscene black bars: not hooked, always drawn\n");
        if (sa_env::off("SA_HORPLUS"))
            g_on = false;
        g_origAspect = runtime.lookupFunction(kFnCalcAspect);
        core::rw::widescreen::Game view;
        view.cameraSize = kFnCameraSize;
        view.cameraSizeOriginal = runtime.lookupFunction(kFnCameraSize);
        view.frameCalls = kRaFrameStart; // the four start-of-frame calls
        view.frameCallCount = std::size(kRaFrameStart);
        view.width = core::rw::widescreen::Width::Display; // the game asks for 4:3 (CalculateAspectRatio below): Hor+ / Vert+
        view.planes = kFnDerived; // every call
        view.planesOriginal = runtime.lookupFunction(kFnDerived);
        view.fov = kDrawFov;
        view.degToRad = kDegToRad;
        view.fovAbove = 170.0f;
        view.fovMost = 170.0f;
        view.widening = &widening;
        const bool ok = g_origAspect && view.cameraSizeOriginal && view.planesOriginal;
        if (ok)
        {
            runtime.replaceFunction(kFnCalcAspect, &calcAspect);
            core::rw::widescreen::install(runtime, view);
        }
        std::fprintf(stderr, "[display] 3D view follows the display aspect (Hor+ / Vert+): %s\n",
                     ok ? (g_on ? "on" : "off (SA_HORPLUS=0)") : "not hooked");
        ps2control::addCommand("horplus", [](const std::string &args, ps2control::Reply reply) {
            if (!args.empty() && (args[0] == '0' || args[0] == '1'))
                g_on = args[0] == '1';
            float sx = 1.0f, sy = 1.0f;
            core::rw::widescreen::viewScale(sx, sy);
            const core::rw::widescreen::Counts n = core::rw::widescreen::counts();
            char t[192];
            std::snprintf(t, sizeof(t), "ok horplus=%d widening=%.3f sx=%.3f sy=%.3f size_calls=%u menu16x9=%u derived=%u", g_on ? 1 : 0,
                          widening(), sx, sy, n.sizeCalls, g_menuWide.load(), n.planeCalls);
            reply(t);
        });
    }
}
