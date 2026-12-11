// [sa] Bug capture (sa_bugshot.h, docs/CONTROLS.md "Bug capture").
//
// Frames: the runtime's frame hook (ps2control::setFrameHook) runs after the window's picture is drawn. While idle, each
// new game frame is drawn into one of `before` GPU targets in turn (present::keep: one small off-screen pass, no
// readback), so the frames just before a press are still there. A press starts the `after` frames into further targets;
// when the last one is drawn, all of them are read back at once (one wait for the GPU) and handed to a writer thread
// with the state text. Nothing is read back while playing.
//
// Log tail: stderr's last lines. When stderr is a file (the launcher's log, run.py), its tail is read at the press;
// otherwise (a terminal) on macOS / Linux stderr goes through a small line ring on its way to the terminal.
#include "game/sa_bugshot.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h" // [sa] bugs3: inRam
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "debug/device_info.h"

#include "game/sa_diag.h"
#include "game/sa_jitterrec.h"
#include "game/sa_toolkeys.h"
#include "game/sa_trainer.h"
#include "platform/platform.h"
#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_memory.h" // PS2_RAM_SIZE / PS2_RAM_MASK
#include "settings/settings.h"
#include "util/settings_rows.h"
#include "ui/settings_menu.h"
#include "util/strfmt.h"
#include "util/u8path.h"
#include "util/clock.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
extern char **environ;
#endif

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
        constexpr size_t kMaxRawBytes = 400u << 20; // the frames of one capture in memory (RGB): fewer frames beyond it
        using gtasa::addr::kClockHours, gtasa::addr::kClockMinutes, gtasa::addr::kCurrArea; // sa_addr.h
        constexpr uint32_t kEntityModel = 0x22u; // CEntity: model index (16 bits)

        using sa_str::fmt; // printf into a std::string (util/strfmt.h)

        using sa_util::u8; // path as UTF-8 text (util/u8path.h)

        // ---- log tail ---------------------------------------------------------------------------------------------
        std::mutex g_logMutex;
        std::deque<std::string> g_logLines;
        std::string g_logPartial;
        std::string g_logFile;      // stderr is this regular file: its tail is read at the press
        const char *g_logHow = "none";

#if defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
        int g_logFd = -1; // the original stderr

        void logAppend(const char *data, size_t n)
        {
            std::lock_guard<std::mutex> lock(g_logMutex);
            for (size_t i = 0; i < n; ++i)
            {
                if (data[i] == '\n')
                {
                    g_logLines.push_back(std::move(g_logPartial));
                    g_logPartial.clear();
                    if (g_logLines.size() > kLogLines)
                        g_logLines.pop_front();
                }
                else if (g_logPartial.size() < 4096)
                    g_logPartial += data[i];
            }
        }

        // the replacement stderr's write: straight through to the terminal (no buffering, so nothing is lost at a crash),
        // then the ring
        long long passWrite(const char *data, size_t n)
        {
            size_t done = 0;
            while (done < n)
            {
                const ssize_t w = ::write(g_logFd, data + done, n - done);
                if (w <= 0)
                    break;
                done += static_cast<size_t>(w);
            }
            logAppend(data, n);
            return static_cast<long long>(n);
        }
#if defined(__APPLE__)
        int cookieWrite(void *, const char *data, int n) { return static_cast<int>(passWrite(data, static_cast<size_t>(n))); }
#else
        ssize_t cookieWrite(void *, const char *data, size_t n) { return static_cast<ssize_t>(passWrite(data, n)); }
#endif
#endif

        // stderr's path when it is a regular file
        std::string stderrFile()
        {
#if defined(_WIN32)
            HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
            if (!h || h == INVALID_HANDLE_VALUE || GetFileType(h) != FILE_TYPE_DISK)
                return {};
            wchar_t path[1024];
            const DWORD n = GetFinalPathNameByHandleW(h, path, 1024, FILE_NAME_NORMALIZED);
            if (n == 0 || n >= 1024)
                return {};
            std::wstring w(path, n);
            if (w.rfind(L"\\\\?\\", 0) == 0)
                w = w.substr(4);
            return u8(fs::path(w));
#else
            struct stat st{};
            if (fstat(2, &st) != 0 || !S_ISREG(st.st_mode))
                return {};
#if defined(__APPLE__)
            char path[PATH_MAX] = {};
            if (fcntl(2, F_GETPATH, path) == 0)
                return path;
            return {};
#else
            std::error_code ec;
            const fs::path p = fs::read_symlink("/proc/self/fd/2", ec);
            return ec ? std::string() : p.string();
#endif
#endif
        }

        std::vector<std::string> logTail()
        {
            if (diag::sinkActive()) // [sa] the run log's ring (sa_diag.h): every line, the terminal's or the launcher's
                return diag::tailLines(kLogLines);
            std::vector<std::string> out;
            if (!g_logFile.empty())
            {
                std::ifstream in(fs::u8path(g_logFile), std::ios::binary);
                if (!in)
                    return out;
                in.seekg(0, std::ios::end);
                const std::streamoff size = in.tellg();
                const std::streamoff from = std::max<std::streamoff>(0, size - (256 << 10));
                in.seekg(from);
                std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                size_t start = 0;
                if (from > 0)
                    start = text.find('\n') == std::string::npos ? 0 : text.find('\n') + 1; // a cut first line
                std::deque<std::string> lines;
                for (size_t i = start; i < text.size();)
                {
                    const size_t e = text.find('\n', i);
                    lines.push_back(text.substr(i, (e == std::string::npos ? text.size() : e) - i));
                    if (lines.size() > kLogLines)
                        lines.pop_front();
                    i = e == std::string::npos ? text.size() : e + 1;
                }
                out.assign(lines.begin(), lines.end());
                return out;
            }
            std::lock_guard<std::mutex> lock(g_logMutex);
            out.assign(g_logLines.begin(), g_logLines.end());
            if (!g_logPartial.empty())
                out.push_back(g_logPartial);
            return out;
        }

        // ---- one capture --------------------------------------------------------------------------------------------
        struct Frame
        {
            std::vector<uint8_t> rgb;
            int width = 0, height = 0;
            double ms = 0.0; // from the press (negative: before it)
        };

        struct Capture
        {
            fs::path dir;
            std::chrono::steady_clock::time_point pressed;
            std::vector<Frame> frames;
            int before = 0; // frames[0, before) are from before the press
            std::string head; // state known at the press (main thread)
            std::string reason; // [sa] "" = a bug capture; else a crash / freeze bundle (sa_diag.h): no toast
            std::string jitterSummary; // [sa jrec] the summary block of jitter_history.csv (state.txt)
            gtasa::jitterrec::SnapshotPtr jitter; // [sa jrec] the ring copied when the frames were read back (the press + the after frames)
            // control-command answers, filled in from any thread
            std::mutex mutex;
            std::vector<std::pair<std::string, std::string>> answers; // command, answer ("" = none yet)
            std::vector<ps2control::Reply> waiting; // `bugshot` commands answered when it is written
        };

        enum class Phase
        {
            Idle,
            After, // the after-press frames are being kept
        };

        // main thread
        Phase g_phase = Phase::Idle;
        std::shared_ptr<Capture> g_capture;
        int g_before = 12, g_after = 24, g_maxWidth = 1280; // the settings
        int g_afterThis = 24;                               // this capture's after-press frames (0 for a bundle)
        // [sa] crash / freeze bundles asked for from any thread (captureInto), taken at the next host frame
        struct BundleRequest
        {
            std::string dir, reason;
            std::function<void(const std::string &)> done;
        };
        std::mutex g_bundleMutex;
        std::vector<BundleRequest> g_bundles;
        uint64_t g_ringCount = 0;                           // frames kept in the ring since it was (re)started
        std::vector<std::chrono::steady_clock::time_point> g_ringTime;
        std::vector<std::chrono::steady_clock::time_point> g_afterTime;
        int g_afterCount = 0, g_ringUsed = 0, g_ringStart = 0;
        int g_keptW = 0, g_keptH = 0;  // the last kept frame's size
        double g_keepUsSum = 0.0; // CPU time of keep() (status)
        uint64_t g_keepN = 0;
        std::vector<ps2control::Reply> g_pendingCommands; // `bugshot` presses for the next frame
        bool g_requested = false;

        std::atomic<uint64_t> g_presented{0};  // [sa] host frames that showed a new game frame (freeze watchdog)
        std::atomic<uint32_t> g_gameFrames{0}; // game thread: one per game frame (trainer frame callback)
        uint32_t g_lastGameFrame = 0;          // main thread: the game frame of the last kept picture
        std::chrono::steady_clock::time_point g_lastKeep;
        std::atomic<bool> g_writing{false};
        std::mutex g_doneMutex;
        std::vector<std::string> g_doneToasts; // writer -> main thread
        std::string g_lastDir;
        std::chrono::steady_clock::time_point g_lastDirAt; // [sa] when the toast named it (lastCapture)

        fs::path capturesRoot()
        {
            if (const char *e = sa_env::nonEmpty("SA_BUGSHOT_DIR"))
                return fs::u8path(e);
            const fs::path ini = settings::iniPath();
            return (ini.empty() ? fs::current_path() : ini.parent_path()) / "captures";
        }

        void captureSize(int windowW, int windowH, int &w, int &h)
        {
            if (windowW <= 0 || windowH <= 0)
                windowW = 960, windowH = 540;
            w = std::min(windowW, g_maxWidth);
            h = std::max(2, static_cast<int>(static_cast<long long>(windowH) * w / windowW) & ~1);
            w &= ~1;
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

        std::string environmentText()
        {
            std::vector<std::string> vars;
#if defined(_WIN32)
            char **env = _environ;
#else
            char **env = environ;
#endif
            for (char **e = env; e && *e; ++e)
                if (std::strncmp(*e, "SA_", 3) == 0 || std::strncmp(*e, "PS2X_", 5) == 0 || std::strncmp(*e, "SDL_", 4) == 0)
                    vars.emplace_back(*e);
            std::sort(vars.begin(), vars.end());
            std::string s;
            for (const std::string &v : vars)
                s += "  " + v + "\n";
            return s.empty() ? "  (none)\n" : s;
        }

        std::string settingsText()
        {
            std::string s;
            int n = 0;
            for (const settings::Spec &spec : settings::all())
            {
                if (spec.type == settings::Type::Action)
                    continue;
                const int v = settings::value(spec.key);
                const bool env = settings::overridden(spec.key);
                if (v == spec.defaultValue && !env)
                    continue;
                ++n;
                s += fmt("  %s=%d (default %d)%s\n", spec.key.c_str(), v, spec.defaultValue,
                         env ? (" [env " + spec.env + "]").c_str() : "");
            }
            return fmt("settings not at their default (%d; sa.ini: %s):\n", n, u8(settings::iniPath()).c_str()) +
                   (s.empty() ? "  (none)\n" : s);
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
            h += "\n" + settingsText();
            h += "\nenvironment (SA_ / PS2X_ / SDL_):\n" + environmentText();
            return h;
        }

        // the commands whose answers go into state.txt (their own help: tools/gamectl.py --help)
        const char *const kStateCommands[] = {"ctx",      "timing",   "limits",    "perf",     "cleo list", "lua list",
                                              "mods list", "density", "drawdist",  "lodlights", "newids",
                                              "audio3d all", "gsdraws", "timing interp", "presents state", "moddraw", "texmod mem", "mouse capture", "upscale"}; // upscale: real / shown, display Hz, Reflex, guard // timing interp: the frame interpolation pairing counters and the last 64 game frames native draw counts (alternating worlds); gsdraws: the first call starts the per-kind draw table, so the SECOND F9 of a session shows what the GS path still draws (program id, verts per frame); moddraw + texmod mem [sa hdcars]: mod drawer / host texture counters (loaded, tex_mb, host_tex, evictions, not_ready, budget) and the texture-mod memory line at capture time; presents state: the present timeline (rhi/present_log.h): summary of the last 600 presents + the last 120 rows (display intervals, repeats, GPU ms), PS2X_PRESENT_LOG=0 = off; mouse capture [MOUSESTUCK]: whether the mouse was captured at the press and its last capture / release causes (sa_mousecap.h)

        void writeState(const std::shared_ptr<Capture> &c)
        {
            // the answers come from the game thread's next frame: wait a little for them
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            for (;;)
            {
                bool all = true;
                {
                    std::lock_guard<std::mutex> lock(c->mutex);
                    for (const auto &[cmd, answer] : c->answers)
                        all = all && !answer.empty();
                }
                if (all || std::chrono::steady_clock::now() > deadline)
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            std::string text = c->head;
            text += "\n-- player ----------------------------------------------------------------\n";
            std::string ctx;
            {
                std::lock_guard<std::mutex> lock(c->mutex);
                for (const auto &[cmd, answer] : c->answers)
                    if (cmd == "ctx")
                        ctx = answer;
            }
            std::string timing;
            {
                std::lock_guard<std::mutex> lock(c->mutex);
                for (const auto &[cmd, answer] : c->answers)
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
            {
                std::lock_guard<std::mutex> lock(c->mutex);
                for (const auto &[cmd, answer] : c->answers)
                {
                    if (cmd == "presents state") // [sa] its own block below (a table, not a line)
                        continue;
                    std::string a = answer.empty() ? "(no answer in 3 s)" : answer;
                    for (size_t p = 0; (p = a.find(" ;; ", p)) != std::string::npos;) // multi-line answers
                        a.replace(p, 4, "\n    ");
                    text += cmd + ": " + a + "\n";
                }
            }
            {
                std::lock_guard<std::mutex> lock(c->mutex);
                for (const auto &[cmd, answer] : c->answers)
                    if (cmd == "presents state")
                        text += "\n-- present timeline (what the display really showed; docs/REPORTING.md, `presents` command) ----\n" +
                                (answer.empty() ? std::string("(no answer in 3 s)\n") : answer);
            }
            const std::vector<std::string> log = logTail();
            text += fmt("\n-- log: last %zu lines of stderr (%s) ---------------------------------------\n", log.size(),
                        g_logFile.empty() ? g_logHow : g_logFile.c_str());
            for (const std::string &line : log)
                text += line + "\n";
            if (!c->jitterSummary.empty()) // [sa jrec]
                text += "\n-- jitter history (jitter_history.csv in this folder: one row per present of the last ~5 s, camera + timing) ----\n" +
                        c->jitterSummary;
            std::ofstream(c->dir / "state.txt", std::ios::binary) << text;
        }

        void writer(std::shared_ptr<Capture> c)
        {
            const auto t0 = std::chrono::steady_clock::now();
            std::string list = "# frame  when        size\n";
            std::atomic<size_t> next{0}, written{0}, bytes{0};
            // a frame identical to the one before it (the game showed the same picture again) gets no file of its own
            std::vector<size_t> same(c->frames.size(), SIZE_MAX);
            for (size_t i = 1; i < c->frames.size(); ++i)
            {
                const Frame &a = c->frames[i - 1], &b = c->frames[i];
                if (a.width == b.width && a.height == b.height && a.rgb == b.rgb)
                    same[i] = same[i - 1] != SIZE_MAX ? same[i - 1] : i - 1;
            }
            auto encode = [&] {
                for (size_t i; (i = next.fetch_add(1)) < c->frames.size();)
                {
                    Frame &f = c->frames[i];
                    if (same[i] != SIZE_MAX)
                        continue;
                    const fs::path path = c->dir / fmt("frame_%03zu.png", i);
                    if (platform::writePng(u8(path).c_str(), f.rgb.data(), f.width, f.height))
                    {
                        written.fetch_add(1);
                        std::error_code ec;
                        bytes.fetch_add(static_cast<size_t>(fs::file_size(path, ec)));
                    }
                    std::vector<uint8_t>().swap(f.rgb);
                }
            };
            // a few encoders (a quarter of the cores, at most 4): the game keeps the rest
            const unsigned n = std::clamp(std::thread::hardware_concurrency() / 4u, 1u, 4u);
            std::vector<std::thread> encoders;
            for (unsigned k = 1; k < n; ++k)
                encoders.emplace_back(encode);
            encode();
            for (std::thread &t : encoders)
                t.join();
            for (size_t i = 0; i < c->frames.size(); ++i)
                list += fmt("frame_%03zu.png  %s %+8.1f ms  %dx%d%s\n", i, static_cast<int>(i) < c->before ? "before" : "after ",
                            c->frames[i].ms, c->frames[i].width, c->frames[i].height,
                            same[i] != SIZE_MAX ? fmt("  same picture as frame_%03zu.png (no file)", same[i]).c_str() : "");
            std::ofstream(c->dir / "frames.txt", std::ios::binary) << list;
            { // [sa jrec] the always-on jitter ring (sa_jitterrec.h), the last ~5 s up to now: jitter_history.csv
                std::string csv;
                const long long pressNs = std::chrono::duration_cast<std::chrono::nanoseconds>(c->pressed.time_since_epoch()).count();
                if (c->jitter && gtasa::jitterrec::build(*c->jitter, csv, c->jitterSummary, pressNs))
                    std::ofstream(c->dir / "jitter_history.csv", std::ios::binary) << csv;
            }
            sa_debug::device::writeJson(u8(c->dir / "device.json")); // [sa] docs/DEBUGGING.md
            writeState(c);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            std::fprintf(stderr, "[bugshot] %s: %zu pictures of %zu frames (%d before the press), %.1f MB, written in %.0f ms\n",
                         u8(c->dir).c_str(), written.load(), c->frames.size(), c->before, bytes.load() / 1048576.0, ms);
            std::vector<ps2control::Reply> waiting;
            {
                std::lock_guard<std::mutex> lock(c->mutex);
                waiting.swap(c->waiting);
            }
            for (ps2control::Reply &r : waiting)
                r(fmt("ok %s frames=%zu files=%zu before=%d mb=%.1f write_ms=%.0f", u8(c->dir).c_str(), c->frames.size(), written.load(), c->before,
                      bytes.load() / 1048576.0, ms));
            if (c->reason.empty())
            {
                std::lock_guard<std::mutex> lock(g_doneMutex);
                g_doneToasts.push_back("Captured to " + u8(c->dir));
            }
            g_writing.store(false);
        }

        // main thread, at the press: the folder, the state known now, the command answers asked for
        void begin(std::vector<ps2control::Reply> replies, fs::path dir = {}, const std::string &reason = {})
        {
            auto c = std::make_shared<Capture>();
            c->pressed = std::chrono::steady_clock::now();
            std::error_code ec;
            if (dir.empty())
            {
                dir = capturesRoot() / sa_clock::localStamp("%Y%m%d-%H%M%S");
                for (int n = 2; fs::exists(dir, ec); ++n)
                    dir = capturesRoot() / (sa_clock::localStamp("%Y%m%d-%H%M%S") + "_" + std::to_string(n));
            }
            g_afterThis = reason.empty() ? g_after : 0; // a bundle: the frames already kept, nothing after
            fs::create_directories(dir, ec);
            if (ec)
            {
                std::fprintf(stderr, "[bugshot] cannot make %s: %s\n", u8(dir).c_str(), ec.message().c_str());
                for (ps2control::Reply &r : replies)
                    r("error cannot make " + u8(dir));
                trainer::showToast("Bug capture: cannot write " + u8(dir));
                return;
            }
            c->dir = dir;
            c->waiting = std::move(replies);
            c->reason = reason;
            c->head = headText(reason);
            for (const char *cmd : kStateCommands)
            {
                {
                    std::lock_guard<std::mutex> lock(c->mutex);
                    c->answers.emplace_back(cmd, "");
                }
                const size_t index = c->answers.size() - 1;
                std::weak_ptr<Capture> weak = c;
                ps2control::runCommand(cmd, [weak, index](const std::string &answer) {
                    if (auto cap = weak.lock())
                    {
                        std::lock_guard<std::mutex> lock(cap->mutex);
                        cap->answers[index].second = answer.empty() ? "(empty)" : answer;
                    }
                });
            }
            // the ring's frames, oldest first
            g_ringUsed = static_cast<int>(std::min<uint64_t>(g_ringCount, static_cast<uint64_t>(g_before)));
            g_ringStart = g_ringCount > static_cast<uint64_t>(g_before) ? static_cast<int>(g_ringCount % g_before) : 0;
            c->before = g_ringUsed;
            g_afterCount = 0;
            g_afterTime.assign(static_cast<size_t>(g_afterThis), {});
            g_capture = std::move(c);
            g_phase = g_afterThis > 0 ? Phase::After : Phase::Idle;
            std::fprintf(stderr, "[bugshot] pressed: %d frames from before, %d to come -> %s\n", g_ringUsed, g_afterThis,
                         u8(g_capture->dir).c_str());
        }

        // main thread: every frame kept: read back (one wait for the GPU) and hand over to the writer
        void finish()
        {
            std::shared_ptr<Capture> c = std::move(g_capture);
            g_phase = Phase::Idle;
            c->jitter = gtasa::jitterrec::snapshot(); // [sa jrec] now (the window ends with the after-press frames), formatted by the writer
            const auto t0 = std::chrono::steady_clock::now();
            std::vector<int> slots;
            std::vector<std::chrono::steady_clock::time_point> times;
            for (int i = 0; i < g_ringUsed; ++i)
            {
                const int slot = (g_ringStart + i) % std::max(1, g_before);
                slots.push_back(slot);
                times.push_back(g_ringTime[static_cast<size_t>(slot)]);
            }
            for (int i = 0; i < g_afterCount; ++i)
            {
                slots.push_back(g_before + i);
                times.push_back(g_afterTime[static_cast<size_t>(i)]);
            }
            size_t raw = 0;
            size_t first = 0; // frames over the memory cap: the oldest are left out
            for (size_t i = slots.size(); i-- > 0;)
            {
                raw += static_cast<size_t>(std::max(1, g_keptW)) * std::max(1, g_keptH) * 3;
                if (raw > kMaxRawBytes)
                {
                    first = i + 1;
                    break;
                }
            }
            for (size_t i = first; i < slots.size(); ++i)
            {
                Frame f;
                if (!present::readKept(slots[i], f.rgb, f.width, f.height))
                    continue;
                f.ms = std::chrono::duration<double, std::milli>(times[i] - c->pressed).count();
                c->frames.push_back(std::move(f));
            }
            c->before = std::max(0, c->before - static_cast<int>(first));
            present::dropKept(g_before); // the after-press targets
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            std::fprintf(stderr, "[bugshot] read back %zu frames in %.1f ms\n", c->frames.size(), ms);
            std::thread(writer, std::move(c)).detach();
        }

        void frameHook(const ps2control::FrameAccess &frame)
        {
            if (g_phase == Phase::Idle && !g_requested)
            {
                BundleRequest b;
                {
                    std::lock_guard<std::mutex> lock(g_bundleMutex);
                    if (!g_bundles.empty())
                    {
                        b = std::move(g_bundles.front());
                        g_bundles.erase(g_bundles.begin());
                    }
                }
                if (b.done && g_writing.exchange(true))
                    b.done("error busy: a capture is being written");
                else if (b.done)
                {
                    std::vector<ps2control::Reply> r;
                    r.push_back(std::move(b.done));
                    begin(std::move(r), fs::u8path(b.dir), b.reason);
                    if (!g_capture)
                        g_writing.store(false);
                    else if (g_phase == Phase::Idle)
                        finish();
                }
            }
            if (g_requested && g_phase == Phase::Idle)
            {
                g_requested = false;
                begin(std::move(g_pendingCommands));
                g_pendingCommands.clear();
                if (!g_capture)
                    g_writing.store(false);
                else if (g_phase == Phase::Idle) // nothing to wait for (no after frames)
                    finish();
            }
            if (!frame.newFrame)
                return;
            g_presented.fetch_add(1, std::memory_order_relaxed);
            // one picture per game frame: at 30 fps the window shows each game frame twice (every VBlank). Without game
            // frames for 100 ms (loading, no trainer hook) every new picture counts.
            // [sa] SA_BUGSHOT_ALL_PRESENTS=1 (diagnostics): every presented picture, also the repeats of one game frame
            static const bool allPresents = sa_env::is1("SA_BUGSHOT_ALL_PRESENTS");
            const uint32_t gameFrame = g_gameFrames.load(std::memory_order_relaxed);
            if (!allPresents && gameFrame == g_lastGameFrame &&std::chrono::steady_clock::now() - g_lastKeep < std::chrono::milliseconds(100))
                return;
            g_lastGameFrame = gameFrame;
            g_lastKeep = std::chrono::steady_clock::now();
            int w = 0, h = 0;
            captureSize(frame.windowWidth, frame.windowHeight, w, h);
            const auto now = std::chrono::steady_clock::now();
            const auto t0 = now;
            g_keptW = w, g_keptH = h;
            if (g_phase == Phase::After)
            {
                if (frame.keep(g_before + g_afterCount, w, h))
                    g_afterTime[static_cast<size_t>(g_afterCount)] = now;
                if (++g_afterCount >= g_afterThis)
                    finish();
                return;
            }
            static bool rested = false;
            if (g_before <= 0 || g_writing.load()) // the ring rests while a capture is written (its frames are read)
            {
                rested = true;
                return;
            }
            if (rested) // what it holds is from before the last capture: start again
            {
                rested = false;
                g_ringCount = 0;
            }
            const int slot = static_cast<int>(g_ringCount % static_cast<uint64_t>(g_before));
            if (g_ringTime.size() < static_cast<size_t>(g_before))
                g_ringTime.resize(static_cast<size_t>(g_before));
            if (frame.keep(slot, w, h))
            {
                g_ringTime[static_cast<size_t>(slot)] = now;
                ++g_ringCount;
            }
            g_keepUsSum += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
            ++g_keepN;
        }

        // main thread: a press (key or command)
        void request(ps2control::Reply reply)
        {
            sa_debug::device::captureDisplay(); // main thread: the window numbers the writer thread will use
            if (g_writing.exchange(true))
            {
                std::fprintf(stderr, "[bugshot] still writing the last capture: press ignored\n");
                if (reply)
                    reply("error busy: the last capture is still being written");
                return;
            }
            g_requested = true;
            if (reply)
                g_pendingCommands.push_back(std::move(reply));
        }

        void setBefore(int n)
        {
            n = std::clamp(n, 0, 64);
            if (n == g_before)
                return;
            if (g_phase == Phase::After || g_writing.load()) // not in the middle of a capture
                return;
            g_before = n;
            g_ringCount = 0;
            g_ringTime.clear();
            present::dropKept(0);
        }
    }

    void captureInto(const std::string &dir, const std::string &reason, std::function<void(const std::string &)> done)
    {
        std::lock_guard<std::mutex> lock(g_bundleMutex);
        g_bundles.push_back({dir, reason.empty() ? std::string("report") : reason, std::move(done)});
    }

    std::string stateText(const std::string &reason)
    {
        std::string text = headText(reason);
        text += "\n-- plugin health (report) --------------------------------------------------\n" + diag::health::table();
        const std::vector<std::string> log = logTail();
        text += fmt("\n-- log: last %zu lines ---------------------------------------------------------\n", log.size());
        for (const std::string &line : log)
            text += line + "\n";
        return text;
    }

    std::string capturesFolder() { return u8(capturesRoot()); }
    unsigned long long presentedFrames() { return g_presented.load(std::memory_order_relaxed); }

    void installLog()
    {
        if (diag::sinkActive()) // [sa] the run log (sa_diag.h) has every line already
        {
            g_logHow = "run log";
            return;
        }
        g_logFile = stderrFile();
        if (!g_logFile.empty())
        {
            g_logHow = "file";
            return;
        }
        if (sa_env::off("SA_BUGSHOT_LOG"))
        {
            g_logHow = "off (SA_BUGSHOT_LOG=0)";
            return;
        }
#if defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
        // stderr through a line ring on its way to the terminal, written through unbuffered (nothing held back at a crash).
        // std::cerr keeps its own handle to the terminal and is not in the ring.
        g_logFd = dup(2);
        if (g_logFd < 0)
            return;
#if defined(__APPLE__)
        FILE *f = funopen(nullptr, nullptr, cookieWrite, nullptr, nullptr);
#else
        cookie_io_functions_t io{};
        io.write = cookieWrite;
        FILE *f = fopencookie(nullptr, "w", io);
#endif
        if (!f)
            return;
        setvbuf(f, nullptr, _IONBF, 0);
        std::fflush(stderr);
        stderr = f;
        g_logHow = "ring of the terminal's stderr";
#else
        g_logHow = "not captured (stderr is not a file)";
#endif
    }

    void install()
    {
        ps2control::setFrameHook(frameHook);
        trainer::addFrameCallback([] { g_gameFrames.fetch_add(1, std::memory_order_relaxed); });
        // bugshot [status] -> a press, answered when written: ok <folder> frames=.. files=.. before=.. mb=.. write_ms=..
        //                     status: ok ring=<before> after=<after> width=<max> kept=<n> keep_us=<mean CPU us per kept frame>
        ps2control::addCommand("bugshot", [](const std::string &args, ps2control::Reply reply) {
            if (args == "status")
                return reply(fmt("ok ring=%d after=%d width=%d kept=%llu keep_us=%.1f writing=%d last=%s", g_before, g_after,
                                 g_maxWidth, static_cast<unsigned long long>(g_keepN), g_keepN ? g_keepUsSum / g_keepN : 0.0,
                                 g_writing.load() ? 1 : 0, g_lastDir.empty() ? "-" : g_lastDir.c_str()));
            if (!args.empty())
                return reply("error usage: bugshot [status]");
            request(std::move(reply));
        });
        std::fprintf(stderr, "[bugshot] %s (controls.bugshot_key) saves %d frames before + %d after to %s; log: %s\n",
                     platform::keyName(settings::value("controls.bugshot_key")), g_before, g_after,
                     u8(capturesRoot()).c_str(), g_logFile.empty() ? g_logHow : g_logFile.c_str());
    }

    void registerSettings()
    {
        settings::Rows{"Keyboard & mouse", "Menus"}.menuKey(
            "controls.bugshot_key", "Bug capture",
            "Saves screenshots and game state for a bug report.",
            platform::KEY_F9);

        const settings::Rows rows{"Expert", "Bug capture"};
        rows.choice("bugshot.before", "Frames before the press",
                    "Also keeps the frames just before you press the key.",
                    {{"Off", 0}, {"6", 6}, {"12", 12}, {"24", 24}}, 12, "SA_BUGSHOT_BEFORE", [](int v) { setBefore(v); });
        rows.choice("bugshot.after", "Frames after the press",
                    "Game frames saved after the key, one per frame, so a flicker shows from one picture to the next.",
                    {{"12", 12}, {"24", 24}, {"48", 48}}, 24, "SA_BUGSHOT_FRAMES", [](int v) {
                        if (g_phase == Phase::Idle)
                            g_after = std::clamp(v, 1, 128);
                    });
        rows.choice("bugshot.width", "Picture width", "The saved frames are at most this wide (never wider than the window).",
                    {{"640", 640}, {"960", 960}, {"1280", 1280}, {"1920", 1920}}, 1280, "SA_BUGSHOT_WIDTH", [](int v) {
                        if (g_phase == Phase::Idle)
                            g_maxWidth = std::clamp(v, 320, 3840);
                    });
    }

    std::string lastCapture(double &ageSeconds)
    {
        ageSeconds = g_lastDir.empty() ? 0.0 : std::chrono::duration<double>(std::chrono::steady_clock::now() - g_lastDirAt).count();
        return g_lastDir;
    }

    bool captureNow(std::function<void(const std::string &folder, const std::string &error)> done)
    {
        if (g_writing.load())
        {
            done("", "the last capture is still being written");
            return false;
        }
        request([done](const std::string &answer) {
            // "ok <folder> frames=.. files=.. before=.. mb=.. write_ms=.." (the folder may hold spaces: it ends at " frames=")
            if (answer.rfind("ok ", 0) == 0)
            {
                const size_t end = answer.find(" frames=");
                done(answer.substr(3, end == std::string::npos ? std::string::npos : end - 3), "");
            }
            else
                done("", answer.rfind("error ", 0) == 0 ? answer.substr(6) : answer);
        });
        return true;
    }

    void frame()
    {
        {
            std::vector<std::string> toasts;
            {
                std::lock_guard<std::mutex> lock(g_doneMutex);
                toasts.swap(g_doneToasts);
            }
            for (const std::string &t : toasts)
            {
                g_lastDir = t.substr(std::strlen("Captured to "));
                g_lastDirAt = std::chrono::steady_clock::now();
                // [sa] the quick capture stays a direct action; the zip is the report page's job (Tools: Report a problem)
                trainer::showToast(t + "  (to send it: " + diag::reportPageName() + ")");
            }
        }
        if (!toolkeys::pressed(toolkeys::Tool::BugCapture)) // [sa] the tool-key dispatcher (mode, chord)
            return;
        request(nullptr);
    }
}
