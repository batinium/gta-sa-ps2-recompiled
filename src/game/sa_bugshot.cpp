// [sa] San Andreas' half of the problem capture (sa_bugshot.h, docs/CONTROLS.md "Bug capture"): the text of state.txt that only the
// game can write. The frames, the folder and the writer are src/core/capture/problem_capture.cpp.
//
// Log tail: the run log's, else stderr's last lines (debug/report_parts.h).
#include "game/sa_bugshot.h"
#include "core/capture/problem_capture.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h" // [sa] bugs3: inRam
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "debug/device_info.h"
#include "debug/report_parts.h"

#include "game/sa_diag.h"
#include "game/sa_jitterrec.h"
#include "game/sa_trainer.h"
#include "platform/platform.h"
#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_memory.h" // PS2_RAM_SIZE / PS2_RAM_MASK
#include "settings/settings.h"
#include "util/settings_rows.h"
#include "util/strfmt.h"
#include "util/u8path.h"
#include "util/clock.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef SA_BUILD_VERSION
#define SA_BUILD_VERSION ""
#endif
#ifndef SA_BUILD_COMMIT
#define SA_BUILD_COMMIT ""
#endif
#ifndef SA_BUILD_TYPE
#define SA_BUILD_TYPE ""
#endif

namespace fs = std::filesystem;

namespace gtasa::bugshot
{
    namespace
    {
        constexpr size_t kLogLines = 200;
        using gtasa::addr::kClockHours, gtasa::addr::kClockMinutes, gtasa::addr::kCurrArea, gtasa::addr::kOldWeather, gtasa::addr::kNewWeather,
            gtasa::addr::kForcedWeather; // sa_addr.h
        constexpr uint32_t kEntityModel = 0x22u; // CEntity: model index (16 bits)

        using sa_str::fmt; // printf into a std::string (util/strfmt.h)

        using sa_util::u8; // path as UTF-8 text (util/u8path.h)

        std::atomic<unsigned long long> g_gameFrames{0}; // game thread: one per game frame (trainer frame callback)

        // ---- log tail ---------------------------------------------------------------------------------------------
        bool g_runLog = false; // installLog() found the run log (sa_diag.h): it has every line

        std::string captureLogSource() { return g_runLog ? std::string("run log") : sa_debug::report::logSource(); }

        std::vector<std::string> captureLog()
        {
            if (diag::sinkActive()) // [sa] the run log's ring (sa_diag.h): every line, the terminal's or the launcher's
                return diag::tailLines(kLogLines);
            return sa_debug::report::logTail(kLogLines);
        }

        std::string guestState()
        {
            std::string s;
            const uint8_t *ram = trainer::guestRam();
            if (!ram)
                return "game RAM: not available (SA_TRAINER=0)\n";
            auto rd32 = [ram](uint32_t a) {
                uint32_t v = 0;
                std::memcpy(&v, ram + (a & PS2_RAM_MASK), 4);
                return v;
            };
            s += fmt("clock: %02u:%02u\n", rd32(kClockHours) & 0xFFu, rd32(kClockMinutes) & 0xFFu);
            s += fmt("area (interior): %u\n", rd32(kCurrArea) & 0xFFu);
            // [sa] the weather in the report: a flicker or a colour that only shows in rain / fog / sandstorm needs it (forced -1 = the game's own)
            s += fmt("weather: old %d new %d forced %d\n", static_cast<int>(static_cast<int16_t>(rd32(kOldWeather) & 0xFFFFu)),
                     static_cast<int>(static_cast<int16_t>(rd32(kNewWeather) & 0xFFFFu)), static_cast<int>(static_cast<int16_t>(rd32(kForcedWeather) & 0xFFFFu)));
            return s;
        }

        // model index of an entity in guest RAM, -1 if the pointer is no good
        int modelOf(uint32_t entity)
        {
            const uint8_t *ram = trainer::guestRam();
            if (!ram || !sa_guest::inRam(entity, 0x24u)) // [sa] bugs3: inRam (`entity + 0x24 > SIZE` wrapped near 2^32)
                return -1;
            uint16_t m = 0;
            std::memcpy(&m, ram + entity + kEntityModel, 2);
            return m;
        }

        // the state known at once (any thread): build, platform, window, clock, settings, environment
        std::string headText(const std::string &reason)
        {
            std::string h;
            h += "GTA SA PS2 recompilation - " + (reason.empty() ? std::string("bug capture") : reason) + "\n";
            h += "time: " + sa_clock::localStamp("%Y-%m-%d %H:%M:%S") + "\n";
            h += fmt("build: version %s, commit %s (at configure), %s, compiled %s %s\n", *SA_BUILD_VERSION ? SA_BUILD_VERSION : "?",
                     *SA_BUILD_COMMIT ? SA_BUILD_COMMIT : "unknown", *SA_BUILD_TYPE ? SA_BUILD_TYPE : "-", __DATE__, __TIME__);
#if defined(_WIN32)
            h += "platform: Windows";
#elif defined(__APPLE__)
            h += "platform: macOS";
#elif defined(__ANDROID__)
            h += "platform: Android";
#else
            h += "platform: Linux";
#endif
            h += fmt(", renderer backend %d\n", present::backend());
            int ww = 0, wh = 0;
            platform::windowSize(ww, wh);
            h += fmt("window: %dx%d%s\n", ww, wh, ps2control::hiddenMode() ? " (hidden test run)" : "");
            h += "\n" + sa_debug::device::text(); // [sa] phone, CPU, GPU / driver and its Vulkan table (device.json has all of it)
            h += guestState();
            h += "\n" + core::capture::changedSettingsText();
            h += "\nenvironment (SA_ / PS2X_ / SDL_):\n" + sa_debug::report::environmentText({"SA_", "PS2X_", "SDL_"});
            return h;
        }

        // the commands whose answers go into state.txt (their own help: tools/gamectl.py --help)
        const char *const kStateCommands[] = {"ctx",      "timing",   "timing flight", "limits",    "perf",     "cleo list", "lua list",
                                              "mods list", "density", "drawdist",  "lodlights", "newids",
                                              "renderstalls", "audio3d all", "gsdraws", "timing interp", "presents state", "moddraw", "texmod mem", "mouse capture", "upscale", "ach report", "screen2 state", "touch"}; // ach report: achievements on / signed in / set loaded / failures, without the user name; screen2 state: the second display; touch: the on-screen controls; upscale: real / shown, display Hz, Reflex, guard // timing interp: the frame interpolation pairing counters and the last 64 game frames native draw counts (alternating worlds); gsdraws: the first call starts the per-kind draw table, so the SECOND F9 of a session shows what the GS path still draws (program id, verts per frame); moddraw + texmod mem [sa hdcars]: mod drawer / host texture counters (loaded, tex_mb, host_tex, evictions, not_ready, budget) and the texture-mod memory line at capture time; presents state: the present timeline (rhi/present_log.h): summary of the last 600 presents + the last 120 rows (display intervals, repeats, GPU ms), PS2X_PRESENT_LOG=0 = off; mouse capture [MOUSESTUCK]: whether the mouse was captured at the press and its last capture / release causes (mouse_capture.h)

    }


    std::string stateText(const std::string &reason)
    {
        std::string text = headText(reason);
        text += "\n-- plugin health (report) --------------------------------------------------\n" + diag::health::table();
        const std::vector<std::string> log = captureLog();
        text += fmt("\n-- log: last %zu lines ---------------------------------------------------------\n", log.size());
        for (const std::string &line : log)
            text += line + "\n";
        return text;
    }

    std::string captureRootFolder()
    {
        const fs::path ini = settings::iniPath();
        return u8((ini.empty() ? fs::current_path() : ini.parent_path()) / "captures");
    }

    std::string stateHead(const std::string &reason) { return headText(reason); }
    std::vector<std::string> stateCommands() { return {std::begin(kStateCommands), std::end(kStateCommands)}; }

    // the command answers: player, plugin health, control commands, the present timeline
    std::string answersText(const std::vector<std::pair<std::string, std::string>> &answers)
    {
        std::string text = "\n-- player ----------------------------------------------------------------\n";
        std::string ctx, timing;
        for (const auto &[cmd, answer] : answers)
        {
            if (cmd == "ctx")
                ctx = answer;
            if (cmd == "timing")
                timing = answer;
        }
        if (const size_t p = timing.find(" pos="); p != std::string::npos)
            text += "position: " + timing.substr(p + 5, timing.find(' ', p + 5) - (p + 5)) + "\n";
        unsigned ped = 0, veh = 0;
        char context[32] = {};
        if (std::sscanf(ctx.c_str(), "ok %31s %x %x", context, &ped, &veh) == 3)
            text += fmt("context: %s\nplayer ped: %08x (model %d)\nvehicle: %08x%s\n", context, ped, modelOf(ped), veh,
                        veh ? fmt(" (model %d)", modelOf(veh)).c_str() : " (none)");
        text += "\n-- plugin health (report) --------------------------------------------------\n" + diag::health::table();
        text += "\n-- control commands (tools/gamectl.py --help) -----------------------------\n";
        for (const auto &[cmd, answer] : answers)
        {
            if (cmd == "presents state") // its own block below (a table, not a line)
                continue;
            std::string a = answer.empty() ? "(no answer in 3 s)" : answer;
            for (size_t p = 0; (p = a.find(" ;; ", p)) != std::string::npos;) // multi-line answers
                a.replace(p, 4, "\n    ");
            text += cmd + ": " + a + "\n";
        }
        for (const auto &[cmd, answer] : answers)
            if (cmd == "presents state")
                text += "\n-- present timeline (what the display really showed; docs/REPORTING.md, `presents` command) ----\n" +
                        (answer.empty() ? std::string("(no answer in 3 s)\n") : answer);
        return text;
    }

    std::string stderrLogBlock()
    {
        const std::vector<std::string> log = captureLog();
        std::string text = fmt("\n-- log: last %zu lines of stderr (%s) ---------------------------------------\n", log.size(),
                               captureLogSource().c_str());
        for (const std::string &line : log)
            text += line + "\n";
        return text;
    }

    // the always-on jitter ring (sa_jitterrec.h), copied when the frames are read back
    std::shared_ptr<const void> jitterSnapshot() { return std::shared_ptr<jitterrec::Snapshot>(jitterrec::snapshot()); }

    // jitter_history.csv: the last ~5 s up to now; its summary goes after the log in state.txt
    std::string writeJitter(const std::shared_ptr<const void> &snapshot, const std::string &dir, long long pressNs)
    {
        std::string csv, summary;
        if (!snapshot || !jitterrec::build(*const_cast<jitterrec::Snapshot *>(static_cast<const jitterrec::Snapshot *>(snapshot.get())), csv, summary, pressNs))
            return {};
        std::ofstream(sa_util::pathOf(dir) / "jitter_history.csv", std::ios::binary) << csv;
        if (summary.empty())
            return {};
        return "\n-- jitter history (jitter_history.csv in this folder: one row per present of the last ~5 s, camera + timing) ----\n" + summary;
    }

    // the quick capture stays a direct action; the zip is the report page's job (Tools: Report a problem)
    void toastSaved(const std::string &dir) { trainer::showToast("Captured to " + dir + "  (to send it: " + diag::reportPageName() + ")"); }
    unsigned long long countGameFrames() { return g_gameFrames.load(std::memory_order_relaxed); }

    void installLog()
    {
        g_runLog = diag::sinkActive(); // the run log (sa_diag.h) has every line already
        if (!g_runLog)
            sa_debug::report::installLogTail(sa_env::off("SA_BUGSHOT_LOG") ? "off (SA_BUGSHOT_LOG=0)" : nullptr);
    }

    void install()
    {
        trainer::addFrameCallback([] { g_gameFrames.fetch_add(1, std::memory_order_relaxed); });
        core::capture::installProblem();
        std::fprintf(stderr, "[bugshot] log: %s\n", captureLogSource().c_str());
    }

    void registerSettings()
    {
        settings::Rows{"Keyboard & mouse", "Menus"}.menuKey(
            "controls.bugshot_key", "Bug capture",
            "Saves screenshots and game state for a bug report.",
            platform::KEY_F9);
        core::capture::registerProblemSettings();
    }
}
