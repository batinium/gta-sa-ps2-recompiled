// GTA: San Andreas (PS2) native recompilation host.
//
// Finds the user's disc image, checks it holds the supported executable,
// maps it as cdrom0: and boots the recompiled game.
//
//   sa.exe [path\to\Grand Theft Auto - San Andreas (USA).iso]
//
// Without an argument it uses "iso=" from sa.ini next to the exe, then the
// first *.iso (or *.chd) in the exe's folder or the current folder.
#include "ps2_runtime.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "runtime/gs/gs_hw.h"
#include "runtime/ps2_disc_image.h"
#include "runtime/ps2_perf.h"

#include "debug/crash.h"
#include "debug/profiler.h"
#include "game/sa_rig.h"
#include "debug/watch.h" // SA_WATCH and its friends
#include "debug/watchdog.h"
#include "disc/iso_image.h"
#include "disc/sa_disc_id.h"
#include "disc/known_games.h" // the game this run is (knownDisc() below)
#include "game/sa_controls.h"  // [sa] keyboard + mouse controls by context
#include "game/sa_fairaim.h" // [sa] Fair enemy aim on foot
#include "game/sa_aimbar.h"    // [sa] health bar of the ped under the crosshair in free aim
#include "game/sa_dbgoverlay.h" // [sa] F3 debug overlay pages
#include "ui/pad_nav.h"          // [sa] one pad map for every menu
#include "ui/ask_card.h" // [sa] a question over the game
#include "game/sa_lua_hud.h" // [sa] belowScriptBoxes: where the question card goes
#include "core/achievements/card.h" // [sa] achievement pop-ups: settings, control command
#include "core/achievements/page.h"
#include "core/net/multiplayer_page.h" // [sa] the Achievements page: control command
#include "ui/saves_page.h"
#include "ui/prompts_menus.h"
#include "game/sa_padchord.h"   // [sa] Select + Start opens the F5 menu
#include "core/input/tool_keys.h"   // [sa] one dispatcher for the tool keys (F8 / F9 / F10 / F12 / F3 / F4, plain or Ctrl+Shift)
#include "game/sa_menumouse.h" // [sa] the mouse in the game's menus
#include "game/sa_glyphs.h"    // [sa] button prompts that follow the controller in use
#ifndef SA_BUILD_VERSION
#define SA_BUILD_VERSION "0"
#endif
#include "core/settings/profiles_page.h" // [sa] settings profiles: the Profiles page, `profile` command
#include "game/sa_touch.h"     // [sa] the on-screen touch controls: context, settings page, `touch` command
#include "game/sa_skysprites.h" // [sa] sun / moon discs in the wide view
#include "game/sa_display.h" // [sa] the 3D view follows the display aspect (Hor+ / Vert+)
#include "core/display/orientation.h"
#include "core/display/aspect.h" // [sa] the picture's shape: display.aspect, Match window (shared with Bully)
#include "game/sa_motion_blur.h" // [sa] motion blur setting
#include "game/sa_heat_haze.h" // [sa] heat haze setting
#include "game/sa_cold_breath.h" // [sa] breath in the cold (the job of the Cold Steam plug-in)
#include "core/display/picture_rows.h"
#include "game/sa_screenfx.h" // [sa] glow and film grain settings
#include "game/sa_upscale.h"     // [sa] upscaling settings (docs/UPSCALING.md)
#include "game/sa_foliage.h"   // [sa] foliage distance
#include "game/sa_waterblocks.h" // [sa] open sea past the game's 70 blocks
#include "game/sa_drawdist.h"  // [sa] draw / LOD distance settings, `drawdist` command
#include "game/sa_ee_native.h" // [sa] faster ways to run some game functions
#include "game/sa_cdfile.h"
#include "game/sa_rwcheck.h"   // [sa] RenderWare instance guard, `rwguard` command
#include "game/sa_physguard.h" // [sa] physics sanity guard, `physguard` command
#include "game/sa_achievements.h" // [sa] RetroAchievements core (off by default), `ach` command
#include "game/sa_startpress.h" // [sa] the press that starts a mission does not count inside it, `startpress` command
#include "game/sa_clothes_colors.h"
#include "game/sa_clothespack.h"
#include "game/sa_cleo.h"
#include "game/sa_sceneskip.h" // [sa] scenes the game cannot skip run faster
#include "game/sa_missionwait.h" // [sa] a mission goes on when a spoken line never loads or never ends
#include "game/sa_scriptguard.h" // [sa] a script command on an object that does not exist is skipped, `scriptguard` command
#include "game/sa_spawnguard.h" // [sa] AddPed ped type / CWorld::Add entity guard, `spawnguard` command
#include "game/sa_lodlights.h" // [sa] distant lights, corona range, `lodlights` command
#include "game/sa_jitterrec.h" // [sa] jitter recorder (PS2X_JITTER_REC=0 off): F9 jitter_history.csv
#include "game/sa_overlaysync.h" // [sa] overlays at the picture's game time (SA_OVERLAY_SYNC=0 off)
#include "game/sa_camtrace.h" // [sa] SA_CAMTRACE=1: per-frame camera CSV, `camtrace` command
#include "game/sa_audio3d.h"   // [sa] `audio3d` 3D sound report
#include "game/sa_bugshot.h" // [sa] bug capture key (F9), `bugshot` command
#include "core/capture/problem_capture.h" // the capture itself (both games)
#include "game/sa_debugcap.h" // [sa] the Debug button / menu row: a bug capture as one shareable zip (docs/DEBUGGING.md)
#include "game/sa_keymap.h" // [sa] keyboard map: the `keymap` command
#include "game/sa_keymap_view.h" // [sa] F2 > Keyboard & mouse > Keyboard map
#include "game/sa_diag.h"    // [sa] run log, crash / freeze reports, plugin health, safe mode (docs/REPORTING.md)
#include "game/sa_addr.h" // kGuestRamLow / kRaScanEnd: the code range the write watch lists callers in
#include "game/sa_photo.h" // [sa] Camera weapon photos (SA_PHOTO_DIR)
#include "core/boot/start.h" // the start shared by every game: disc image, its executable, the window
#include "core/host.h" // core::host::game(): the names of this game
#include "core/capture/record.h" // [sa] gameplay recording key (F10), `record` command
#include "game/sa_limits.h"    // [sa] EE RAM / pool limits, `limits` command
#include "game/sa_envpage.h"   // [sa] F2 Overrides page (env.txt)
#include "platform/env_file.h" // [sa] env.txt read at start
#include "game/sa_texarena.h"  // [sa] TXD pixel arena in upper EE RAM
#include "game/sa_mapsave.h"   // [sa] saves with map mods: the disc's buildings and spray tags keep their numbers
#include "game/sa_quicksave.h" // [sa] quick save, quick load, autosave
#include "game/sa_mapcol.h"    // [sa] collision slots for the map mods' placements, `mapcol` command
#include "game/sa_portkeys.h" // [sa] the port's own keys (map key)
#include "game/sa_population.h" // [sa] traffic / ped density and spawn distance, `density` command
#include "game/sa_profile.h" // [sa] performance profiles (phones and tablets)
#include "game/sa_lsfg.h"    // [sa] Lossless Scaling frame generation (the player's own Lossless.dll)
#include "game/sa_pardraw.h"
#include "game/sa_fntrace.h"   // [sa] SA_FNTRACE debug call counters
#include "core/session/play_time.h" // [sa] the time played
#include "game/sa_screen2.h"   // [sa] a second display: the menus and the HUD there
#include "game/sa_hud.h"       // [sa] B2: HUD classifier (screen-edge layout, hiding)
#include "net/firewall.h"      // [sa] --ask-firewall
#include "net/protocol.h"
#include "game/sa_net.h"       // [sa] experimental multiplayer (SA_NET_HOST / SA_NET_JOIN; off without them)
#include "game/sa_net_create.h"
#include "game/sa_net_freeroam.h"
#include "game/sa_coop.h"      // [sa] two-player mode: Controller mode, prompts, Start co-op now
#include "game/sa_loading.h"    // [sa] fast loading screens, load time line
#include "game/sa_timing.h"    // [sa] SA_TIMING frame cap, `timing` command
#include "game/sa_cooling.h"   // [sa] Android: 30 fps while the phone is hot
#include "game/sa_unfocused.h" // [sa] another window in front: mute / pause, `focus` command
#include "game/sa_trainer.h"   // [sa] notify(): the menu's toast popups
#include "game/sa_typedcheats.h" // [sa] the PC's cheat words
#include "game/sa_hotreload.h" // [sa] Gameplay > Mods: mods.hot_reload_world
#include "game/sa_lua.h"       // [sa] the folder of the built-in races
#include "game/sa_mods.h"      // [sa] mods folder: files that replace disc files by name
#include "game/sa_modmgr.h"
#include "game/sa_vehfeat.h"   // [sa] vehicle features of host-drawn PC cars
#include "game/sa_paintjobs.h" // [sa] PC paintjob dictionaries of host-drawn cars (SA_PAINTJOBS=0: off)
#include "game/sa_newweapons.h"
#include "game/sa_newids.h"    // [sa] new models from mods: new archives, stand-ins, bigger extra-objects directory, `newids`
#include "game/sa_moddraw.h"   // [sa] PC-format mod models drawn by the host
#include "game/sa_texmod.h"    // [sa] texture mods
#include "game/sa_sfxmod.h"    // [sa] sound mods
#include "game/sa_textmod.h"   // [sa] text mods (.fxt / PC .gxt merged by key)
#include "game/sa_language.h"  // [sa] the game's text language, chosen outside the game
#include "game/sa_imgmove.h"   // [sa] IMGCHAIN
#include "platform/memory.h"
#include "platform/platform.h"
#include "render/presenter.h"
#include "rhi/rhi.h"
#include "settings/look_registry.h"
#include "settings/settings.h"
#include "util/settings_rows.h" // settings::Rows: one call per settings row
#include "util/u8path.h"
#include "ui/gametext.h"        // [sa] the menus' language (F2 > Interface > Menu language)
#include "ui/prompts.h"
#include "ui/menu_settings.h"
#include "ui/touch_settings.h"
#include "ui/settings_menu.h"
#include "ui/stats_bar.h" // Display > Frame rate
#include "ui/theme.h"
#include "runtime/ps2_audio_out.h"
#include "runtime/ps2_control.h"
#include "util/sha1.h"
#include "util/sa_home.h" // [sa] the data home (tools/sa_paths.py)

#include "imgui.h"

#if defined(__ANDROID__)
#include "android/touch_controls.h" // [android] the on-screen controls: the game's state for their layout
#endif

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstring>
#include <vector>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#if defined(PS2X_PGO_GEN)
extern "C" int __llvm_profile_write_file(void); // clang's profile runtime (instrumented build, tools/build.py --opt pgo)
#endif

namespace fs = std::filesystem;
bool ps2GameEndedUnexpectedly(uint32_t *pc, uint32_t *ra); // [sa] ps2_runtime.cpp: the game thread ended with no stop request

namespace
{
    // The game this run is (disc/known_games.h): San Andreas, the only one.
    const gtasa::disc::KnownGame &knownDisc() { return gtasa::disc::kGameSa; }

    // [sa] the mods folder's files over the disc (core/boot/start.h MappedDisc); null = SA_MODS=0, active only while override files exist
    class ModLayer final : public core::boot::DiscLayer
    {
    public:
        explicit ModLayer(const gtasa::mods::ModDisc &mods) : m_mods(mods) {}
        bool active() const override { return m_mods.active(); }
        void replace(const std::string &key, uint32_t &lsn, uint32_t &sizeBytes) const override { m_mods.findFile(key, lsn, sizeBytes); }
        // [sa] new IDs: a file only a mod has (an archive of new models, MODELS/MYTHS.IMG); SA_NEWIDS=0: not found (old)
        // [sa] a text table the disc lacks (TEXT/FRENCH.GXT from the languages folder) is found the same way, whatever SA_NEWIDS says
        bool extra(const std::string &key, uint32_t &lsn, uint32_t &sizeBytes) const override
        {
            return (gtasa::newids::enabled() || key.rfind("TEXT/", 0) == 0) && m_mods.findFile(key, lsn, sizeBytes);
        }
        bool read(uint64_t offset, size_t byteCount, void *destination) const override { return m_mods.read(offset, byteCount, destination); }
        uint32_t totalSectors() const override { return m_mods.totalSectors(); }
        void patchListing(std::string_view ps2Path, std::vector<IPS2DiscImage::DirEntry> &out) const override { m_mods.patchListing(ps2Path, out); }

    private:
        const gtasa::mods::ModDisc &m_mods;
    };

    // [android] /proc/self/exe is the system's app_process: the app's own folder instead (SAActivity sets it), where sa.ini lives.
    // [ios] the app bundle is read-only: its Documents folder (src/ios/ios_main.mm sets it)
    fs::path programFolder() { return core::boot::exeDirectory("SA_APP_DIR"); }

    fs::path defaultDataDirectory();

    // [sa] The data home (src/util/sa_home.h): SA_HOME, or this game's folder when it holds sa-home.json. Empty: the
    // layout from before (sa.ini next to the game, saves in GTASARecomp/SA). SA_HOME_LEGACY=1 forces that.
    const fs::path &homeDirectory()
    {
        static const fs::path home = sa_home::gameHome(programFolder());
        return home;
    }

    // [sa] where sa.ini is: the data home's, else next to the game
    fs::path settingsDirectory() { return homeDirectory().empty() ? programFolder() : homeDirectory(); }

    // [sa] env.txt: SA_ENV_FILE, else next to the settings file (SA_SETTINGS_INI's folder in test runs, else sa.ini's)
    fs::path envFilePath()
    {
        if (const char *e = sa_env::nonEmpty("SA_ENV_FILE"))
            return fs::u8path(e);
        if (const char *ini = sa_env::nonEmpty("SA_SETTINGS_INI"))
            return fs::u8path(ini).parent_path() / "env.txt";
        return settingsDirectory() / "env.txt";
    }

    fs::path dataDirectory()
    {
        // SA_DATA_DIR: another save / cache folder (scripted test runs start from an empty memory card)
        if (const char *dir = sa_env::nonEmpty(core::host::game().dataEnv))
            return fs::path(dir);
        if (!homeDirectory().empty()) // [sa] the data home's data/
            return homeDirectory() / "data";
        const fs::path base = defaultDataDirectory();
        if (base.filename() == "userdata") // no home folder: next to the executable
            return base;
        return base / core::host::game().dataSubfolder;
    }

    fs::path defaultDataDirectory()
    {
#if defined(_WIN32)
        if (const char *local = sa_env::rawValue("LOCALAPPDATA"))
            return fs::path(local) / core::host::game().dataFolder;
#elif defined(__APPLE__)
        if (const char *home = sa_env::rawValue("HOME"); home && *home == '/')
            return fs::path(home) / "Library/Application Support" / core::host::game().dataFolder;
#endif
        if (const char *xdg = sa_env::rawValue("XDG_DATA_HOME"); xdg && *xdg == '/') // absolute only (the XDG spec)
            return fs::path(xdg) / core::host::game().dataFolder;
        if (const char *home = sa_env::rawValue("HOME"))
            return fs::path(home) / ".local/share" / core::host::game().dataFolder;
        return programFolder() / "userdata";
    }

#if defined(__ANDROID__)
    // [android] The game's state for the on-screen controls (touch_controls.h GameStateBits): the controls context picks
    // the on-foot or the vehicle buttons, the menus hide the ones that would cover them
    void noteTouchState()
    {
        using gtasa::controls::Context;
        const Context ctx = gtasa::controls::context();
        int bits = sa_android::STATE_GAME | (static_cast<int>(ctx) << sa_android::STATE_CONTEXT_SHIFT);
        if (ctx == Context::Car || ctx == Context::Bike || ctx == Context::Boat || ctx == Context::Aircraft)
            bits |= sa_android::STATE_IN_VEHICLE;
        if (ctx == Context::Menu)
            bits |= sa_android::STATE_PAUSE_MENU;
        if (ui::settingsMenuOpen())
            bits |= sa_android::STATE_SETTINGS_MENU;
        if (gtasa::trainer::freecamActive())
            bits |= sa_android::STATE_FREE_CAMERA;
        sa_android::noteGameState(bits);
    }
#endif

    void setEnv(const char *name, const std::string &value)
    {
#if defined(_WIN32)
        _putenv_s(name, value.c_str());
#else
        setenv(name, value.c_str(), 1);
#endif
    }

    // Internal resolution, MSAA, texture filtering and game timing change while playing (since 2026-11-18: the renderer
    // takes them between two frames, gsHwSetInternalScale ..., gtasa::setTiming). The reference switches back to "next
    // start": SA_LIVE_GRAPHICS=0 for the first three, SA_LIVE_TIMING=0 for the timing.
    bool liveGraphics()
    {
        static const bool on = sa_env::defaultOn("SA_LIVE_GRAPHICS");
        return on;
    }
    bool liveTiming()
    {
        static const bool on = sa_env::defaultOn("SA_LIVE_TIMING");
        return on;
    }

    // Display aspect limits. Wider than 4:3 is Hor+ (the view widens), narrower is Vert+ (the 4:3 view's width kept, the
    // view grows taller: docs/SETTINGS.md "Aspect ratio and the HUD"). 3:4 is the narrowest: a 4:3 screen turned on its side
    // (tablets, a foldable's inner screen either way up) - the vertical view reaches 86 degrees with the game's
    // 70-degree FOV, and the HUD, kept at its 4:3 width, already takes a 4:3 picture's share of a 3:4 screen; narrower
    // than that, an upright phone, the 4:3 picture is letterboxed. Wider than 32:9 is not checked (the horizontal view
    // reaches 124 degrees at 32:9).
    constexpr float kNarrowestAspect = 3.0f / 4.0f, kWidestAspect = 32.0f / 9.0f;

    // [sa] The setting display.aspect, Match window and the presenter's ratio are shared (core/display/aspect.h); after each
    // new shape the HUD squeeze is San Andreas' own.
    void hudForAspect(float aspect)
    {
        const int hud = settings::value("display.hud");
        // the HUD keeps its 4:3 shape: squeezed across in widescreen, up and down in Vert+ (1 = not squeezed)
        const float across = hud != 1 ? std::min(1.0f, (4.0f / 3.0f) / aspect) : 1.0f;
        const float down = hud != 1 ? std::min(1.0f, aspect / (4.0f / 3.0f)) : 1.0f;
        gsHwSetHudSqueeze(across);
        gsHwSetHudSqueezeVertical(down);
        gtasa::hud::setSqueeze(across, down); // [sa] MINIMAP: the moved radar's placement
        gtasa::hud::setLayout(hud); // [sa] B2: 2 (screen edges) installs the HUD classifier
        std::fprintf(stderr, "[settings] display aspect %.3f, HUD %s\n", aspect, hud == 0 ? "4:3" : hud == 2 ? "screen edges" : "stretched");
    }

    // Display aspect: the presenter's ratio and HUD squeeze.
    void applyAspect() { core::display::aspect::chooseCode(settings::value("display.aspect")); }

    // Each host frame: Alt+Enter switches between full screen and the window (the game's pad leaves Enter alone while
    // Alt is held, so it does not also press Start). An environment override (SA_FULLSCREEN) switches for this run only.
    void altEnter()
    {
        auto down = [](int k) { return platform::keyDown(k) || ps2control::keyDown(k); };
        auto pressed = [](int k) { return platform::keyPressed(k) || ps2control::keyPressed(k); };
        if (!(down(platform::KEY_LEFT_ALT) || down(platform::KEY_RIGHT_ALT)) ||
            !(pressed(platform::KEY_ENTER) || pressed(platform::KEY_KP_ENTER)))
            return;
        const int next = platform::fullscreen() ? 0 : 1;
        if (!settings::set("display.window", next))
            platform::setFullscreen(next != 0);
        std::fprintf(stderr, "[settings] Alt+Enter: %s\n", next ? "full screen" : "windowed");
    }

    // Each host frame, before the menus draw: the screenshot key (Keyboard > Menus, F8) saves this frame's game picture - at
    // its render size and display aspect, HUD and overlays over it as shown, no bars, the same at any window size (issue #70;
    // PS2X_SHOT_WINDOW=1: the whole window as before) - as screenshots/sa_<date>_<time>.png next to sa.exe
    // (SA_SCREENSHOT_DIR: another folder). The notices of earlier shots are left out of it; nothing while the settings
    // menu waits for a key to bind.
    void screenshotKey()
    {
        if (!core::toolkeys::pressed(core::toolkeys::Tool::Screenshot)) // [sa] the tool-key dispatcher (mode, chord)
            return;
        const char *env = sa_env::nonEmpty("SA_SCREENSHOT_DIR");
        const fs::path dir = env ? fs::path(env) : settingsDirectory() / "screenshots";
        std::error_code ec;
        fs::create_directories(dir, ec);
        const std::time_t t = std::time(nullptr);
        std::tm local{};
#if defined(_WIN32)
        localtime_s(&local, &t);
#else
        localtime_r(&t, &local);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "sa_%Y-%m-%d_%H-%M-%S", &local);
        fs::path path = dir / (std::string(stamp) + ".png");
        for (int n = 2; fs::exists(path, ec); ++n) // several in one second
            path = dir / (std::string(stamp) + "_" + std::to_string(n) + ".png");
        const auto asked = std::chrono::steady_clock::now();
        ps2control::requestScreenshot(path.string(), [path, asked](const std::string &size) {
            if (size.empty())
            {
                std::fprintf(stderr, "[screenshot] could not write %s\n", path.string().c_str());
                return;
            }
            std::fprintf(stderr, "[screenshot] %s (%s, %.0f ms)\n", path.string().c_str(), size.c_str(),
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - asked).count());
        });
    }

    // Display / Graphics presets: the settings each one sets (the rest stay as they are, the frame rate too).
    struct Preset
    {
        const char *key;
        int value;
    };
    // Vertical sync's default: On on macOS, Off elsewhere. The presets
    // that set it keep to it.
#if defined(__APPLE__)
    constexpr int kVsyncDefault = 1;
#elif defined(__ANDROID__)
    constexpr int kVsyncDefault = 0;
#else
    constexpr int kVsyncDefault = 1; // [sa] defaults.version 3: On on Windows / Linux too (Unlimited frame rate = the monitor's refresh)
#endif
    // [sa] The two presets have no row any more: Graphics > Look sets the effects, the picture's shape and resolution have their
    // own rows. Their names still work over the control channel (`setting presets.authentic`, `setting presets.balanced`).
    const Preset kBalanced[] = {{"display.aspect", 0}, {"display.hud", 2}, {"display.scale", 2}, {"display.msaa", 1},
                                {"display.aniso", 4}, {"display.vsync", kVsyncDefault}};

    template <size_t N> void applyPreset(const char *name, const Preset (&values)[N])
    {
        for (const Preset &p : values)
            settings::set(p.key, p.value);
        std::fprintf(stderr, "[settings] preset %s\n", name);
        gtasa::trainer::notify(std::string("Preset applied: ") + name);
    }

    void applyAuthentic()
    {
        // [sa] the console's own values: the defaults are not these any more (Match window, 2x, anisotropic on a computer)
        const Preset kOriginal[] = {{"display.aspect", 43}, {"display.hud", 0},   {"display.scale", 1},
                                    {"display.msaa", 1},    {"display.aniso", 0}, {"display.vsync", kVsyncDefault}};
        for (const Preset &p : kOriginal)
            settings::set(p.key, p.value);
        std::fprintf(stderr, "[settings] preset Authentic\n");
        gtasa::trainer::notify("Preset applied: Original (PS2)");
    }

    // [sa] A computer with a separate graphics card (the PC-like look's edge smoothing): the card the game draws with, or the
    // fastest one before the renderer runs.
    bool hasSeparateCard()
    {
        static int known = -1; // of the renderer's device
        if (known >= 0)
            return known != 0;
        if (const rhi::Device *d = present::device())
            return (known = settings::look::separateCard(d->adapterName()) ? 1 : 0) != 0;
        const std::vector<rhi::Gpu> cards = rhi::listGpus();
        return !cards.empty() && settings::look::separateCard(cards.front().name);
    }

    // Display > Frame rate (ui/stats_bar.h): what San Andreas knows. The rate counts CTimer updates, the game's real frames
    // (game/sa_timing.cpp); with frame generation the screen shows more than those.
    void stripNumbers(ui::statsbar::Numbers &n)
    {
        n.fps = gtasa::timing::gameFps();
        const int cap = gtasa::timing::frameCap();
        n.wanted = ui::statsbar::wantedRate(cap == gtasa::timing::kCapMatchDisplay ? 0 : cap, platform::displayRefreshHz());
        double shown = 0.0, real = 0.0;
        const char *maker = "";
        if (gtasa::upscale::frameGenFps(shown, real, n.times, maker))
            n.fps = shown, n.realFps = real, n.maker = maker;
        ui::statsbar::setTimes(n, gtasa::timing::longestFrameMs());
        n.paused = gtasa::upscale::frameGenHeldOff();
        n.screenHz = gtasa::upscale::displayHzUsed();
    }

    // The player settings (settings/settings.h). The menu shows pages (tabs) in the order they first appear here, each
    // page's sections likewise, and the rows of a section in this order. sa.ini next to sa.exe holds them along
    // with iso=; a setting's sa.ini key stays the same when it moves to another page.
    void registerSettings()
    {
        ui::gametext::startFrom(sa_util::u8(settingsDirectory()), platform::systemLanguage()); // [sa] before the Menu language row lists them
        using settings::Apply;
        using settings::Type;
        const settings::Rows displayPresets{"Display", "Presets"}, displayScreen{"Display", "Screen"},
            displayPacing{"Display", "Pacing"}, displayMenus{"Display", "Menus"};
        const settings::Rows imageClarity{"Image", "Clarity"}, imageVideoCard{"Image", "Video card"};
        const settings::Rows soundLevels{"Sound", "Levels"}, soundOutput{"Sound", "Sound output"};
        const settings::Rows gameLaunch{"Game", "Launch"}, gameWindowing{"Game", "Windowing"};
        const settings::Rows keyboardMouseMenus{"Keyboard & mouse", "Menus"};
        const settings::Rows expertDebug{"Expert", "Debug"}, expertDefaults{"Expert", "Defaults"};
        settings::Spec s;

        settings::look::registerRow(hasSeparateCard); // [sa] Graphics > Look

        s = displayPresets.spec("presets.authentic", "Original (PS2)",
                                "The PS2 picture: 4:3, original resolution. Controls and sound stay as they are.",
                                Type::Action);
        s.button = "Apply";
        s.hidden = true;
        s.onChange = [](int) { applyAuthentic(); };
        settings::add(s);

        s = displayPresets.spec("presets.balanced", "Balanced",
                                "Widescreen, HUD at the edges, 2x resolution and sharper textures.",
                                Type::Action);
        s.button = "Apply";
        s.hidden = true;
        s.onChange = [](int) { applyPreset("Balanced", kBalanced); };
        settings::add(s);

        // default 1: full screen since 2026-11-13 (the user's choice); test runs pin SA_FULLSCREEN=0
        s = displayScreen.spec("display.window", "Screen mode",
                               "Borderless full screen or a window. Alt+Enter switches too.",
                               Type::Choice, 1, "SA_FULLSCREEN");
        s.choices = {{"Windowed", 0}, {"Full screen", 1}};
        s.onChange = [](int v) { platform::setFullscreen(v != 0); };
        s.read = [] { return platform::fullscreen() ? 1 : 0; };
        settings::add(s);

        // [sa] display.aspect "Picture shape" (Match window by default, SA_ASPECT): core/display/aspect.h, shared with Bully
        core::display::aspect::Game shape;
        shape.narrowest = kNarrowestAspect, shape.widest = kWidestAspect;
        shape.applied = &hudForAspect;
        core::display::aspect::setGame(shape);
        core::display::aspect::registerSetting(displayScreen);
        core::display::orientation::registerOrientation(displayScreen, platform::Orientation::Landscape); // [sa] a phone or tablet: on its side unless the player picks Auto (was Auto: upright when held upright; SA_ORIENTATION=0 for the old way)

        // [sa] "Screen edges" (B2): gtasa::hud sorts the HUD's draws into elements (radar, weapon icon, clock, money, ...)
        // and the renderer moves each to the screen edge it is near. Without that (F2 audit) it drew like "Keep 4:3".
        // default 2: [sa] Screen edges for new installs (greyed out while the picture is 4:3)
        s = displayScreen.spec("display.hud", "HUD",
                               "Keep the HUD at 4:3 in the middle, move it to the edges, or stretch it.",
                               Type::Choice, 2, "SA_HUD");
        s.choices = {{"Keep 4:3", 0}, {"Screen edges", 2}, {"Stretch", 1}};
        s.locked = [] { return settings::value("display.aspect") == 43; };
        s.lockedValue = 0;
        s.lockedNote = "Nothing to change at 4:3: the HUD already fills the picture. Set the aspect ratio to Match window (or a "
                       "widescreen one) first.";
        s.legacyDefault = 0;
        s.onChange = [](int) { applyAspect(); };
        settings::add(s);

        displayScreen.toggle("display.cutscene_bars", "Cutscene black bars",
                             "The black bars above and below cutscenes, as on the PS2. Off shows the whole picture.",
                             0, "SA_CUTSCENE_BARS", [](int v) { gtasa::display::setCutsceneBars(v != 0); });

        gtasa::screen2::registerSettings(); // [sa] Second screen (a row only with a second display)
        displayScreen.toggle("display.hud_show", "Show HUD",
                             "Off hides the HUD, for screenshots and video.",
                             1, "SA_HUD_SHOW", [](int v) { gtasa::hud::setShow(v != 0); });

        // [sa] HUD layout (game/sa_hudplace.h): on a phone the touch stick sits where the PS2 draws the radar (bottom left); the
        // Mobile layout (Auto's choice there) has it at the top left and the clock / weapon / bars / money / stars at the top right,
        // at the picture's edges with every HUD position, clear of the touch controls. Each block can also be put in a corner of its own.
        {
            const settings::Rows displayHud{"Display", "HUD"};
            s = displayHud.spec("display.hud_layout", "HUD layout",
                                "Where the radar and HUD go. Auto uses Mobile while touch controls are shown.",
                                Type::Choice, 0, "SA_HUD_PRESET");
            s.choices = {{"Auto", 0}, {"PS2", 1}, {"Mobile", 2}};
            s.onChange = [](int v) { gtasa::hud::setLayoutPreset(v); };
            settings::add(s);
            const std::vector<settings::Choice> corners = {{"Normal place", 0}, {"Bottom left", 1}, {"Top right", 2},
                                                           {"Top left", 3},        {"Bottom right", 4}, {"Top centre", 5}};
            struct BlockRow
            {
                const char *key, *label, *help, *env;
                int block;
                void (*place)(int, int) = gtasa::hud::setBlockCorner;
            };
            const BlockRow blocks[] = {
                {"display.radar", TR_NOOP("Minimap position"), TR_NOOP("The corner for the radar (minimap)."), "SA_RADAR_POS", 0},
                {"display.hud_weapon", TR_NOOP("Weapon position"), TR_NOOP("The corner for the weapon icon and its ammo."), "SA_HUD_WEAPON_POS", 1},
                {"display.hud_bars", TR_NOOP("Health bars position"), TR_NOOP("The corner for the health, armour and breath bars."), "SA_HUD_BARS_POS", 2},
                {"display.hud_clock", TR_NOOP("Clock position"), TR_NOOP("The corner for the clock."), "SA_HUD_CLOCK_POS", 3},
                {"display.hud_money", TR_NOOP("Money position"), TR_NOOP("The corner for the money."), "SA_HUD_MONEY_POS", 4},
                {"display.hud_wanted", TR_NOOP("Wanted level position"), TR_NOOP("The corner for the wanted stars."), "SA_HUD_WANTED_POS", 5},
                {"display.hud_help", TR_NOOP("Tutorial text position"), TR_NOOP("The corner for the game's help and tutorial texts."), "SA_HUD_HELP_POS", 0, gtasa::hud::setBoxCorner},
                {"display.hud_stats", TR_NOOP("Stats box position"), TR_NOOP("The corner for the stats box (Respect, Stamina, ...)."), "SA_HUD_STATS_POS", 1, gtasa::hud::setBoxCorner},
            };
            for (const BlockRow &b : blocks)
            {
                s = displayHud.spec(b.key, b.label,
                                    b.help,
                                    Type::Choice, 0, b.env);
                s.choices = corners;
                s.onChange = [block = b.block, place = b.place](int v) { place(block, v); };
                settings::add(s);
            }
            displayHud.toggle("display.hud_corner_edges", "HUD parts at the very edge",
                              "A part you move sits right in the corner of the picture. Off: in the corner of the 4:3 area in the middle. Changes nothing while every part is at its own place.",
                              1, "SA_HUD_CORNER_EDGES", [](int v) { gtasa::hud::setCornerEdges(v != 0); });
            s = displayHud.spec("display.hud_reset", "Reset HUD layout",
                                "The HUD layout back to Auto and every block to where the layout puts it.", Type::Action);
            s.button = "Reset";
            s.onChange = [](int) {
                for (const char *k : {"display.hud_layout", "display.radar", "display.hud_weapon", "display.hud_bars", "display.hud_clock",
                                      "display.hud_money", "display.hud_wanted", "display.hud_help", "display.hud_stats"})
                    settings::set(k, 0);
            };
            settings::add(s);
        }

#if defined(__ANDROID__) || defined(SA_IOS)
        const char *const kFullSize = TR_NOOP("Match the screen");
#else
        const char *const kFullSize = TR_NOOP("Match window");
#endif
        s = imageClarity.spec("display.scale", "Render scale",
                              "How sharp the picture is. Low is blurry, as on the PS2; high is sharper and needs a faster graphics chip.",
                              Type::Choice);
        s.alias = "scale";
        s.choices = {{"0.5x", 50}, {"0.75x", 75}, {"1x (original)", 1}, {"2x", 2}, {"3x", 3}, {"4x", 4}, {"6x", 6}, {"8x", 8}, {kFullSize, 0}};
        // [sa] defaults.version 3: 2x on a computer (the Balanced preset's value), 1x on a phone or tablet (GPU load, heat)
#if defined(__ANDROID__) || defined(SA_IOS)
        s.defaultValue = 1;
#else
        s.defaultValue = 2;
        s.legacyDefault = 1;
        s.changedIn = 3;
#endif
        s.apply = liveGraphics() ? Apply::Live : Apply::Restart;
        s.env = "PS2X_HW_SCALE";
        s.onChange = [](int v) {
            setEnv("PS2X_HW_SCALE", std::to_string(v)); // read when the renderer starts
            gsHwSetInternalScale(v);                    // while playing: from the next frame
        };
        settings::add(s);

#if defined(__APPLE__)
        core::display::rows::macColour(imageClarity, "SA_DISPLAY_COLOUR");
#endif

        auto applyVolume = [](int) {
            auto gain = [](int percent) { return (percent / 100.0f) * (percent / 100.0f); }; // even steps to the ear
            ps2AudioSetVolume(gain(settings::value("audio.volume")), gain(settings::value("audio.movie_volume")));
        };
        s = soundLevels.spec("audio.volume", "Overall volume", "Everything the game plays, movies included.",
                             Type::Integer, 100);
        s.min = 0;
        s.max = 100;
        s.format = "%d%%";
        s.onChange = applyVolume;
        settings::add(s);

        s = soundLevels.spec("audio.movie_volume", "Cutscene volume",
                             "The intro movie and the other full-motion videos, relative to the master volume.",
                             Type::Integer, 100);
        s.min = 0;
        s.max = 100;
        s.format = "%d%%";
        s.onChange = applyVolume;
        settings::add(s);

        soundOutput.choice("audio.output", "Speaker layout",
                                "Mono mixes both sides. Swapped exchanges left and right.",
                                {{"Stereo", 0}, {"Mono", 1}, {"Stereo, swapped", 2}}, 0, {},
                                [](int v) { ps2AudioSetOutputMode(v); });

        s = displayPacing.spec("display.vsync", "V-sync",
                               "On avoids tearing. Off has less input delay.",
                               Type::Choice, kVsyncDefault);
        s.choices = {{"Off", 0}, {"On", 1}, {"Off, allow tearing (VRR)", 2}};
#if !defined(__APPLE__) && !defined(__ANDROID__)
        s.legacyDefault = 0; // Windows / Linux: Off before defaults.version 3
        s.changedIn = 3;
#endif
        s.env = "SA_VSYNC";
        s.onChange = [](int v) {
            present::setPresentMode(v);
            gtasa::upscale::applyFrameLimit(); // [sa] the output limiter reads "Off, allow tearing (VRR)" as a VRR display
        };
        // [sa] Frame generation on Vulkan cannot use V-sync (Streamline: D3D12 only): the row says so instead of silently ignoring the
        // choice, which comes back by itself when frame generation is off (SA_FG_VSYNC_UI=0: the old silent row)
        s.displayValue = [](int v) {
            if (!gtasa::upscale::frameGenForcesVsyncOff())
                return std::string();
            return std::string(v == 2 ? "Off, allow tearing (VRR)" : "Off (frame generation)");
        };
        s.helpExtra = [] {
            if (!gtasa::upscale::frameGenForcesVsyncOff())
                return std::string();
            return std::string("Frame generation is on: V-sync is off while it runs (Vulkan has no V-sync with it); your choice comes back when "
                               "it is off. On a G-Sync / FreeSync display pick \"Off, allow tearing (VRR)\": the shown frames then stay "
                               "3 fps under the refresh rate.");
        };
        settings::add(s);

        // [sa] game/sa_timing.cpp
        s = displayPacing.spec("display.frame_cap", "Game frame rate",
                               "30 fps is the PS2's rate. Higher is smoother but works the computer harder: a laptop that gets hot stays cooler at 60 fps.",
                               Type::Choice);
        // [sa] P3: 90 / 165 / 180 and Match display (a stable value of its own, gtasa::timing::kCapMatchDisplay) added
        s.choices = {{"30 fps (PS2)", 30}, {"60 fps", 60}, {"90 fps", 90}, {"120 fps", 120}, {"144 fps", 144}, {"165 fps", 165},
                     {"180 fps", 180}, {"240 fps", 240}, {"Match display", gtasa::timing::kCapMatchDisplay},
                     {"Unlimited", gtasa::timing::kCapUnlimited}};
        // [sa] defaults.version 3: a computer gets more than 30, 60 fps on a phone or tablet (heat); an sa.ini from before keeps 30.
        // 0.1.3: Match display on a computer instead of Unlimited (with V-sync off or a driver that ignores it, Unlimited ran the
        // game at 500 fps and more for players). A file that names Unlimited keeps it: only a player's choice writes it.
#if defined(__ANDROID__) || defined(SA_IOS)
        s.defaultValue = 60;
#else
        s.defaultValue = gtasa::timing::kCapMatchDisplay;
#endif
        s.legacyDefault = 30;
        s.changedIn = 3;
        s.env = "SA_TIMING";
        s.onChange = [](int v) {
            gtasa::timing::setFrameCap(v);
            gtasa::upscale::applyFrameLimit(); // [sa] P3: DLSS frame generation's limit for the real frames
        };
        settings::add(s);
        gtasa::cooling::registerSettings(); // [sa] Android: "30 fps when hot"

        // [sa] runtime/gs/gs_hw.h gsHwSetFrameInterpolation
        displayPacing.toggle("display.frame_interp", "Frame interpolation",
                             "Adds in-between frames for smoother motion. The picture lags by up to one frame.",
                             0, "SA_INTERP", [](int v) {
                                 gsHwSetFrameInterpolation(v != 0);
                                 gtasa::upscale::frameInterpChanged(v != 0); // [sa] P3: DLSS frame generation goes off
                                 gtasa::lsfg::onFrameInterp(v != 0);    // [sa] and Lossless Scaling's
                             });

        ui::statsbar::registerSettings({"Display", "Frame rate"});
        settings::changeSpec("display.fps_counter", [](settings::Spec &row) { // the key is read from the live Tool keys setting
            row.helpExtra = [] { return core::toolkeys::keyHint(core::toolkeys::Tool::DebugOverlay, TR_NOOP("{0} opens the debug overlay.")); };
        });

        ui::menusettings::registerSize(
            TR_NOOP("How big the menus are. Also: the A- and A+ buttons on top of a menu, or L3 / R3 on a pad (Mod Bay: R3 list)."));

        s = gameLaunch.spec("display.skip_intro", "Skip splash videos",
                            "Skip the logos and the intro movie.",
                            Type::Toggle);
#if defined(__ANDROID__)
        // [android] skipped by default on a phone: the movies play and end with picture and sound (MPEG stub), but this is
        // not checked on a phone yet (a black screen of about a minute and a half at the first start looked like "the game
        // does not launch")
        s.defaultValue = 1;
#elif defined(SA_IOS)
        s.defaultValue = 0;
#else
        s.defaultValue = 1; // [sa] defaults.version 3: a computer skips them too (the launcher sets SA_SKIP_MOVIES for Play)
        s.legacyDefault = 0;
        s.changedIn = 3;
#endif
        s.env = "SA_SKIP_MOVIES";
        s.apply = Apply::Restart; // [sa] the boot movies are decided at start-up (sa_overrides.cpp)
        s.onChange = [](int v) { setEnv("SA_SKIP_MOVIES", v ? "1" : "0"); };
        settings::add(s);

        // [sa] game/sa_language.cpp
        // SA_LANGUAGE: 0 = Auto = the game's own behaviour
        s = gameLaunch.spec("game.language", "Game language",
                            "The language of the game's text, if your disc has it.",
                            Type::Choice, 0, "SA_LANGUAGE");
        s.choices = {{"Auto", 0}, {"American", 1}, {"French", 2}, {"German", 3}, {"Italian", 4}, {"Spanish", 5}};
        s.apply = Apply::Restart; // [sa] the text is loaded at start-up (sa_language.cpp)
        s.onChange = [](int v) { sa::language::setChoice(v); };
        settings::add(s);

        // [sa] game/sa_loading.cpp
        gameLaunch.toggle("game.fast_loading", "Fast loading screens",
                          "Loading screens end as soon as the game is ready.",
                          1, "SA_LOADSCREEN", [](int v) { gtasa::loading::setFastLoadingScreens(v != 0); });

        // [sa] game/sa_unfocused.cpp. No row on a phone or tablet: the system stops the app there
        s = gameWindowing.spec("game.background", "When unfocused",
                               "What happens when another window is in front. A multiplayer game is only muted, never paused.",
                               Type::Choice, 0);
        s.choices = {{"Keep running", 0}, {"Mute", 1}, {"Pause", 2}};
        s.shown = [] { return !platform::handheld(); };
        s.onChange = [](int v) { gtasa::unfocused::setBehaviour(v); };
        settings::add(s);

        s = imageClarity.spec("display.msaa", "Edge smoothing (MSAA)",
                              "Smooths the edges of the 3D picture. Off is the original. Costs GPU time.",
                              Type::Choice);
        settings::look::setDefaults(s);
        s.choices = {{"Off (original)", 1}, {"2x", 2}, {"4x", 4}, {"8x", 8}};
        s.apply = liveGraphics() ? Apply::Live : Apply::Restart;
        s.onChange = [](int v) {
            setEnv("PS2X_HW_MSAA", std::to_string(v));
            gsHwSetMsaa(v);
        };
        settings::add(s);

        s = imageClarity.spec("display.aniso", "Texture detail",
                              "Keeps roads and walls sharp at a distance.",
                              Type::Choice);
        s.choices = {{"Bilinear (original)", 0}, {"Anisotropic 2x", 2}, {"Anisotropic 4x", 4}, {"Anisotropic 8x", 8},
                     {"Anisotropic 16x", 16}};
        // [sa] anisotropic 8x on a computer (0.1.3; 2x before), bilinear on a phone or tablet (settings/look.cpp, the look table)
        settings::look::setDefaults(s);
        s.apply = liveGraphics() ? Apply::Live : Apply::Restart;
        s.onChange = [](int v) {
            setEnv("PS2X_HW_ANISO", std::to_string(v));
            gsHwSetAnisotropy(v);
        };
        settings::add(s);

        // The graphics API, when the build has more than one (Windows with SA_RHI_VULKAN); SA_RHI=d3d11|vulkan|null
        // chooses for one run (render/presenter.h).
        s = imageVideoCard.spec("display.renderer", "Render backend",
                                "The graphics API the game draws with. D3D11 is the reference on Windows; Vulkan is the "
                                "one on Linux. Takes effect at the next start: the window's device and everything made "
                                "on it (the textures, shaders, the picture's targets, this menu) belong to one API.",
                                Type::Choice);
        for (rhi::Backend b : {rhi::Backend::D3D11, rhi::Backend::Vulkan, rhi::Backend::Metal})
            if (rhi::backendBuilt(b))
                s.choices.push_back({rhi::backendName(b), static_cast<int>(b)});
        s.defaultValue = static_cast<int>(rhi::defaultBackend());
        s.apply = Apply::Restart;
        s.onChange = [](int v) { present::setBackend(v); };
        // [sa] SA_RHI picks the backend for this run over sa.ini (presenter.cpp chooseBackend): the row shows the one that
        // runs (read-only), not the saved value, which applies again on a start without SA_RHI
        s.locked = [] { return sa_env::nonEmpty("SA_RHI") != nullptr; };
        s.lockedValueFn = [] { return present::backend(); };
        s.lockedNote = "SA_RHI chooses the backend for this run; the saved choice applies again without it.";
        if (s.choices.size() > 1)
            settings::add(s);

        // The graphics card, on a PC with more than one (GitHub issue 112: a laptop started the game on its integrated
        // chip): the cards this PC has, by name, the fastest first and the default. sa.ini keeps the card's id (rhi::Gpu);
        // a card no longer there falls back to the fastest. The log's "[rhi] graphics cards" line names them with their
        // ids (SA_GPU=<id> for one run), "[present] ... on ..." the one in use.
        if (const std::vector<rhi::Gpu> gpus = rhi::listGpus(); !gpus.empty())
        {
            s = imageVideoCard.spec("display.gpu", "Video adapter",
                                    "Which graphics card draws the game. Applies at the next start.",
                                    Type::Choice);
            for (const rhi::Gpu &g : gpus)
                s.choices.push_back({g.name + (g.integrated ? " (integrated)" : ""), g.id});
            s.defaultValue = gpus[0].id;
            s.apply = Apply::Restart;
            s.env = "SA_GPU";
            s.onChange = [](int v) { present::setGpu(v); };
            settings::add(s);
        }

        ui::menusettings::registerKeys();

        s = keyboardMouseMenus.spec("controls.screenshot_key", "Screenshot",
                                    "Saves the game picture with its HUD, without the black bars, as a PNG in screenshots/.",
                                    Type::Key, platform::KEY_F8);
        s.group = "keys";
        settings::add(s);

        gtasa::trainer::registerSettings(); // [sa] audio.trainer_beep
        gtasa::typedcheats::registerSettings(); // [sa] General > Interface: game.typed_cheats
        gtasa::timing::registerRhythmSettings(); // [sa] optional lowrider timing assistance
        gtasa::sceneskip::registerSettings(); // [sa] Gameplay > Missions: game.scene_skip
        gtasa::fairaim::registerSettings(); // [sa] Gameplay > Aiming: game.fair_aim
        gtasa::achievements::registerSettings(); // [sa] ui.achievement_popups, audio.achievement_sound (hidden rows)
        ui::gametext::registerSettings(); // [sa] Interface > Menus > Menu language
        gtasa::hotreload::registerSettings(); // [sa] Gameplay > Mods: mods.hot_reload_world
        sa::texmod::registerSettings();       // [sa] Gameplay > Mods: mods.fonts
        gtasa::controls::registerSettings(); // [sa] the key layout, per-action keys and the mouse (same page)
        gtasa::coop::registerSettings(); // [sa] Controllers page: Controller mode (two players), Start / End co-op
        core::prompts::registerSettings(); // [sa] Controls > Gamepad > Button prompts (core/input/prompt_device.h)
        gtasa::touchui::registerSettings(); // [sa] Touch controls page
        core::profiles::registerSettings({settings::reload}); // [sa] Profiles page (settings profiles, docs/SETTINGS.md)
        gtasa::drawdist::registerSettings(); // [sa] Image > Distance: detail (LOD) and view distance
        gtasa::motionblur::registerSettings(); // [sa] Image > Effects: motion blur
        gtasa::heathaze::registerSettings(); // [sa] Image > Effects: heat haze
        sa::moddraw::registerSettings(); // [sa] Graphics > Advanced: car mods look (PCLOOK)
        gtasa::coldbreath::registerSettings(); // [sa] Graphics > Advanced > Mods: breath in the cold
        gtasa::screenfx::registerSettings(); // [sa] Image > Effects: glow, film grain
        gtasa::screenfx::registerFilters(); // [sa] Graphics > Filters: the CRT filter
        gtasa::upscale::registerSettings(); // [sa] Image > Upscaling: upscaler, sharpness, render resolution (docs/UPSCALING.md)
        gtasa::foliage::registerSettings(); // [sa] Image > Distance: foliage distance
        gtasa::pardraw::registerSettings(); // [sa] Graphics > Performance: graphics.draw_ahead
        gtasa::lodlights::registerSettings(); // [sa] Image > Distance: light distance, distant lights
        gtasa::bugshot::registerSettings(); // [sa] Menus > Bug capture key, Expert > Bug capture
        gtasa::debugcap::registerSettings(); // [sa] Expert > Debug capture
        gtasa::keymap::view::registerSettings(); // [sa] Keyboard & mouse > Menus > Keyboard map (SA_KEYMAP_PAGE=0: none)
        gtasa::diag::registerSettings(); // [sa] Menus > Report page key, Expert > Reports
        core::record::registerSettings(); // [sa] Menus > Record video key, the Recording page
        gtasa::quicksave::registerSettings(); // [sa] Gameplay > Saving: autosave; Menus > the quick save / load keys
        core::toolkeys::registerSettings(); // [sa] Menus > Tool keys, Tool keys chord, the debug overlay / performance log keys
        gtasa::portkeys::registerSettings(); // [sa] Menus > Map key (San Andreas' pause-menu map)
        ui::padnav::registerSettings(); // [sa] Controllers > Menus > Pad menu buttons (one pad map for every menu)
        gtasa::padchord::registerSettings(); // [sa] Controllers > Menus > Open the menus with the pad (Select + Start)
        gtasa::envpage::registerSettings(envFilePath()); // [sa] Overrides page: env.txt
        gtasa::limits::registerSettings(); // [sa] the game's memory and pools (no choice), Support > Capacity in use
        gtasa::population::registerSettings(); // [sa] Game > Population: traffic / ped density, spawn distance
        gtasa::profile::registerSettings(); // [sa] Display > Performance profile (phones: picked at the first start)
        gtasa::lsfg::registerSettings(); // [sa] Display > Frame generation: Lossless Scaling's (the player's own Lossless.dll)
        sa::vehfeat::registerSettings(); // [sa] Game > Vehicle features; Keyboard & mouse > Turn signals

        s = expertDebug.spec("graphics.perf_overlay", "Stats overlay",
                             "Frame times and counters in the corner.",
                             Type::Toggle, 0, "SA_PERF_OVERLAY");
        s.helpExtra = [] { // the live keys of the debug overlay and the performance log (Tool keys setting), never fixed ones
            return core::toolkeys::keyHint(core::toolkeys::Tool::DebugOverlay, TR_NOOP("{0} toggles it too.")) + " " +
                   core::toolkeys::keyHint(core::toolkeys::Tool::PerfLog, TR_NOOP("{0} records a CSV."));
        };
        s.onChange = [](int v) { ps2perf::setOverlay(v != 0); };
        s.read = [] { return ps2perf::overlayOn() ? 1 : 0; };
        settings::add(s);
        gtasa::dbgoverlay::registerSettings(); // [sa] Expert > Debug > Debug overlay: the F3 page for devices without F3

        s = expertDefaults.spec("advanced.reset_all", "Restore every default",
                                "Every setting back to default. The disc path is kept.",
                                Type::Action);
        s.button = "Reset everything";
        s.confirm = true;
        s.onChange = [](int) {
            for (const settings::Spec &each : settings::all())
                if (each.type != Type::Action && !each.transient) // the Overrides rows (env.txt) stay
                    settings::set(each.key, each.defaultValue);
            std::fprintf(stderr, "[settings] all reset to defaults\n");
        };
        settings::add(s);
    }

    // [sa] where the disc image is: the first argument, iso= in sa.ini, next to the game, a copy in the data home
    // (tools/sa_paths.py copy-disc), the current folder
    fs::path discImagePath(int argc, char *argv[])
    {
        core::boot::DiscSearch search;
        search.ini = settingsDirectory() / core::host::game().settingsFile;
        search.folders = {programFolder(), homeDirectory().empty() ? fs::path() : homeDirectory() / "disc", fs::current_path()};
        return core::boot::locateIso(argc, argv, search);
    }
}

int main(int argc, char *argv[])
{
    // [sa] the launcher's Host button on Windows: only the firewall's question, before any file, window or disc (net/firewall.h)
    if (argc == 2 && argv[1] && std::string(argv[1]) == sa_net::kAskFirewallArg)
    {
        sa_net::askFirewall(sa_net::kDefaultPort, sa_net::kAskFirewallMs, [] { return sa_net::readFirewall("", sa_net::kDefaultPort); });
        return 0;
    }
    platform::rememberArgs(argc, argv); // [sa] for "Restart now" (platform::relaunchSelf)
    // [sa] env.txt next to sa.ini (docs/ENV_OVERRIDES.md): its SA_* / PS2X_* lines become environment variables here, before the first
    // getenv below; a variable of the real environment wins. The log lines wait until the log sink exists.
    const fs::path envFile = envFilePath();
    const platform::EnvFileReport envReport = platform::applyEnvFile(envFile);
    gtasa::diag::installSink(); // [sa] every log line also into the run log's ring (SA_RUNLOG=0: off)
    for (const std::string &line : envReport.logLines(envFile))
        std::fprintf(stderr, "%s\n", line.c_str());
    gtasa::CrashHooks crashHooks; // [sa] the crash report folder crashes/crash-<time>/ (docs/REPORTING.md)
    crashHooks.onFatalSignal = &gtasa::diag::onFatalSignal;
    crashHooks.onFatalException = &gtasa::diag::onFatalException;
    crashHooks.crashLine = &gtasa::diag::crashLine;
    crashHooks.finishOutput = &gtasa::diag::finishCrashOutput;
    gtasa::installCrashHandlers(crashHooks);
    gtasa::bugshot::installLog(); // [sa] stderr's last lines for the bug capture
    try
    {
        // the hardware (D3D11) renderer unless PS2X_GS says otherwise: the runtime's own default is the software GS
        // (~5 fps), which only tools/run.py and the test tools used to override - sa.exe started on its own got it
        if (!sa_env::isNonEmpty("PS2X_GS"))
            setEnv("PS2X_GS", "hw");
        registerSettings();
        { // [sa] phones: default byte caps for the renderer's texture / mesh caches (desktop: none; SA_TEX_CAP_MB / SA_MESH_CAP_MB win)
            const platform::MemoryCaps caps = platform::defaultMemoryCaps();
            gsHwSetDefaultMemoryCaps(caps.textureBytes, caps.meshBytes);
        }
        // [parity] SA_SETTINGS_INI=<file>: the settings from another file than sa.ini next to the exe
        // the background game of "both cities" takes the front game's settings from a file made for it; iso= is still
        // read from sa.ini next to the exe)
        const char *settingsIni = sa_env::nonEmpty("SA_SETTINGS_INI");
        const fs::path iniPath = settingsIni ? fs::u8path(settingsIni) : settingsDirectory() / core::host::game().settingsFile;
        bool newInstall = false;
        { // [sa] versioned settings: a newer build backs the settings up and migrates them first; a missing sa.ini is
          // filled from the default profile (docs/SETTINGS.md). A SA_SETTINGS_INI run and test runs write nothing.
            const bool readOnly = core::boot::isSettingsDump(argc, argv) || ps2control::hiddenMode() || sa_env::is1("SA_KEEP_SETTINGS") || (settingsIni && *settingsIni);
            newInstall = core::profiles::start(iniPath.parent_path(), dataDirectory(), SA_BUILD_VERSION, readOnly).firstRun;
        }
        settings::load(iniPath);
        newInstall = newInstall && !settings::hadOldFile(); // a player from before that record keeps their picture
        // --dump-settings-json [FILE]: the settings registry (this game's, with this run's locks and ranges) and the
        // values sa.ini holds, as JSON on stdout or into FILE, then exit - nothing else starts (no window, no disc).
        // The PC launcher's Game settings sheet reads it (launcher/model/game_settings.cpp): one source for keys,
        // labels, help, ranges and choices.
        if (core::boot::isSettingsDump(argc, argv))
        {
            const auto utf8 = [](const fs::path &p) {
                const std::u8string u = p.u8string();
                return std::string(u.begin(), u.end());
            };
            core::boot::dumpSettingsAndExit(argc, argv, {{"game", knownDisc().id}, {"title", knownDisc().title}, {"ini", utf8(iniPath)},
                                                         {"data", utf8(dataDirectory())}});
        }
        // a test run never changes the player's settings: hidden, or shown (SA_KEEP_SETTINGS=1 from
        // toolchain.test_window when SA_TEST_VISIBLE=1)
        // [sa] SA_SETTINGS_WRITE=1 with SA_SETTINGS_INI (a scratch copy): the hidden run writes its settings file, so the round-trip check
        // (tools/settings_roundtrip.py) can read back what the menu saved. Never without SA_SETTINGS_INI: the player's sa.ini stays safe.
        const bool writeScratch = sa_env::is1("SA_SETTINGS_WRITE") && settingsIni && *settingsIni;
        if (!writeScratch && (ps2control::hiddenMode() || sa_env::is1("SA_KEEP_SETTINGS")))
            settings::keepFile();
        settings::commitMigration(); // [sa] defaults.version 4: sa.ini.bak, the old pinned defaults gone (not in test runs)
        settings::look::firstStart(newInstall); // [sa] look.h kDefaultLook
        // [sa] a new install's render scale follows the window and the graphics chip; test runs keep the fixed default (they have no
        // record of earlier starts: SA_START_SCALE=1 chooses there when the run has no sa.ini)
        gtasa::profile::noteNewInstall(ps2control::hiddenMode() ? sa_env::is1("SA_START_SCALE") && !fs::exists(iniPath) : newInstall);
        settings::applyAll();
        // [sa] sa.ini asks for Vulkan on a build without it (the setting is only registered with two renderers built in), or the PC
        // has no Vulkan driver: the default renderer runs. Said once in the log and, when the game is up, in a toast; the choice stays saved.
        if (const std::string asked = settings::state("display.renderer"); !asked.empty())
            present::noteRequestedBackend(std::atoi(asked.c_str()));
        gtasa::trainer::addFrameCallback([told = false]() mutable {
            if (told)
                return;
            const std::string note = present::fallbackNote();
            if (note.empty())
                return;
            told = true;
            gtasa::trainer::showToast(note, 12.0f);
        });
        gtasa::diag::startRunLog();   // [sa] logs/ and crashes/ next to sa.ini, the last run's end, the writer thread
        gtasa::diag::applySafeMode(); // [sa] SA_SAFE=1 / Shift held: the optional plugins' own switches off
        { // the played game above normal priority; SA_PRIORITY=0 normal, -1 below.
            const int level = sa_env::intOr("SA_PRIORITY", 1);
            platform::setProcessPriority(level < 0 ? -1 : level > 0 ? 1 : 0);
        }
        core::boot::restoreWindowPlacement();
        const fs::path isoPath = discImagePath(argc, argv);
        if (isoPath.empty())
        {
            std::cerr << "No disc image found. Pass your San Andreas (USA v1.03) .iso or .chd as the first argument,\n"
                         "put iso=<path> in sa.ini next to sa.exe, or place the .iso next to sa.exe."
                      << std::endl;
            return gtasa::disc::kExitNoDisc;
        }

        gtasa::IsoImage iso;
        if (!iso.open(isoPath))
        {
            std::cerr << "Cannot read disc image " << isoPath.string() << ": " << iso.error() << std::endl;
            return gtasa::disc::kExitDiscUnreadable;
        }

        const fs::path data = dataDirectory();
        std::cout << "[" << knownDisc().id << "] data folder: " << data.string() << std::endl;
        { // [sa] the touch controls' layout file (touch_controls.json) there; test runs never write it
            ui::touchsettings::start(data, ps2control::hiddenMode() || sa_env::is1("SA_KEEP_SETTINGS"));
            core::playtime::countIn(data, "sa", ps2control::hiddenMode() || sa_env::is1("SA_KEEP_SETTINGS") || settingsIni); // [sa] separate totals per title
        }
        const fs::path elfPath = data / "cache" / knownDisc().elfName;
        std::string error;
        if (const int code = core::boot::stageElf(iso, {knownDisc().title, knownDisc().elfName, knownDisc().elfSha1}, elfPath, error))
        {
            std::cerr << error << std::endl;
            return code;
        }

        // [sa] mods folder (docs/MODS.md): <data folder>/mods, SA_MODS_DIR or mods_dir= in sa.ini; SA_MODS=0 = never
        std::unique_ptr<gtasa::mods::ModDisc> mods;
        if (const fs::path modsRoot = gtasa::mods::rootDirectory(data, settingsDirectory() / core::host::game().settingsFile); !modsRoot.empty())
        {
            sa::moddraw::registerFormats(); // [sa] PC .dff / .txd go to the host drawer (before the first scan)
            sa::texmod::registerFormats(); // [sa] loose .png / .dds / .tga replace named textures (SA_TEXMOD=0: off)
            sa::sfxmod::registerFormats(); // [sa] loose .wav / .ogg / .mp3 in the PC bank layout replace sounds (SA_SFXMOD=0: off)
            sa::textmod::registerFormats(); // [sa] .fxt / PC .gxt text tables merged by key into the game's text (SA_TEXTMOD=0: off)
            gtasa::modmgr::bootInstall(modsRoot); // [sa] mods dropped while the game was closed are installed before the scan
            mods = std::make_unique<gtasa::mods::ModDisc>(iso, modsRoot, gtasa::mods::languagesDirectory(data));
            gtasa::mods::install(mods.get());
        }
        std::unique_ptr<ModLayer> modLayer = mods ? std::make_unique<ModLayer>(*mods) : nullptr;
        core::boot::MappedDisc disc(iso, modLayer.get());
        ps2_disc::setImage(&disc);

        // [sa] A mod that replaces main.scm needs its own memory card folder: the PS2 game's saves hold script state (instruction
        // pointers, thread tables) of the disc's script, and loading one under another main.scm runs garbage (a guest fault).
        // mc0 stays untouched; the card is mc0_scm<fingerprint>. SA_MODS_SCM_CARD=0: one card for every script.
        // [sa] A multiplayer free roam has saves of its own in the same way (sa_net_freeroam.h): mc0_freeroam.
        const std::string cardName = [&]() -> std::string {
            const std::string card = gtasa::net::freeroam::cardPrefix();
            if (!mods || sa_env::off("SA_MODS_SCM_CARD"))
                return card;
            const std::string tag = mods->looseFingerprint("DATA/SCRIPT/MAIN.SCM");
            if (tag.empty())
                return card;
            std::cerr << "[sa-mods] main.scm replaced by a mod: saves go to " << card << "_scm" << tag << " (the disc's script keeps " << card << ")" << std::endl;
            return card + "_scm" + tag;
        }();

        // the card in our data folder from the start: the runtime's default (the working directory) left empty mc0 / mc1
        // folders next to sa.exe, made before loadELF below set the paths
        {
            PS2Runtime::IoPaths early = PS2Runtime::getIoPaths();
            early.mcRoot = data / cardName;
            PS2Runtime::setIoPaths(early);
        }

        PS2Runtime runtime;
        // the settings menu draws in the runtime's UI hook (registered before initialize(), which runs the init hook)
        runtime.setDebugUiCallbacks([](PS2Runtime &, void *) {},
                                    [](PS2Runtime &, void *) {
                                        altEnter();
                                        gtasa::unfocused::frame(); // [sa] another window is in front: mute or pause
                                        gtasa::controls::frame(); // [sa] mouse capture
                                        gtasa::coop::frame(); // [sa] controller prompts, Controller mode Auto
                                        gtasa::glyphs::frame(); // [sa] the device used last (button prompts)
                                        gtasa::touchui::frame(); // [sa] the touch controls follow the controls context
                                        gtasa::screen2::frame(); // [sa] a second display (one relaxed load without)
                                        gtasa::net::keepAlive(); // [sa] a multiplayer session stays up in the pause menu
                                        gtasa::hud::frame(); // [sa] MINIMAP: the minimap's corner, clear of the touch controls
                                        gtasa::profile::frame(); // [sa] the first start's performance profile (handhelds)
                                        gtasa::lsfg::frame();    // [sa] Lossless.dll chosen / removed, handed to the renderer
                                        screenshotKey();
                                        gtasa::photo::frame(settingsDirectory()); // [sa] the Camera weapon's shutter saves a photo
                                        gtasa::quicksave::frame(); // [sa] the quick save / load keys
                                        core::capture::problemFrame(); // [sa] bug capture key, its toast
                                        gtasa::debugcap::frame(); // [sa] the Debug button, its zip and window
                                        core::record::frame(); // [sa] record key, indicator
                                        core::display::aspect::frame(); // [sa] Match window follows the window
                                        gtasa::net::drawNames(); // [sa] multiplayer: the names over the heads, before what scripts draw (the races' lists) so that they lie behind it
                                        ui::drawSettingsMenu();
                                        ps2control::setGameInputBlocked(ui::settingsMenuBlocksInput());
                                        gtasa::aimbar::frame(ui::settingsMenuBlocksInput()); // [sa] aimed ped's health bar
                                        gtasa::dbgoverlay::frame(ui::settingsMenuBlocksInput()); // [sa] F3 pages: target, info, boxes
                                        gtasa::timing::limitUnseenFrames();
                                        gtasa::upscale::frameGenWatch(); // [sa] M1: frame generation the GPU cannot afford is turned off with a message
                                        ui::statsbar::frame({nullptr, &stripNumbers, &gtasa::hud::spotTaken}); // Display > Frame rate
                                        gtasa::cooling::frame(); // [sa] Android: 30 fps while the phone is hot
#if defined(__ANDROID__)
                                        noteTouchState(); // [android] the on-screen controls' button set by context
#endif
                                    },
                                    nullptr, nullptr);
        if (!runtime.initialize(knownDisc().title))
        {
            std::cerr << "Failed to initialize runtime" << std::endl;
            return gtasa::disc::kExitInitFailed;
        }
        if (!runtime.loadELF(elfPath.string()))
        {
            std::cerr << "Failed to load " << elfPath.string() << std::endl;
            return 1;
        }

        // loadELF points every root at the cache folder; keep saves in our data folder
        // and route cdrom0: through the mapped disc (cdImage is used by the IOP fallback, which reads the file's bytes as the
        // disc's: never a .chd).
        PS2Runtime::IoPaths paths = PS2Runtime::getIoPaths();
        paths.cdImage = iso.isCompressed() ? fs::path() : isoPath;
        paths.mcRoot = data / cardName;
        PS2Runtime::setIoPaths(paths);

        gtasa::eenative::install(runtime); // [sa] faster ways to run some game functions (SA_SELF_CALLS, SA_MTX_NATIVE, SA_COL_NATIVE = 0: off); before every other hook
        gtasa::rig::install(runtime); // control-channel automation commands (game/sa_rig.h)
        gtasa::bugshot::install(); // [sa] bug capture frames (frame hook) and the `bugshot` command
        gtasa::debugcap::install(); // [sa] the `debugcap` command
        gtasa::lua::setRacesFolder(data / "races"); // [sa] the built-in races of multiplayer
        core::record::install(data, core::host::game().filePrefix); // [sa] gameplay recording (frame hook, audio tap) and the `record` command
        gtasa::controls::install(runtime); // [sa] pad mapping by context; ctx / pad / mouse commands
        core::profiles::install(); // [sa] `profile` command
        gtasa::touchui::install(runtime); // [sa] `touch` command: synthetic touches for hidden test runs
        gtasa::glyphs::install(runtime); // [sa] game text button symbols as the active device names them (SA_GLYPHS=0: off); `glyphs`
        gtasa::menumouse::install(runtime); // [sa] the mouse in the game's menus (the tabs' places, the `menumouse` command)
        sa::moddraw::install(runtime); // [sa] PC-format mod models drawn by the host (SA_MODDRAW=0: off)
        sa::paintjobs::install(runtime); // [sa] their paintjob dictionaries (SA_PAINTJOBS=0: off); `paintjobs`
        sa::vehfeat::install(runtime); // [sa] their lamps, turn signals, steering wheel (SA_VEHFEAT=0: off); `vehfeat`
        sa::texmod::install(); // [sa] texture mods: disc textures replaced by name (SA_TEXMOD=0: off); `texmod` command
        sa::sfxmod::install(); // [sa] sound mods: host PCM mixed in place of the disc's sounds (SA_SFXMOD=0: off); `sfxmod` command
        sa::language::setChoice(settings::value("game.language")); // [sa] sa.ini / SA_LANGUAGE, read once: a menu change applies at the next start
        sa::language::install(runtime); // [sa] the game's text language (Auto: nothing hooked); `language` command
        sa::textmod::install(runtime); // [sa] text mods: CText::Get hook, `textmod` command (SA_TEXTMOD=0: off)
        gtasa::typedcheats::install(); // [sa] `cheatword` command
        gtasa::aimbar::install(); // [sa] `aimbar` command
        gtasa::fairaim::install(runtime); // [sa] Fair enemy aim on foot (default on, SA_FAIR_AIM=0 turns it off)
        gtasa::keymap::install(); // [sa] the `keymap` command (docs/CONTROLS.md "Keyboard map")
        core::toolkeys::install(); // [sa] the performance overlay asks the dispatcher for F3 / F4
        ui::padnav::install(); // [sa] the `padnav` command (hidden runs drive every menu with it)
        gtasa::padchord::install(); // [sa] the `padchord` command (the layer itself runs in the pad mapping)
        gtasa::dbgoverlay::install(); // [sa] F3 cycles the debug pages (the perf overlay's F3 hook); `dbg` command
        gtasa::screen2::install(); // [sa] SA_SECOND_SCREEN, `screen2`
        gtasa::hud::install(runtime); // [sa] B2: SA_HUD_HIDE / SA_HUD_LOG, the "hud" control command
        ui::achcard::install(); // [sa] the `achcard` control command (demo cards, state)
        ui::askcard::install({&gtasa::trainer::panelOpen, &gtasa::trainer::pictureCovered, &gtasa::luahud::belowScriptBoxes}); // [sa] the `askcard` control command, its fingers; F5, fades and a script's boxes
        ui::mppage::install();  // [sa] the `mppage` control command (the Multiplayer page)
        ui::achpage::install(); // [sa] the `achpage` control command (the Achievements page)
        gtasa::coop::install(); // [sa] `coop` / `pad2` commands (two-player mode, a stand-in pad for tests)
        gtasa::net::install(runtime, SA_BUILD_VERSION); // [sa] multiplayer (docs/MULTIPLAYER.md): off unless SA_NET_HOST / SA_NET_JOIN; `net`
        gtasa::net::freeroam::install(runtime); // [sa] SA_NET_FREEROAM=1: a new game without the opening mission; `freeroam`
        gtasa::net::create::install(); // [sa] free roam's "Create your CJ" (SA_NET_CREATECJ=0: off); `createcj`
        gtasa::fntrace::install(runtime); // [sa] SA_FNTRACE=<list>: debug call counters (off by default)
        gtasa::loading::install(runtime); // [sa] loading screens end when the load is done (SA_LOADSCREEN=0: timed); SA_LOAD_LOG=1
        gtasa::loading::setFastLoadingScreens(settings::value("game.fast_loading") != 0); // sa.ini / SA_LOADSCREEN
        if (mods)
            sa::imgmove::installChains(runtime); // [sa] IMGCHAIN: a grown archive entry is read on its own (SA_IMG_CHAIN=0: off)
        gtasa::newids::install(runtime); // [sa] new models from mods (SA_NEWIDS=0: off); `newids`
        gtasa::newweapons::install(runtime); // [sa] new weapons of mods (SA_NEWIDS_WEAPON_TYPES=0: off)
        gtasa::mapsave::install(runtime); // [sa] saves with map mods (SA_MAPSAVE=0: off)
        gtasa::quicksave::install(runtime); // [sa] quick save, quick load, autosave (SA_QUICKSAVE=0: off); `quicksave`
        if (gtasa::quicksave::inUse())
            ui::savespage::install(gtasa::quicksave::pageHost()); // the `savespage` control command (the Saves page)
        gtasa::mapcol::install(runtime); // [sa] collision slots for map mods' placements (SA_MAPCOL=0: off); `mapcol`
        gtasa::limits::install(runtime); // [sa] 256 MB heap (SA_RAM_MB=32: the PS2's), high pools (SA_LIMITS=0: the PS2's), pool-full reports; `limits`
        gtasa::texarena::install(runtime); // [sa] TXD pixel buffers in upper EE RAM (SA_TEX_ARENA=0: off); `texarena`
        gtasa::cdfile::install(runtime); // [sa] a file not on the disc fails its open instead of the endless disc retry (SA_CD_MISSING_CHECK=0 off)
        gtasa::clothescolors::installPixelOrder(runtime); // [sa] CJ's clothes: a build in half the time (SA_CLOTHES_COLORS=0 off)
        sa::clothes::installPacker(runtime); // [sa] room to pack a CJ in PC clothes (SA_CLOTHES_MESHES=0 off)
        gtasa::rwcheck::install(runtime); // [sa] RwObject hand-over guard, dirty frame list guard (SA_RW_SHARED_GUARD=0 / SA_RW_LOOP_GUARD=0 off); `rwguard`
        gtasa::startpress::install(runtime); // [sa] pool: the Triangle press that starts the match does not quit it (SA_START_PRESS=0 off); `startpress`
        gtasa::physguard::install(runtime); // [sa] speed / position sanity + sector list loop guard (SA_PHYS_GUARD=0 off); `physguard`
        gtasa::achievements::install(runtime, settingsDirectory() / "achievements", elfPath); // [sa] RetroAchievements, casual only; OFF unless achievements.enabled (settings.ini) or SA_ACHIEVEMENTS=1 (docs/ACHIEVEMENTS.md); `ach`
        gtasa::scriptguard::install(runtime); // [sa] a script command that calls through a missing object is skipped (SA_SCRIPT_GUARD=0 off); `scriptguard`; before timing::install, whose hook on the same object lookup calls this one
        gtasa::missionwait::install(runtime); // [sa] a spoken line that never loads or never ends does not hold a mission (SA_MISSION_WAIT=0 off); `missionwait`
        gtasa::cleo::installScm(runtime); // [sa] CLEO commands in a mod's main.scm (SA_SCM_CLEO=0 off); `cleo scm`
        gtasa::spawnguard::install(runtime); // [sa] AddPed with a ped type it makes no ped for, CWorld::Add of a non-entity (SA_SPAWN_GUARD=0 off); `spawnguard`
        gtasa::drawdist::install(runtime); // [sa] SA_LOD_DIST / SA_VIEW_DIST percent, SA_DRAWDIST=0 off; `drawdist` command
        gtasa::lodlights::setCacheFile((data / "cache" / "lodlights.bin").string());
        gtasa::motionblur::installCommand(); // [sa] `motionblur` command
        gtasa::heathaze::install(runtime); // [sa] heat haze setting (SA_HEAT_HAZE=0: off); `heathaze` command
        gtasa::coldbreath::install(); // [sa] breath in the cold (SA_COLD_BREATH=1: on); `breath` command
        gtasa::screenfx::install(runtime); // [sa] glow and film grain settings (SA_GLOW=0, SA_FILM_GRAIN=0: off); `screenfx` command
        gtasa::upscale::installUpscaleCommand(); // [sa] `upscale` command (docs/UPSCALING.md)
        gtasa::foliage::install(runtime); // [sa] foliage distance / `foliage` command
        gtasa::waterblocks::install(runtime); // [sa] open sea past the game's 70 blocks (SA_WATER_BLOCKS=0: off); `water`
        gtasa::skysprites::install(runtime); // [sa] sun / moon discs in the wide view (SA_SKY_SPRITES=0: off)
        gtasa::display::install(runtime); // [sa] the 3D view follows the display aspect: Hor+ / Vert+ (SA_HORPLUS=0: off)
        gtasa::lodlights::install(runtime); // [sa] distant lights / corona range (SA_LODLIGHTS=0: off); `lodlights` command
        gtasa::population::install(runtime); // [sa] SA_PED_DENSITY / SA_CAR_DENSITY / SA_SPAWN_DIST percent, SA_POPULATION=0 off; `density` command
        gtasa::audio3d::install(runtime); // [sa] `audio3d` sound positions / volumes report, SA_AUDIO_TRACE=1 (off: nothing hooked)
        gtasa::unfocused::install(); // [sa] `focus` command
        gtasa::timing::install(runtime); // [sa] SA_TIMING=30|60|120|144|240|0: the game's frame cap (default 30 = the PS2's); `timing` command
        gtasa::jitterrec::install(runtime); // [sa] always-on ring of the last ~1000 frames' camera for F9's jitter_history.csv (PS2X_JITTER_REC=0 off); `jitter` command
        gtasa::overlaysync::install(runtime); // [sa] F3 boxes / aim bar drawn at the picture's game time (SA_OVERLAY_SYNC=0 off); `overlaysync` command
        gtasa::camtrace::install(runtime); // [sa] SA_CAMTRACE=1: one CSV line per frame with the camera (off: nothing hooked)
        gtasa::pardraw::install(runtime); // SA_PARDRAW (experiment)
        // setting <key> [value] -> ok <value>: a setting read or changed (a hidden run never writes sa.ini)
        // [sa] settings -> ok N then one record per setting (0x1E apart): key TAB stored value TAB default TAB env-overridden (0/1) TAB the
        // note the menu shows for it (what is really in force, e.g. Model memory's RAM-mode cap). The round-trip check reads this.
        ps2control::addCommand("settings", [](const std::string &, ps2control::Reply reply) {
            std::string out;
            int n = 0;
            for (const settings::Spec &s : settings::all())
            {
                if (s.type == settings::Type::Action)
                    continue;
                ++n;
                out += "\x1e" + s.key + "\t" + std::to_string(settings::value(s.key)) + "\t" + std::to_string(s.defaultValue) + "\t" +
                       (settings::overridden(s.key) ? "1" : "0") + "\t" + (s.helpExtra ? ui::gametext::plainText(s.helpExtra()) : std::string());
            }
            reply("ok " + std::to_string(n) + out);
        });
        ps2control::addCommand("setting", [](const std::string &args, ps2control::Reply reply) {
            const size_t space = args.find(' ');
            const std::string key = args.substr(0, space);
            const auto spec = std::find_if(settings::all().begin(), settings::all().end(), [&](const settings::Spec &s) { return s.key == key; });
            if (spec == settings::all().end())
                return reply("error unknown setting " + key);
            if (spec->type == settings::Type::Action) // a button: pressed (presets, reset)
            {
                spec->onChange(0);
                return reply("ok pressed");
            }
            if (space != std::string::npos && !settings::set(key, std::atoi(args.c_str() + space + 1)))
                return reply("error refused");
            reply("ok " + std::to_string(settings::value(key)));
        });
        // [uipolish2] ui clipped -> ok N then one record per text the overlay menus had to cut last frame (text TAB need TAB room,
        // records split by 0x1E): the clipping audit (tools/ui_audit.py)
        ps2control::addCommand("ui", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("prompts", 0) == 0) // [sa] ui prompts [keyboard|playstation|xbox|nintendo|touch]: every menu's hint text for a device
            {
                using core::prompts::Device;
                const std::string w = args.size() > 8 ? args.substr(8) : "";
                Device d = ui::prompts::device();
                for (Device c : {Device::Keyboard, Device::PlayStation, Device::Xbox, Device::Nintendo, Device::Touch})
                    if (w == core::prompts::deviceName(c))
                        d = c;
                return reply("ok " + std::string(core::prompts::deviceName(d)) + "\x1e" + ui::prompts::describeAll(d));
            }
            if (args != "clipped")
                return reply("error usage: ui clipped | ui prompts [device]");
            const std::vector<ui::theme::Clip> clips = ui::theme::lastClips();
            std::string out = "ok " + std::to_string(clips.size());
            for (const ui::theme::Clip &c : clips)
            {
                char nums[64];
                std::snprintf(nums, sizeof nums, "\t%.1f\t%.1f", c.need, c.have);
                out += "\x1e" + c.text + nums;
            }
            reply(out);
        });
        ui::installSettingsMenuCommand(); // `menu`
        gtasa::configureWatch(runtime.memory().getRDRAM(), gtasa::addr::kGuestRamLow, gtasa::addr::kRaScanEnd);
        gtasa::startWatchdog(runtime);
        gtasa::startProfiler(runtime);
        gtasa::diag::ready(runtime); // [sa] log header (plugins, mods), report / crashtest / freezetest / runlog, freeze watchdog
        runtime.run();
        gtasa::net::shutdown(); // [sa] a multiplayer session: goodbye to the others
        core::record::shutdown(); // [sa] a recording in progress: its file finished
        core::playtime::shutdown(); // [sa] the time played since the last write
#if defined(PS2X_PGO_GEN)
        __llvm_profile_write_file(); // instrumented build: _Exit skips the atexit handler that writes the profile
#endif
        // [sa] the game thread ended with nobody asking for a stop (SA_UNEXPECTED_EXIT=0: old, silent exit 0): a crash
        // report with the log tail, and kExitError (not a start-up code: the launchers would blame the disc)
        int exitCode = 0;
        if (uint32_t endPc = 0, endRa = 0; ps2GameEndedUnexpectedly(&endPc, &endRa))
        {
            char why[160];
            std::snprintf(why, sizeof(why), "the game thread returned although nobody asked the game to stop (pc=0x%x ra=0x%x)", endPc, endRa);
            gtasa::diag::reportUnexpectedExit(why);
            exitCode = gtasa::disc::kExitError;
        }
        gtasa::diag::shutdown(); // [sa] the run log drained, the run marked as ended normally
        std::cout.flush();
        std::cerr.flush();
        platform::afterShutdown(); // [exit] "Exit to launcher": a launcher that quit when the game started comes back
        platform::exitNow(exitCode); // [launcherfix] (0 unless the game thread ended unexpectedly) TerminateProcess: no DLL detach (a driver's can hang) - the window is already gone
    }
    catch (const std::exception &e)
    {
        std::cerr << "[main] fatal exception: " << e.what() << std::endl;
    }
    std::cout.flush();
    std::cerr.flush();
    platform::exitNow(1);
}
