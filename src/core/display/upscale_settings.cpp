// Upscaling for both games (upscale_settings.h, docs/UPSCALING.md).
#include "core/display/upscale_settings.h"

#include "core/host.h"
#include "render/upscaler.h"
#include "runtime/gs/gs_hw.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/settings_rows.h" // settings::Rows

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace core::upscale
{
    namespace
    {
        std::atomic<int> g_mvView{0}; // `upscale mv`: the motion vectors shown (they are made for it with any upscaler)
        // DLSS's HUD after the upscaler (gsHwSetHudless; SA_DLSS_HUD=0 / `upscale hud 0`: the HUD upscaled with the picture)
        std::atomic<bool> g_hudAfter{sa_env::defaultOn("SA_DLSS_HUD")};
        std::atomic<bool> g_frameGenInputs{false}; // the game's frame generation needs the motion vectors and the HUD-less copy
        std::atomic<bool> g_large{false};          // the picture is enlarged more than one and a half times

        // the GS renderer's motion vectors, depth copy and jitter (gsHwSetMotion): with a temporal upscaler, for the view, or for
        // frame generation with any upscaler (its depth and motion vectors; no jitter unless the upscaler is temporal)
        void applyMotion(rhi::UpscalerKind k)
        {
            const bool temporal = rhi::upscalerTemporal(k);
            // the jitter's sequence: 8 phases up to 1.5x (67 %), 16 beyond (each output pixel sees enough of the input's)
            const int phases = g_large.load() ? 16 : 8;
            const bool vectors = temporal || g_mvView.load() || g_frameGenInputs.load();
            const bool jitter = temporal && core::host::upscaleJitters(k);
            gsHwSetMotion((vectors ? GsHwMotionVectors : 0) | (jitter ? GsHwMotionJitter : 0), phases);
        }

        // the presenter's upscaler and the GS renderer's hand-over at the frame's size go together. Frame generation (any upscaler)
        // needs the same hand-over as DLSS: the picture at the frame's size with its depth, motion and HUD-less copy
        void applyKind(rhi::UpscalerKind k)
        {
            const bool fg = g_frameGenInputs.load();
            render::upscale::setKind(k);
            render::upscale::setFrameGenInputs(fg);
            gsHwSetDisplayAtFrameSize(k != rhi::UpscalerKind::None || fg);
            // the HUD after the upscaler for DLSS / MetalFX temporal (the accumulated history stays HUD-free), and for frame generation
            gsHwSetHudless((k == rhi::UpscalerKind::Dlss || k == rhi::UpscalerKind::MetalFxTemporal || fg) && g_hudAfter.load());
            applyMotion(k);
        }

        // render::upscale's motion source: the GS renderer's inputs for the picture it handed over (docs/UPSCALING.md)
        bool motionInputs(const rhi::Texture *picture, float scale, rhi::UpscaleInputs &in, uint64_t &serial)
        {
            if (const bool large = scale > 1.55f; large != g_large.load()) // the jitter's sequence follows the enlargement
            {
                g_large.store(large);
                applyMotion(render::upscale::kind());
            }
            GsHwMotionFrame m;
            if (!gsHwMotionFrame(m) || m.color != picture || !m.motion || !m.depth)
                return false; // a picture without 3D
            in.depth = m.depth;
            in.motion = m.motion;
            in.jitterX = m.jitterX;
            in.jitterY = m.jitterY;
            in.motionScaleX = in.motionScaleY = 1.0f; // target pixels, current -> previous, y down: MetalFX's own convention
            in.depthReversed = true;
            in.reset = m.reset;
            // the camera from the native projection (gs_hw.cpp motionCamera; DLSS's near / far / field of view)
            in.haveCamera = m.haveCamera;
            in.nearPlane = m.nearPlane, in.farPlane = m.farPlane, in.fovY = m.fovY;
            in.aspect = m.height ? static_cast<float>(m.width) / static_cast<float>(m.height) : in.aspect;
            in.hudless = m.hudless; // the picture before its HUD (null unless gsHwSetHudless)
            serial = m.serial;
            return true;
        }

        void command(const std::string &args, ps2control::Reply reply)
        {
            std::string verb = args, rest;
            if (const size_t sp = args.find(' '); sp != std::string::npos)
            {
                verb = args.substr(0, sp);
                rest = args.substr(sp + 1);
            }
            if (verb == "sharp" && !rest.empty())
                useSharpness(std::atoi(rest.c_str()));
            else if (verb == "pct" && !rest.empty())
                core::host::setRenderPercent(std::atoi(rest.c_str()));
            else if (verb == "time" && !rest.empty())
                render::upscale::setTiming(rest[0] != '0');
            else if (verb == "mv" && !rest.empty()) // the motion vectors shown: mv 0|1|2 [pixels for full colour]
            {
                const int mode = std::atoi(rest.c_str());
                const size_t sp = rest.find(' ');
                g_mvView.store(mode);
                gsHwSetMotionView(mode, sp != std::string::npos ? static_cast<float>(std::atof(rest.c_str() + sp + 1)) : 16.0f);
                applyMotion(render::upscale::kind());
            }
            else if (verb == "hud" && !rest.empty()) // DLSS's HUD after the upscaler 0|1
            {
                g_hudAfter.store(rest[0] != '0');
                handOverAgain();
            }
            else if (verb == "mvstat") // the next motion frame read back (mv_moving_pct ... in the next reply)
                gsHwAskMotionStats();
            else if (verb == "jsign" && !rest.empty()) // TEST ONLY: DLSS's jitter sign, jsign <sx> [<sy>] (rhi/upscale.h)
            {
                const float sx = static_cast<float>(std::atof(rest.c_str()));
                const size_t sp = rest.find(' ');
                rhi::setDlssJitterSign(sx, sp != std::string::npos ? static_cast<float>(std::atof(rest.c_str() + sp + 1)) : sx);
            }
            else if (core::host::upscaleVerb(verb, rest)) // the game's own (San Andreas: frame generation)
            {
            }
            else if (!verb.empty())
            {
                rhi::UpscalerKind k;
                if (rhi::upscalerFromName(verb.c_str(), k))
                    useUpscaler(k);
                else if (verb[0] >= '0' && verb[0] <= '9')
                    useUpscalerValue(std::atoi(verb.c_str()));
                else
                    return reply("error " + core::host::upscaleUsage());
            }
            float sx = 1.0f, sy = 1.0f;
            rhi::dlssJitterSign(sx, sy);
            char js[48] = "";
            if (render::upscale::kind() == rhi::UpscalerKind::Dlss || render::upscale::kind() == rhi::UpscalerKind::MetalFxTemporal)
                // the jitter sign in use (TEST switch; MetalFX: times SA_MFX_JITTER_SIGN)
                std::snprintf(js, sizeof(js), " dlss_jsign=%g,%g", static_cast<double>(sx), static_cast<double>(sy));
            // the HUD-less snapshots; the game's own words after them
            std::string extra = " render_pct=" + std::to_string(gsHwRenderPercent()) + js + " " + gsHwMotionReport();
            uint64_t shots = 0, shown = 0;
            gsHwHudlessStats(shots, shown);
            char hud[96];
            std::snprintf(hud, sizeof(hud), " dlss_hud=%d hudless_shots=%llu hudless_shown=%llu", g_hudAfter.load() ? 1 : 0,
                          static_cast<unsigned long long>(shots), static_cast<unsigned long long>(shown));
            extra += hud;
            extra += core::host::upscaleReport();
            reply(render::upscale::report(extra));
        }
    }

    void useUpscaler(rhi::UpscalerKind kind) { applyKind(kind); }
    void useUpscalerValue(int v)
    {
        rhi::UpscalerKind k = static_cast<rhi::UpscalerKind>(v);
        if (std::string(rhi::upscalerName(k)) == "?")
            k = rhi::UpscalerKind::None;
        applyKind(k);
    }
    void useSharpness(int percent) { render::upscale::setSharpness(static_cast<float>(percent) / 100.0f); }
    void handOverAgain() { applyKind(render::upscale::kind()); }
    void setFrameGenWanted(bool needed) { g_frameGenInputs.store(needed); }
    bool hudAfterUpscale() { return g_hudAfter.load(); }

    void install()
    {
        render::upscale::setMotionSource(motionInputs);
        ps2control::addCommand("upscale", &command);
    }

    // dup-ok: the game-side settings row; tests/bully_settings is a stand-in that builds the same rows for the test
    settings::Spec upscalerSpec(const settings::Rows &page)
    {
        std::vector<settings::Choice> kinds = {{"Off (bilinear)", 0}, {"FSR 1 (sharp)", 1}};
#if defined(__APPLE__)
        kinds.push_back({"MetalFX", 2});
        kinds.push_back({"MetalFX temporal", 3}); // jittered 3D + motion vectors + depth, accumulated over frames
#endif
#if defined(SA_HAVE_STREAMLINE) // a Windows build with SA_STREAMLINE: NVIDIA DLSS on the Vulkan renderer (docs/UPSCALING.md "DLSS")
        kinds.push_back({"DLSS (NVIDIA RTX, Vulkan)", 10});
#endif
        const char *kUpscalerHelp =
                              "How a smaller picture is enlarged to the window."
#if defined(SA_HAVE_STREAMLINE)
                              " DLSS: NVIDIA's, from several frames like MetalFX temporal; an NVIDIA RTX card and the Vulkan "
                              "renderer only. At Render resolution 100 % it runs as DLAA (anti-aliasing only, no enlarging). "
                              "It loads when the game starts with DLSS (or DLSS Frame generation) chosen: choosing it later "
                              "takes effect at the next start (until then FSR 1 runs)."
#endif
                              ;
        settings::Spec up = page.spec("display.upscaler", "Upscaler", kUpscalerHelp, settings::Type::Choice, 0, "SA_UPSCALE");
        up.choices = kinds;
        up.onChange = [](int v) { useUpscalerValue(v); };
#if defined(SA_HAVE_STREAMLINE)
        up.helpExtra = [] { // why DLSS is not running, when it was chosen
            const std::string why = render::upscale::whyNot(rhi::UpscalerKind::Dlss);
            return why.empty() ? std::string() : "DLSS is not running: " + why + ".";
        };
#endif
        return up;
    }

    // dup-ok: the game-side settings row; tests/bully_settings is a stand-in that builds the same rows for the test
    settings::Spec sharpnessSpec(const settings::Rows &page)
    {
        settings::Spec s = page.spec("display.upscale_sharpness", "Upscaler sharpness",
                                     "How much the upscaler sharpens the enlarged picture (0 % none). Only with an "
                                     "upscaler on.",
                                     settings::Type::Integer, 80, "SA_UPSCALE_SHARP");
        s.min = 0;
        s.max = 100;
        s.format = "%d%%";
        s.onChange = [](int v) { useSharpness(v); };
        return s;
    }

    void registerSettings()
    {
        const settings::Rows imageUpscaling{"Image", "Upscaling"}; // util/settings_rows.h
        settings::add(upscalerSpec(imageUpscaling));
        settings::Spec s = sharpnessSpec(imageUpscaling);
        settings::add(s);

        s = imageUpscaling.spec("display.render_pct", "Render resolution",
                                "Lower is faster and softer.",
                                settings::Type::Choice, 100, "SA_RENDER_PCT");
        s.choices = {{"100 %", 100}, {"85 %", 85}, {"77 % (ultra quality)", 77}, {"67 % (quality)", 67},
                     {"59 % (balanced)", 59}, {"50 % (performance)", 50}};
        s.locked = [] { return settings::value("display.scale") != 0; };
        s.lockedValue = 100;
        s.lockedNote = "Greyed because Render scale (Graphics > Quality and speed) has a fixed size now. The row below makes it follow the "
                       "window or screen and sets 67 %.";
        s.onChange = [](int v) { gsHwSetRenderPercent(v); };
        settings::add(s);

        // one step to a lighter picture (frame generation at a big window, or any slow GPU): never done by itself
        s = imageUpscaling.spec("display.render_suggest", "Render at 67 % of the window",
                                "Draws at 67 % and enlarges. Much faster, a little softer.",
                                settings::Type::Action);
        s.button = "Apply";
        s.onChange = [](int) {
            settings::set("display.scale", 0);
            settings::set("display.render_pct", 67);
            core::host::sayNotice("Render scale: Match window, Render resolution: 67 %");
        };
        settings::add(s);
    }
}
