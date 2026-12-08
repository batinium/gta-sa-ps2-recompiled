// [sa] Upscaling (docs/UPSCALING.md): the F2 rows and the `upscale` command over render/upscaler.h (the presenter's
// upscaler) and gsHwSetRenderPercent (the native frame's render resolution). Everything is off by default: Upscaler Off
// draws the picture as before, render resolution 100 % keeps the frame at the window's size.
#include "game/sa_upscale.h"

#include "game/sa_timing.h"
#include "game/sa_trainer.h" // notify // [sa] P3: the frame cap as frame generation's target
#include "platform/platform.h" // [sa] P3: displayRefreshHz ("Match display")
#include "render/presenter.h" // [sa] P3: DLSS Frame Generation (present::setDlssFrameGen / dlssFrameGenStatus)
#include "render/upscaler.h"
#include "runtime/gs/gs_hw.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h" // settings::Rows

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace gtasa::upscale
{
    namespace
    {
        std::atomic<int> g_mvView{0}; // `upscale mv`: the motion vectors shown (they are made for it with any upscaler)
        // [sa] P3: DLSS's HUD after the upscaler (gsHwSetHudless; SA_DLSS_HUD=0 / `upscale hud 0`: the HUD upscaled with the picture)
        std::atomic<bool> g_dlssHud{sa_env::defaultOn("SA_DLSS_HUD")};
        std::atomic<int> g_frameGen{0};      // [sa] P3: display.framegen (0 off, 2..4)
        std::string g_frameGenWhy;           // [sa] P3: why another in-between mechanism was turned off (the `upscale` reply)
        std::string g_fgShot;                // [sa] M1: the last `upscale fgshot`'s size, or "none"


        // [sa] the GS renderer's motion vectors, depth copy and jitter (gsHwSetMotion): with a temporal upscaler, for the view, or
        // for DLSS frame generation with any upscaler (its depth and motion vectors; no jitter unless the upscaler is temporal)
        void applyMotion(rhi::UpscalerKind k, float scale)
        {
            const bool temporal = rhi::upscalerTemporal(k);
            // the jitter's sequence: 8 phases up to 1.5x (67 %), 16 beyond (each output pixel sees enough of the input's)
            const int phases = scale > 1.55f ? 16 : 8;
            const bool vectors = temporal || g_mvView.load() || g_frameGen.load() != 0;
            gsHwSetMotion((vectors ? GsHwMotionVectors : 0) | (temporal ? GsHwMotionJitter : 0), phases);
        }

        // the presenter's upscaler and the GS renderer's hand-over at the frame's size go together. [sa] DLSS frame generation
        // (any upscaler) needs the same hand-over as DLSS: the picture at the frame's size with its depth, motion and HUD-less copy
        void applyKind(rhi::UpscalerKind k)
        {
            const bool fg = g_frameGen.load() != 0;
            render::upscale::setKind(k);
            render::upscale::setFrameGenInputs(fg);
            gsHwSetDisplayAtFrameSize(k != rhi::UpscalerKind::None || fg);
            // [sa] P3: the HUD after the upscaler for DLSS / MetalFX temporal (the accumulated history stays HUD-free), and for frame generation
            gsHwSetHudless((k == rhi::UpscalerKind::Dlss || k == rhi::UpscalerKind::MetalFxTemporal || fg) && g_dlssHud.load());
            applyMotion(k, 1.5f);
        }

        // render::upscale's motion source: the GS renderer's inputs for the picture it handed over (docs/UPSCALING.md)
        bool motionInputs(const rhi::Texture *picture, float scale, rhi::UpscaleInputs &in, uint64_t &serial)
        {
            static float lastScale = 0.0f;
            if ((scale > 1.55f) != (lastScale > 1.55f)) // the jitter's sequence follows the enlargement
                applyMotion(render::upscale::kind(), scale);
            lastScale = scale;
            GsHwMotionFrame m;
            if (!gsHwMotionFrame(m) || m.color != picture || !m.motion || !m.depth)
                return false;
            in.depth = m.depth;
            in.motion = m.motion;
            in.jitterX = m.jitterX;
            in.jitterY = m.jitterY;
            in.motionScaleX = in.motionScaleY = 1.0f; // target pixels, current -> previous, y down: MetalFX's own convention
            in.depthReversed = true;
            in.reset = m.reset;
            // [sa] the camera from the native projection (gs_hw.cpp motionCamera; DLSS's near / far / field of view)
            in.haveCamera = m.haveCamera;
            in.nearPlane = m.nearPlane, in.farPlane = m.farPlane, in.fovY = m.fovY;
            in.aspect = m.height ? static_cast<float>(m.width) / static_cast<float>(m.height) : in.aspect;
            in.hudless = m.hudless; // [sa] P3: the picture before its HUD (null unless gsHwSetHudless)
            serial = m.serial;
            return true;
        }

        void setKindValue(int v)
        {
            rhi::UpscalerKind k = static_cast<rhi::UpscalerKind>(v);
            if (std::string(rhi::upscalerName(k)) == "?")
                k = rhi::UpscalerKind::None;
            applyKind(k);
        }
    }

    // ---- [sa] P3: DLSS Frame Generation (docs/UPSCALING.md "DLSS Frame Generation") -----------------------------------
    int frameGenMultiplier() { return g_frameGen.load(); }

    // The frame cap is what the display shows: with frame generation the real frames are limited to cap / multiplier through
    // Reflex (its frameLimitUs), so 120 + 2x = 60 real -> 120 shown. "Match display" uses the display mode's refresh rate x
    // kMatchDisplayFactor. Unlimited: no limit (the refresh rate SDL reports can be the idle rate of a Dynamic Refresh Rate
    // panel, 60 on this PC's 240 Hz one: a limit from it would hold the real frames at 15 with 4x).
    void applyFrameLimit()
    {
        const int m = g_frameGen.load();
        uint32_t us = 0;
        if (m >= 2)
        {
            const int cap = settings::value("display.frame_cap");
            const double hz = platform::displayRefreshHz();
            const double shown = cap > gtasa::timing::kCapMatchDisplay ? cap
                                 : cap == gtasa::timing::kCapMatchDisplay && hz > 1.0 ? hz * gtasa::timing::kMatchDisplayFactor
                                                                                       : 0.0;
            if (shown > 1.0)
                us = static_cast<uint32_t>(1e6 / (shown / m));
#if defined(__APPLE__)
            // [sa] M1: Metal holds the real frames with a wait in present(), which also holds the host loop that drives the game's
            // frames; below 30 real frames a second that costs more than it gains (cap 30 with 2x: 8 real frames, game at 22 fps,
            // measured). Such a cap leaves the real frames to the game's own cap (30 at the least): shown = 2 x that
            if (us > 34000)
            {
                us = 0;
                g_frameGenWhy = "frame cap below 60 with frame generation: the real frames stay at the game's own cap (30 at least)";
            }
            else if (g_frameGenWhy.rfind("frame cap below 60", 0) == 0)
                g_frameGenWhy.clear();
#endif
        }
        else if (g_frameGenWhy.rfind("frame cap below 60", 0) == 0)
            g_frameGenWhy.clear();
        present::setReflexFrameLimitUs(us);
    }

    void frameInterpChanged(bool on)
    {
        if (on && g_frameGen.load() != 0)
        {
            g_frameGenWhy = "frame interpolation turned on: DLSS frame generation off (one in-between mechanism at a time)";
            std::fprintf(stderr, "[upscale] %s\n", g_frameGenWhy.c_str());
            settings::set("display.framegen", 0);
        }
    }

    namespace
    {
        // [sa] the window's back buffer in pixels (0 without a device): frame generation's cost grows with it (the interpolation runs at this size)
        void outputSize(uint32_t &w, uint32_t &h)
        {
            w = h = 0;
            if (const rhi::Device *dev = present::device())
                dev->backbufferSize(w, h);
        }
        [[maybe_unused]] constexpr uint32_t kBigOutputWidth = 2500; // a Retina window or larger: the MetalFX interpolation is a heavy GPU job here
        [[maybe_unused]] bool bigOutput()
        {
            uint32_t w, h;
            outputSize(w, h);
            return w >= kBigOutputWidth;
        }
        [[maybe_unused]] const char *const kBigOutputHint =
            "At this window size frame generation costs a lot of GPU (it works at the window's size). If the screen shows fewer frames than "
            "without it: Render resolution 67 % makes the game itself faster (the row \"Match window and 67 %\" in F2 > Display > Upscaling "
            "sets it), a smaller window makes frame generation cheaper.";
    }

    void frameGenWatch()
    {
        static int skip = 0;
        if (g_frameGen.load() == 0 || (++skip & 15) != 0) // a few times a second is enough
            return;
        const rhi::FrameGenStatus st = present::dlssFrameGenStatus();
        if (!st.unaffordable)
            return;
        const std::string msg = "Frame generation turned off: " + st.why + ". Lower the window / render size or keep it off on this device.";
        std::fprintf(stderr, "[upscale] %s\n", msg.c_str());
        settings::set("display.framegen", 0); // onChange: the device, the motion path and the frame limit follow
        gtasa::trainer::notify(msg);
    }

    bool frameGenFps(double &shown, double &real, int &multiplier, const char *&name)
    {
        const rhi::FrameGenStatus st = present::dlssFrameGenStatus();
        // [sa] M1: while frame generation is loaded the counter shows the frames the screen gets (shownFps counts every presented picture,
        // generated or not), also in a moment it does not generate: never the game's own held rate (half of it)
        if (!(st.running || st.loaded) || st.shownFps <= 0.0)
            return false;
        shown = st.shownFps, real = st.realFps, multiplier = st.multiplier, name = st.name;
        return true;
    }

    void registerSettings()
    {
        const settings::Rows imageUpscaling{"Image", "Upscaling"}; // util/settings_rows.h
        std::vector<settings::Choice> kinds = {{"Off (bilinear)", 0}, {"FSR 1 (sharp)", 1}};
#if defined(__APPLE__)
        kinds.push_back({"MetalFX", 2});
        kinds.push_back({"MetalFX temporal", 3}); // [sa] jittered 3D + motion vectors + depth, accumulated over frames
#endif
#if defined(SA_HAVE_STREAMLINE) // [sa] a Windows build with SA_STREAMLINE: NVIDIA DLSS on the Vulkan renderer (docs/UPSCALING.md "DLSS")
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
        settings::Spec up = imageUpscaling.spec("display.upscaler", "Upscaler", kUpscalerHelp, settings::Type::Choice, 0, "SA_UPSCALE");
        up.choices = kinds;
        up.onChange = [](int v) { setKindValue(v); };
#if defined(SA_HAVE_STREAMLINE)
        up.helpExtra = [] { // [sa] why DLSS is not running, when it was chosen
            const std::string why = render::upscale::whyNot(rhi::UpscalerKind::Dlss);
            return why.empty() ? std::string() : "DLSS is not running: " + why + ".";
        };
#endif
        settings::add(up);
#if defined(SA_HAVE_STREAMLINE) || defined(__APPLE__) // [sa] P3 / M1: Frame generation, Display > Pacing beside Frame interpolation
        {
            const settings::Rows displayPacing{"Display", "Pacing"};
#if defined(SA_HAVE_STREAMLINE)
            settings::Spec fg = displayPacing.spec(
                "display.framegen", "Frame generation",
                "NVIDIA DLSS Frame Generation: the graphics card makes 1, 2 or 3 pictures between each two the game drew (2x, 3x, 4x "
                "the frames shown; 3x and 4x need an RTX 50 card). Works with any upscaler (Off, FSR 1, DLSS); needs an NVIDIA RTX card "
                "and the Vulkan renderer; turning it on needs a restart. Best when the real frame rate is 60 or more: the game still reacts at the real rate (a little more "
                "input delay than without). The fixed multiplier only (the automatic one is D3D12 only). V-sync is off while frame "
                "generation runs (Vulkan has no V-sync with it). \"Game frame rate\" is then what the screen shows: the real frames are "
                "limited to it divided by the multiplier (\"Match display\" suits it best). Turns Frame interpolation off.",
                settings::Type::Choice, 0, "SA_FRAMEGEN");
            fg.choices = {{"Off", 0}, {"DLSS 2x", 2}, {"DLSS 3x", 3}, {"DLSS 4x", 4}};
            // [sa] any upscaler (Off, FSR 1, DLSS); the Vulkan renderer only (the one this run starts with: Renderer row or SA_RHI)
            fg.locked = [] { return !present::backendNeedsVulkanWindow(); };
            fg.lockedValue = 0;
            fg.lockedNote = "Needs the Vulkan renderer (Graphics > Renderer), then a restart.";
#else
            // [sa] M1: MetalFX frame interpolation (macOS 26 / iOS 26 or later, the Metal renderer): one picture between each two the game drew
            settings::Spec fg = displayPacing.spec(
                "display.framegen", "Frame generation",
                "Doubles the shown frames with MetalFX. Best at 45 fps or more.",
                settings::Type::Choice, 0, "SA_FRAMEGEN");
            fg.choices = {{"Off", 0}, {"MetalFX 2x", 2}};
            fg.locked = [] { return !present::frameGenAvailable(); };
            fg.lockedValue = 0;
            fg.lockedNote = "Needs macOS 26 / iOS 26 or later and the Metal renderer.";
#endif
            fg.onChange = [](int v) {
                // any renderer: the device runs it only where it can (DLSS-G: Vulkan with an RTX card; MetalFX: Metal, macOS 26)
                const int m = v >= 2 ? std::min(v, 4) : 0;
                g_frameGen.store(m);
                present::setDlssFrameGen(m);
                applyKind(render::upscale::kind()); // the motion path / HUD-less copy for frame generation
                if (m && settings::value("display.frame_interp") != 0)
                {
                    g_frameGenWhy = "frame generation on: frame interpolation off (one in-between mechanism at a time)";
                    std::fprintf(stderr, "[upscale] %s\n", g_frameGenWhy.c_str());
                    settings::set("display.frame_interp", 0);
                    gsHwSetFrameInterpolation(false);
                }
                if (m && render::upscale::frameGenCheck())
                    render::upscale::setFrameGenCheck(0); // the MetalFX check too
                static bool suggested = false; // [sa] once per run, only said: nothing is changed by itself
                if (m && !suggested && bigOutput() && settings::value("display.render_pct") == 100)
                {
                    suggested = true;
                    gtasa::trainer::notify(kBigOutputHint);
                }
                applyFrameLimit();
            };
            fg.helpExtra = [] {
                const rhi::FrameGenStatus st = present::dlssFrameGenStatus();
                if (g_frameGen.load() && !st.loaded)
                    return "Not running: " + (st.why.empty() ? std::string("it starts at the next start of the game") : st.why) + ".";
                if (st.loaded && st.maxMultiplier && g_frameGen.load() > st.maxMultiplier)
                    return "This computer makes up to " + std::to_string(st.maxMultiplier) + "x.";
                if (g_frameGen.load() && bigOutput() && settings::value("display.render_pct") == 100)
                    return std::string(kBigOutputHint);
                return std::string();
            };
            settings::add(fg);
        }
#endif

        settings::Spec s = imageUpscaling.spec("display.upscale_sharpness", "Upscaler sharpness",
                                               "How much the upscaler sharpens the enlarged picture (0 % none). Only with an "
                                               "upscaler on.",
                                               settings::Type::Integer, 80, "SA_UPSCALE_SHARP");
        s.min = 0;
        s.max = 100;
        s.format = "%d%%";
        s.onChange = [](int v) { render::upscale::setSharpness(v / 100.0f); };
        settings::add(s);

        s = imageUpscaling.spec("display.render_pct", "Render resolution",
                                "Used with Match window. Lower is faster and softer.",
                                settings::Type::Choice, 100, "SA_RENDER_PCT");
        s.choices = {{"100 %", 100}, {"85 %", 85}, {"77 % (ultra quality)", 77}, {"67 % (quality)", 67},
                     {"59 % (balanced)", 59}, {"50 % (performance)", 50}};
        s.locked = [] { return settings::value("display.scale") != 0; };
        s.lockedValue = 100;
        s.lockedNote = "Greyed because Render scale (F2 > Graphics > Quality) is not \"Match window\": the other scales draw at a fixed "
                       "multiple of 640x448 (the upscaler enlarges those too). The row \"Match window and 67 %\" below switches Render "
                       "scale to Match window and sets 67 % in one step.";
        s.onChange = [](int v) { gsHwSetRenderPercent(v); };
        settings::add(s);

        // [sa] one step to a lighter picture (frame generation at a big window, or any slow GPU): never done by itself
        s = imageUpscaling.spec("display.render_suggest", "Match window and 67 %",
                                "Draws at 67 % and enlarges. Much faster, a little softer.",
                                settings::Type::Action);
        s.button = "Apply";
        s.onChange = [](int) {
            settings::set("display.scale", 0);
            settings::set("display.render_pct", 67);
            gtasa::trainer::notify("Render scale: Match window, Render resolution: 67 %");
        };
        settings::add(s);
    }

    void installUpscaleCommand()
    {
        render::upscale::setMotionSource(motionInputs);
        ps2control::addCommand("upscale", [](const std::string &args, ps2control::Reply reply) {
            std::string verb = args, rest;
            if (const size_t sp = args.find(' '); sp != std::string::npos)
            {
                verb = args.substr(0, sp);
                rest = args.substr(sp + 1);
            }
            if (verb == "sharp" && !rest.empty())
                render::upscale::setSharpness(std::atoi(rest.c_str()) / 100.0f);
            else if (verb == "pct" && !rest.empty())
                gsHwSetRenderPercent(std::atoi(rest.c_str()));
            else if (verb == "time" && !rest.empty())
                render::upscale::setTiming(rest[0] != '0');
            else if (verb == "mv" && !rest.empty()) // [sa] the motion vectors shown: mv 0|1|2 [pixels for full colour]
            {
                const int mode = std::atoi(rest.c_str());
                const size_t sp = rest.find(' ');
                g_mvView.store(mode);
                gsHwSetMotionView(mode, sp != std::string::npos ? static_cast<float>(std::atof(rest.c_str() + sp + 1)) : 16.0f);
                applyMotion(render::upscale::kind(), 1.5f);
            }
            else if (verb == "fg" && !rest.empty()) // [sa] the frame generation check: generated pictures shown (docs/UPSCALING.md)
            {
                render::upscale::setFrameGenCheck(std::atoi(rest.c_str()));
                if (render::upscale::frameGenCheck() && settings::value("display.frame_interp") != 0)
                    settings::set("display.frame_interp", 0); // one in-between mechanism at a time: the game's own goes off
                if (render::upscale::frameGenCheck() && g_frameGen.load() != 0) // [sa] P3: and DLSS frame generation
                {
                    g_frameGenWhy = "the frame generation check turned on: DLSS frame generation off";
                    settings::set("display.framegen", 0);
                }
            }
            else if (verb == "fgshot" && !rest.empty()) // [sa] M1 (Metal, off-screen): the last generated picture as a PNG (checks only)
            {
                rhi::Device *dev = present::device();
                rhi::Texture *t = dev ? dev->frameGenOutput() : nullptr;
                std::vector<uint8_t> rgba, rgb;
                if (t && t->desc().format == rhi::Format::RGBA8)
                {
                    const uint32_t w = t->desc().width, h = t->desc().height;
                    rgba.resize(static_cast<size_t>(w) * h * 4);
                    if (dev->readTexture(*t, 0, 0, w, h, rgba.data()))
                    {
                        rgb.resize(static_cast<size_t>(w) * h * 3);
                        const bool bgra = dev->frameGenStatus().outputBgra; // a window's picture is BGRA (the drawable's order): red and blue swapped
                        for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i)
                        {
                            std::memcpy(&rgb[i * 3], &rgba[i * 4], 3);
                            if (bgra)
                                std::swap(rgb[i * 3], rgb[i * 3 + 2]);
                        }
                        platform::writePng(rest.c_str(), rgb.data(), static_cast<int>(w), static_cast<int>(h));
                        g_fgShot = std::to_string(w) + "x" + std::to_string(h);
                    }
                }
                else
                    g_fgShot = "none";
            }
            else if (verb == "hud" && !rest.empty()) // [sa] P3: DLSS's HUD after the upscaler 0|1
            {
                g_dlssHud.store(rest[0] != '0');
                applyKind(render::upscale::kind());
            }
            else if (verb == "framegen" && !rest.empty()) // [sa] P3: DLSS frame generation 0|2|3|4 (the setting)
                settings::set("display.framegen", std::atoi(rest.c_str()));
            else if (verb == "mvstat") // [sa] the next motion frame read back (mv_moving_pct ... in the next reply)
                gsHwAskMotionStats();
            else if (verb == "jsign" && !rest.empty()) // [sa] TEST ONLY: DLSS's jitter sign, jsign <sx> [<sy>] (rhi/upscale.h)
            {
                const float sx = static_cast<float>(std::atof(rest.c_str()));
                const size_t sp = rest.find(' ');
                rhi::setDlssJitterSign(sx, sp != std::string::npos ? static_cast<float>(std::atof(rest.c_str() + sp + 1)) : sx);
            }
            else if (!verb.empty())
            {
                rhi::UpscalerKind k;
                if (rhi::upscalerFromName(verb.c_str(), k))
                    applyKind(k);
                else if (verb[0] >= '0' && verb[0] <= '9')
                    setKindValue(std::atoi(verb.c_str()));
                else
                    return reply("error upscale [off|fsr1|metalfx|metalfx-temporal|fsr2|dlss|fsr3|xess|<n>] | sharp 0..100 | "
                                 "pct 25..100 | time 0|1 | mv 0|1|2 [px] | mvstat | fg 0|1 | jsign sx [sy] | hud 0|1 | framegen 0|2|3|4 | fgshot <png>");
            }
            float sx = 1.0f, sy = 1.0f;
            rhi::dlssJitterSign(sx, sy);
            char js[48] = "";
            if (render::upscale::kind() == rhi::UpscalerKind::Dlss || render::upscale::kind() == rhi::UpscalerKind::MetalFxTemporal)
                // [sa] the jitter sign in use (TEST switch; MetalFX: times SA_MFX_JITTER_SIGN)
                std::snprintf(js, sizeof(js), " dlss_jsign=%g,%g", static_cast<double>(sx), static_cast<double>(sy));
            // [sa] P3: the HUD-less snapshots and DLSS frame generation's state (fg_why last of these, spaces as _)
            std::string extra = " render_pct=" + std::to_string(gsHwRenderPercent()) + js + " " + gsHwMotionReport();
            uint64_t shots = 0, shown = 0;
            gsHwHudlessStats(shots, shown);
            const rhi::FrameGenStatus st = present::dlssFrameGenStatus();
            char fg[384];
            std::snprintf(fg, sizeof(fg), " dlss_hud=%d hudless_shots=%llu hudless_shown=%llu framegen_setting=%d fg_loaded=%d fg_running=%d fg_multiplier=%d "
                          "fg_max=%d fg_real_fps=%.1f fg_shown_fps=%.1f fg_frames=%llu fg_presented=%llu fg_status=%u fg_limit_us=%u",
                          g_dlssHud.load() ? 1 : 0, static_cast<unsigned long long>(shots), static_cast<unsigned long long>(shown), g_frameGen.load(),
                          st.loaded ? 1 : 0, st.running ? 1 : 0, st.multiplier, st.maxMultiplier, st.realFps, st.shownFps,
                          static_cast<unsigned long long>(st.frames), static_cast<unsigned long long>(st.presented), st.status, st.limitUs);
            extra += fg;
            if (!g_fgShot.empty())
                extra += " fgshot=" + g_fgShot;
            extra += " fg_diag=" + present::frameGenDiag();
            std::string why = !st.why.empty() ? st.why : g_frameGenWhy;
            if (why.empty() && g_frameGen.load() && !st.loaded) // [sa] chosen after the start: Streamline was not loaded
                why = "restart needed: DLSS frame generation loads when the game starts";
            for (char &ch : why)
                if (ch == ' ' || ch == '=')
                    ch = '_';
            if (!why.empty())
                extra += " fg_why=" + why;
            reply(render::upscale::report(extra));
        });
    }
}
