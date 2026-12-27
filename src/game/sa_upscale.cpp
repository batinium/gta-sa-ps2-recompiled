// [sa] Upscaling, San Andreas' part (docs/UPSCALING.md): frame generation (DLSS, MetalFX), Reflex, Low latency, the base frame
// rate guard, and the verbs / reply words of the `upscale` command that belong to them. The upscaler rows, the render resolution
// and the command itself are shared: core/display/upscale_settings.cpp.
#include "game/sa_upscale.h"

#include "core/display/upscale_settings.h"

#include "game/sa_lsfg.h"   // [sa] the base frame rate guard's hold on Lossless Scaling frame generation
#include "game/sa_timing.h"
#include "game/sa_trainer.h" // notify // [sa] P3: the frame cap as frame generation's target
#include "util/clock.h"      // nowSeconds
#include "platform/platform.h" // [sa] P3: displayRefreshHz ("Match display")
#include "render/presenter.h" // [sa] P3: DLSS Frame Generation (present::setDlssFrameGen / dlssFrameGenStatus)
#include "rhi/framegen_pace.h" // [sa] realLimitUs
#include "render/upscaler.h"
#include "runtime/gs/gs_hw.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/gametext.h"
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
        std::atomic<int> g_frameGen{0};      // [sa] P3: display.framegen (0 off, 2..4)
        std::string g_frameGenWhy;           // [sa] P3: why another in-between mechanism was turned off (the `upscale` reply)
        std::string g_fgShot;                // [sa] M1: the last `upscale fgshot`'s size, or "none"
        // [sa] AAA frame generation policy (docs/UPSCALING.md "Frame generation, the way shipping games do it")
        rhi::fgpace::BaseGuard g_guard;      // the base frame rate guard (display.framegen_min_fps)
        std::atomic<bool> g_held{false};     // the guard holds frame generation off now (the setting stays)
        std::atomic<uint32_t> g_outputLimitUs{0}; // the output limiter's interval for the real frames (0 none)
        std::string g_guardWhy;              // the guard's last message (the `upscale` reply)
        constexpr int kGuardWarn = 1000;     // display.framegen_min_fps: 1000 + N warns only (below N real fps), N auto-off, 0 no check

        // the multiplier in use: the setting, 0 while the guard holds frame generation off
        int effectiveMultiplier() { return g_held.load() ? 0 : g_frameGen.load(); }

        // [sa] A VRR (G-Sync / FreeSync) display: SA_VRR=1 / 0 says so; else the V-sync row's "Off, allow tearing (VRR)" is the player's
        // word for it (a refresh rate alone cannot tell a VRR panel: a Dynamic Refresh Rate panel reads 60 at idle)
        bool vrrDisplay()
        {
            if (const auto forced = sa_env::opt("SA_VRR"))
                return *forced;
            return settings::value("display.vsync") == 2;
        }
    }

    // ---- [sa] P3: DLSS Frame Generation (docs/UPSCALING.md "DLSS Frame Generation") -----------------------------------
    int frameGenMultiplier() { return g_frameGen.load(); }
    bool frameGenHeldOff() { return g_held.load(); }
    bool frameGenForcesVsyncOff()
    {
        static const bool ui = sa_env::defaultOn("SA_FG_VSYNC_UI");
        return ui && present::dlssFrameGenStatus().vsyncForcedOff;
    }
    double displayHzUsed() { return platform::displayRefreshHz(); }
    unsigned frameGenOutputLimitUs() { return g_outputLimitUs.load(); }

    // The frame cap is what the display shows: with frame generation the real frames are limited to cap / multiplier through
    // Reflex (its frameLimitUs), so 120 + 2x = 60 real -> 120 shown. "Match display" uses the display mode's refresh rate x
    // kMatchDisplayFactor. Unlimited: no limit (the refresh rate SDL reports can be the idle rate of a Dynamic Refresh Rate
    // panel, 60 on this PC's 240 Hz one: a limit from it would hold the real frames at 15 with 4x).
    void applyFrameLimit()
    {
        int m = effectiveMultiplier(); // [sa] 0 while the base frame rate guard holds frame generation off
#if defined(SA_HAVE_STREAMLINE)
        // [sa] chosen after the start (the plugin loads only at the start): nothing is generated, so nothing is limited for it
        if (m >= 2 && present::device() && !present::dlssFrameGenStatus().loaded)
            m = 0;
#endif
        uint32_t us = 0;
        uint32_t outLimit = 0;
        if (m >= 2)
        {
            // [sa] The cap counts the game's own (real) frames, so 60 with 2x / 3x / 4x is 60 real, 120 / 180 / 240 shown (before
            // 2026-12-09 it counted the shown ones: 30 / 20 / 15 real). SA_FG_CAP_REAL=0 = that old reading. Match display stays
            // the shown rate (the display's refresh split over the multiplier). rhi/framegen_pace.h realLimitUs (headless check)
            const int cap = settings::value("display.frame_cap");
            us = rhi::fgpace::realLimitUs(cap, platform::displayRefreshHz(), m, sa_env::defaultOn("SA_FG_CAP_REAL"),
                                          gtasa::timing::kMatchDisplayFactor);
#if !defined(__APPLE__)
            // [sa] The output limiter: the generator never presents above what the display shows. A VRR display: refresh - 3 fps shown
            // (real = that / multiplier), as shipping games do through Reflex's frameLimit; a fixed refresh with tearing (the Vulkan DLSS-G
            // present is immediate) is left alone; a refresh under 100 Hz is not trusted (Dynamic Refresh Rate). SA_FG_OUTPUT_LIMIT=0: off
            outLimit = rhi::fgpace::outputLimitUs(platform::displayRefreshHz(), vrrDisplay(), true, m, sa_env::defaultOn("SA_FG_OUTPUT_LIMIT"));
            us = rhi::fgpace::strictestLimitUs(us, outLimit);
#endif
#if defined(__APPLE__)
            // [sa] M1: Metal holds the real frames with a wait in present(), which also holds the host loop that drives the game's
            // frames; below 30 real frames a second that costs more than it gains (cap 30 with 2x: 8 real frames, game at 22 fps,
            // measured). Such a cap leaves the real frames to the game's own cap (30 at the least): shown = 2 x that. A cap of 30
            // itself too: the main loop's 60 Hz sleep came on top of that wait (19 real frames, measured)
            if (us > 33000)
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
        g_outputLimitUs.store(outLimit);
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
            "without it: Render resolution 67 % makes the game itself faster (the row \"Render at 67 % of the window\" in F2 > Display > Upscaling "
            "sets it), a smaller window makes frame generation cheaper.";
    }

    // [sa] The base frame rate guard: frame generation on a low real rate gives lag and artifacts. display.framegen_min_fps: 0 no check,
    // N > 0 frame generation goes off below N real fps (2 s) and comes back above 1.25 N (3 s), -N only warns. Not measured in a loading
    // screen, a movie, or while the window is not focused (the timers restart, the state is kept). SA_FG_BASE_GUARD=0: off.
    // The same guard holds Lossless Scaling's frame generation (Android) and MetalFX's, through the multiplier / the LSFG switch.
    namespace
    {
        void baseGuardUpdate()
        {
            static const bool envOn = sa_env::defaultOn("SA_FG_BASE_GUARD");
            const int setting = envOn ? settings::value("display.framegen_min_fps") : 0;
            const bool anyFg = g_frameGen.load() != 0 || settings::value("display.lsfg") != 0;
            const bool warnOnly = setting >= kGuardWarn; // display.framegen_min_fps: kGuardWarn + N = warn only
            const int minFps = anyFg ? (warnOnly ? setting - kGuardWarn : setting) : 0;
            const bool measuring = platform::windowFocused() && gtasa::trainer::playerReady();
            const bool was = g_guard.suppressed();
            const bool low = g_guard.update(sa_clock::nowSeconds(), gtasa::timing::gameFps(), minFps, measuring);
            const bool hold = low && !warnOnly;
            if (low != was)
            {
                const std::string back = std::to_string(static_cast<int>(rhi::fgpace::BaseGuard::reenableFps(minFps) + 0.5));
                std::string msg;
                if (!low)
                    msg = "Frame generation is back: the game runs above " + back + " real fps.";
                else if (!warnOnly)
                    msg = "The game runs below " + std::to_string(minFps) +
                          " real fps: frame generation is paused (at a low frame rate it lags and shows artifacts). It comes back by itself above " +
                          back + " fps.";
                else
                    msg = "The game runs below " + std::to_string(minFps) +
                          " real fps: frame generation adds lag and artifacts at this rate. Lower the graphics or turn frame generation off.";
                g_guardWhy = msg;
                std::fprintf(stderr, "[upscale] %s\n", msg.c_str());
                gtasa::trainer::notify(msg);
            }
            if (hold != g_held.load())
            {
                g_held.store(hold);
                present::setFrameGenHold(hold); // DLSS-G / MetalFX: paused, the setting (and the swapchain) stay
                applyFrameLimit();
                gtasa::lsfg::reapply(); // Lossless Scaling's switch follows
            }
        }
    }

    void frameGenWatch()
    {
        baseGuardUpdate();
        static int skip = 0;
        if (g_frameGen.load() == 0 || (++skip & 15) != 0) // a few times a second is enough
            return;
#if !defined(__APPLE__) // DLSS-G on Windows; MetalFX has its own pacing
        // [sa] A display under ~100 Hz cannot show 2x+ of a 60 real fps: the real frames settle at refresh / multiplier (60 Hz, 2x:
        // 30 real, measured in a 2026-12-09 capture: present every 33.3 ms). Said once per run; SA_FG_LOWHZ_HINT=0 = silent
        static bool hinted = !sa_env::defaultOn("SA_FG_LOWHZ_HINT");
        if (!hinted)
        {
            const double hz = platform::displayRefreshHz();
            if (hz > 1.0 && hz < 100.0)
            {
                hinted = true;
                const std::string msg = "Frame generation on a " + std::to_string(static_cast<int>(hz + 0.5)) +
                                        " Hz display: the screen cannot show more than that, so the game itself can drop to about half "
                                        "(feels laggy). Turn frame generation off here, or set Windows to the panel's full refresh rate "
                                        "(Dynamic Refresh Rate reads low); DLSS Super Resolution alone has no such limit.";
                std::fprintf(stderr, "[upscale] %s\n", msg.c_str());
                gtasa::trainer::notify(msg);
            }
        }
#endif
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
        if (!(st.running || st.loaded) || st.shownFps <= 0.0 || effectiveMultiplier() < 2) // [sa] none while it is off / held off
            return false;
        shown = st.shownFps, real = st.realFps, multiplier = st.multiplier, name = st.name;
        return true;
    }

    // [sa] Reflex, Low latency and the frame generation guard (docs/UPSCALING.md "Frame generation, the way shipping games do it")
    namespace
    {
        void registerLatencySettings()
        {
            const settings::Rows displayPacing{"Display", "Pacing"};
            settings::Spec s;
#if defined(SA_HAVE_STREAMLINE)
            // [sa] Reflex: its own setting, independent of frame generation (which forces at least On). Default On: loaded at the start on an
            // NVIDIA card with the Vulkan renderer (SA_REFLEX=0 / Off: nothing of it is loaded)
            s = displayPacing.spec("display.reflex", "NVIDIA Reflex",
                                   "Cuts the delay from input to picture on an NVIDIA card (the Vulkan renderer): the game's frames start only when "
                                   "the card can take them. On + Boost also keeps the card's clocks up. Frame generation forces at least On. "
                                   "Loads when the game starts: switching it on after a start needs a restart.",
                                   settings::Type::Choice, 1, "SA_REFLEX");
            s.choices = {{"Off", 0}, {"On", 1}, {"On + Boost", 2}};
            s.onChange = [](int v) { present::setReflexMode(v); };
            s.locked = [] { return !present::backendNeedsVulkanWindow(); };
            s.lockedValue = 0;
            s.lockedNote = "Needs the Vulkan renderer (Graphics > Advanced > Renderer) on an NVIDIA card.";
            s.helpExtra = [] {
                if (settings::value("display.reflex") > 0 && !present::latencyAvailable() && present::device())
                    return std::string(TR_NOOP("Not running: Reflex loads when the game starts (restart), and needs an NVIDIA RTX card and the DLSS files."));
                return std::string();
            };
            settings::add(s);
#endif
#if defined(_WIN32)
            // [sa] Low latency: one frame in flight and, with V-sync, two swapchain images instead of three (Vulkan renderer). Default On
            s = displayPacing.spec("display.low_latency", "Low latency",
                                   "Takes the avoidable frames out of the queue to the screen (one frame in flight, two swapchain images with "
                                   "V-sync On): less delay from input to picture at the same speed on most computers. Vulkan renderer only. "
                                   "Frame generation keeps its own queue. Off if the frame rate drops.",
                                   settings::Type::Toggle, 1, "SA_LOWLATENCY");
            s.onChange = [](int v) { present::setLowLatency(v != 0); };
            settings::add(s);
#endif
#if defined(SA_HAVE_STREAMLINE) || defined(__APPLE__) || defined(SA_HAVE_LSFG)
            // [sa] The base frame rate guard
            s = displayPacing.spec("display.framegen_min_fps", "Frame generation: auto off below",
                                   "Frame generation on a low real frame rate lags and shows artifacts. It is paused by itself when the game's own "
                                   "frames stay under this for 2 seconds, and comes back above 1.25 times it for 3 seconds. Not counted in "
                                   "loading screens, movies, or while the window is not focused. \"Warn only\" shows the message and leaves it on.",
                                   settings::Type::Choice, 30, "SA_FG_MIN_FPS");
            s.choices = {{"Off", 0}, {"Warn below 30 real fps", kGuardWarn + 30}, {"Below 20 real fps", 20}, {"Below 24 real fps", 24},
                         {"Below 30 real fps", 30}, {"Below 40 real fps", 40}, {"Below 50 real fps", 50}, {"Below 60 real fps", 60}};
            settings::add(s);
#endif
        }
    }

    void registerSettings()
    {
        core::upscale::registerSettings(); // Image > Upscaling: upscaler, sharpness, render resolution (shared)
#if defined(SA_HAVE_STREAMLINE) || defined(__APPLE__) // [sa] P3 / M1: Frame generation, Display > Pacing beside Frame interpolation
        {
            const settings::Rows displayPacing{"Display", "Pacing"};
#if defined(SA_HAVE_STREAMLINE)
            settings::Spec fg = displayPacing.spec(
                "display.framegen", "Frame generation",
                "NVIDIA DLSS Frame Generation: the graphics card makes 1, 2 or 3 pictures between each two the game drew (2x, 3x, 4x "
                "the frames shown; 3x and 4x need an RTX 50 card). Works with any upscaler (Off, FSR 1, DLSS); needs an NVIDIA RTX card "
                "and the Vulkan renderer; the first time it is turned on after a start it needs a restart (the plugin loads at the start; "
                "SA_FG_PRELOAD=1 loads it always, then 2x / 3x / 4x / Off switch while playing). Best when the real frame rate is 60 or more: the game "
                "still reacts at the real rate (a little more input delay than without); under the minimum real frame rate below it is "
                "paused by itself. The fixed multiplier only (the automatic one is D3D12 only). V-sync is off while frame generation runs "
                "(Vulkan has no V-sync with it; use a G-Sync / FreeSync display and \"Off, allow tearing (VRR)\"); your V-sync choice comes "
                "back when it is off. \"Game frame rate\" counts the game's own (real) frames: 60 with 2x is 60 real, 120 shown. On a VRR "
                "display the shown frames stay 3 fps under the refresh rate. Turns Frame interpolation off.",
                settings::Type::Choice, 0, "SA_FRAMEGEN");
            fg.choices = {{"Off", 0}, {"DLSS 2x", 2}, {"DLSS 3x", 3}, {"DLSS 4x", 4}};
            // [sa] any upscaler (Off, FSR 1, DLSS); the Vulkan renderer only (the one this run starts with: Renderer row or SA_RHI)
            fg.locked = [] { return !present::backendNeedsVulkanWindow(); };
            fg.lockedValue = 0;
            fg.lockedNote = "Needs the Vulkan renderer (Graphics > Advanced > Renderer), then a restart.";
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
                if (m == 0)
                {
                    g_guard.reset(); // a new start for the guard when frame generation is switched on again
                    g_held.store(false);
                }
                present::setDlssFrameGen(m);
                core::upscale::setFrameGenWanted(m != 0);
                core::upscale::handOverAgain(); // the motion path / HUD-less copy for frame generation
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
#if defined(SA_HAVE_STREAMLINE)
                if (m && present::device() && !present::dlssFrameGenStatus().loaded) // [sa] said, or the switch looks like it does nothing
                    gtasa::trainer::notify("Frame generation is not running yet: restart the game to turn it on.");
#endif
            };
            fg.helpExtra = [] {
                const rhi::FrameGenStatus st = present::dlssFrameGenStatus();
                if (g_frameGen.load() && !st.loaded)
                    return ui::gametext::tagged("Not running: {0}.", {st.why.empty() ? std::string(TR_NOOP("it starts at the next start of the game")) : st.why});
                if (st.loaded && st.maxMultiplier && g_frameGen.load() > st.maxMultiplier)
                    return ui::gametext::tagged("This computer makes up to {0}x.", {std::to_string(st.maxMultiplier)});
                if (g_frameGen.load() && bigOutput() && settings::value("display.render_pct") == 100)
                    return std::string(kBigOutputHint);
                return std::string();
            };
            settings::add(fg);
        }
#endif
        registerLatencySettings();
    }

    void installUpscaleCommand() { core::upscale::install(); }

    // ---- what the shared `upscale` command asks of San Andreas (core/host.h) ----
    bool hostVerb(const std::string &verb, const std::string &rest)
    {
        if (rest.empty())
            return false;
        if (verb == "fg") // [sa] the frame generation check: generated pictures shown (docs/UPSCALING.md)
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
        else if (verb == "fgshot") // [sa] M1 (Metal, off-screen): the last generated picture as a PNG (checks only)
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
        else if (verb == "framegen") // [sa] P3: DLSS frame generation 0|2|3|4 (the setting)
            settings::set("display.framegen", std::atoi(rest.c_str()));
        else
            return false;
        return true;
    }

    std::string hostUsage()
    {
        return "upscale [off|fsr1|metalfx|metalfx-temporal|fsr2|dlss|fsr3|xess|<n>] | sharp 0..100 | "
               "pct 25..100 | time 0|1 | mv 0|1|2 [px] | mvstat | fg 0|1 | jsign sx [sy] | hud 0|1 | framegen 0|2|3|4 | fgshot <png>";
    }

    // [sa] DLSS frame generation's state, the AAA policy (real / shown, the display rate used, the output limiter, the guard, Reflex, the
    // queue; F9 state.txt has the reply), after the shared words
    std::string hostReport()
    {
        const rhi::FrameGenStatus st = present::dlssFrameGenStatus();
        std::string extra;
        char fg[384];
        std::snprintf(fg, sizeof(fg), " framegen_setting=%d fg_loaded=%d fg_running=%d fg_multiplier=%d "
                      "fg_max=%d fg_real_fps=%.1f fg_shown_fps=%.1f fg_frames=%llu fg_presented=%llu fg_status=%u fg_limit_us=%u",
                      g_frameGen.load(),
                      st.loaded ? 1 : 0, st.running ? 1 : 0, st.multiplier, st.maxMultiplier, st.realFps, st.shownFps,
                      static_cast<unsigned long long>(st.frames), static_cast<unsigned long long>(st.presented), st.status, st.limitUs);
        extra += fg;
        char pol[512];
        std::snprintf(pol, sizeof(pol),
                      " fg_held=%d fg_guard_min_fps=%d display_hz=%.1f vrr=%d fg_output_limit_us=%u fg_cap_real=%d reflex_setting=%d reflex_loaded=%d "
                      "reflex_mode=%d marker_frames=%llu vsync_forced_off=%d low_latency=%d real_over_shown=%.1f/%.1f",
                      g_held.load() ? 1 : 0, settings::value("display.framegen_min_fps"), platform::displayRefreshHz(), vrrDisplay() ? 1 : 0,
                      g_outputLimitUs.load(), sa_env::defaultOn("SA_FG_CAP_REAL") ? 1 : 0, settings::value("display.reflex"),
                      st.reflexLoaded ? 1 : 0, st.reflexMode, static_cast<unsigned long long>(st.markerFrames), st.vsyncForcedOff ? 1 : 0,
                      settings::value("display.low_latency"), st.realFps, st.shownFps);
        extra += pol;
        if (!g_guardWhy.empty())
        {
            std::string gw = g_guardWhy;
            for (char &ch : gw)
                if (ch == ' ' || ch == '=')
                    ch = '_';
            extra += " fg_guard_why=" + gw;
        }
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
        return extra;
    }
}
