// Problem capture (core/capture/problem_capture.h, docs/CONTROLS.md "Bug capture"; both games).
//
// Frames: the runtime's frame hook (ps2control::setFrameHook) runs after the window's picture is drawn. While idle, each
// new game frame is drawn into one of `before` GPU targets in turn (present::keep: one small off-screen pass, no
// readback), so the frames just before a press are still there. A press starts the `after` frames into further targets;
// when the last one is drawn, their copies are queued together and a writer thread collects them with the state text.
// Nothing is read back until a capture is requested.
//
// state.txt: the game's text (core::host::problem*); the log tail is the game's too (debug/report_parts.h helps).
#include "core/capture/problem_capture.h"
#include "core/capture/problem_frames.h"
#include "core/host.h"
#include "core/input/tool_keys.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "debug/device_info.h"
#include "platform/memory.h"
#include "platform/platform.h"
#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "runtime/gs/gs_draw_snapshot.h"
#include "settings/settings.h"
#include "ui/toast.h"
#include "util/settings_rows.h"
#include "util/strfmt.h"
#include "util/u8path.h"
#include "util/clock.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace core::capture
{
    namespace
    {
        constexpr size_t kMaxRawBytes = 400u << 20; // the frames of one capture in memory (RGB): fewer frames beyond it

        using sa_str::fmt; // printf into a std::string (util/strfmt.h)

        using sa_util::u8; // path as UTF-8 text (util/u8path.h)

        // ---- one capture --------------------------------------------------------------------------------------------
        using Frame = ProblemFrame;

        struct Capture
        {
            fs::path dir;
            std::chrono::steady_clock::time_point pressed;
            std::vector<Frame> frames;
            std::string failedSlots;
            int dropFrom = 0; // the first after-press target (the ring is retained)
            int before = 0; // frames[0, before) are from before the press
            std::string head; // state known at the press (main thread)
            std::string reason; // "" = a bug capture; else a crash / freeze bundle (the game's own toast): no toast
            std::string tail; // what the game's files add to the end of state.txt (core::host::problemFiles)
            bool drawRequested = false; // Distinguish an allocation failure from the switch being off.
            uint64_t drawToken = 0; // optional renderer snapshot requested at the press
            std::shared_ptr<const void> snapshot; // the game's copy taken when the frames were read back (core::host::problemSnapshot)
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
        // crash / freeze bundles asked for from any thread (captureInto), taken at the next host frame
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
        double g_keepUsSum = 0.0; // CPU time of keep() (status)
        uint64_t g_keepN = 0;
        std::vector<ps2control::Reply> g_pendingCommands; // `bugshot` presses for the next frame
        bool g_requested = false;

        std::atomic<uint64_t> g_presented{0};  // host frames that showed a new game frame (freeze watchdog)
                unsigned long long g_lastGameFrame = 0; // main thread: the game frame of the last kept picture
        std::chrono::steady_clock::time_point g_lastKeep;
        std::atomic<bool> g_writing{false};
        // The writer asks the main thread to release after-press targets once copies are collected or timed out.
        // Metal command buffers retain in-flight resources; unfinished staging buffers are never pooled.
        std::atomic<int> g_dropFrom{-1};
        std::mutex g_doneMutex;
        std::vector<std::string> g_doneToasts; // writer -> main thread
        std::string g_lastDir;
        std::chrono::steady_clock::time_point g_lastDirAt; // when the toast named it (lastCapture)

        fs::path folderRoot()
        {
            if (const char *e = sa_env::nonEmpty("SA_BUGSHOT_DIR"))
                return sa_util::pathOf(e);
            return sa_util::pathOf(core::host::capturesRoot());
        }

        void captureSize(int windowW, int windowH, int &w, int &h)
        {
            if (windowW <= 0 || windowH <= 0)
                windowW = 960, windowH = 540;
            w = std::min(windowW, g_maxWidth);
            h = std::max(2, static_cast<int>(static_cast<long long>(windowH) * w / windowW) & ~1);
            w &= ~1;
        }

        // dup-ok: writes this module's own state file; the same-named helpers write other files (mods list, mod manager ini)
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
            {
                std::lock_guard<std::mutex> lock(c->mutex);
                text += core::host::problemAnswers(c->answers);
            }
            text += core::host::problemLog();
            text += c->tail;
            if (!c->failedSlots.empty())
                text += "\nBug capture: failed readbacks\n" + c->failedSlots;
            std::ofstream(c->dir / "state.txt", std::ios::binary) << text;
        }

        // Writer thread only. The renderer publishes scalar candidates from one frame, never GPU or guest objects.
        void writeDrawSnapshot(const std::shared_ptr<Capture> &c)
        {
            if (!c->drawRequested)
                return;
            const auto frame = gsdrawsnapshot::wait(c->drawToken, 500);
            std::ofstream out(c->dir / "draw_ids.csv", std::ios::binary);
            if (!out)
            {
                c->tail += "\nDraw IDs: could not write draw_ids.csv\n";
                return;
            }
            if (!frame || frame->token != c->drawToken)
            {
                out << "# unavailable: no matching complete frame within the capture window\n";
                c->tail += "\nDraw IDs: unavailable (no matching frame)\n";
                return;
            }
            out << "# executor candidates before final diagnostic skips; upstream culling is not recorded\n"
                << "# RHI raster cull=none; native p0..p2=constant row 12..14; GS position unavailable\n"
                << "# flags: 1=textured 2=world 4=transient 8=indexed 16=one-pass 32=solid; kind=4294967295 is GS\n"
                << "# token=" << frame->token << " requested_ns=" << frame->requestedNs << " host_start_ns=" << frame->hostStartNs
                << " game_stamp_ns=" << frame->gameStampNs << " executed_ns=" << frame->executedNs
                << " candidates=" << frame->candidates << " dropped=" << frame->dropped << "\n"
                << "command,kind,mesh,texture,count,flags,fbp,zbp,tex_w,tex_h,zte,ztst,zmsk,ate,atst,aref,afail,abe,ba,bb,bc,bd,fix,p0,p1,p2,p3\n";
            for (const auto &d : frame->draws)
            {
                out << d.command << ',' << d.kind << ',' << std::hex << d.mesh << ',' << d.texture << std::dec
                    << ',' << d.count << ',' << d.flags << ',' << d.fbp << ',' << d.zbp << ',' << d.textureWidth << ',' << d.textureHeight
                    << ',' << unsigned(d.zte) << ',' << unsigned(d.ztst) << ',' << unsigned(d.zmsk)
                    << ',' << unsigned(d.ate) << ',' << unsigned(d.atst) << ',' << unsigned(d.aref) << ',' << unsigned(d.afail)
                    << ',' << unsigned(d.abe) << ',' << unsigned(d.ba) << ',' << unsigned(d.bb) << ',' << unsigned(d.bc)
                    << ',' << unsigned(d.bd) << ',' << unsigned(d.fix);
                for (float v : d.position)
                    out << ',' << v;
                out << '\n';
            }
            out.close();
            c->tail += out ? "\nDraw IDs: draw_ids.csv (one post-press executor frame; see timestamps)\n"
                           : "\nDraw IDs: could not finish draw_ids.csv\n";
        }

        void writer(std::shared_ptr<Capture> c)
        {
            const auto t0 = std::chrono::steady_clock::now();
            // The main thread must reach present() to submit these copies. Waiting here leaves it free to do so.
            const auto deadline = t0 + std::chrono::seconds(10);
            collectFrames(c->frames, c->before, deadline, [&](const Frame &f, const char *why) {
                c->failedSlots += fmt("  slot %d (%+.1f ms): %s\n", f.slot, f.ms, why);
                std::fprintf(stderr, "[bugshot] slot %d: %s\n", f.slot, why);
            });
            g_dropFrom.store(c->dropFrom, std::memory_order_release);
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
            { // what the game adds to the folder (San Andreas: the jitter ring as jitter_history.csv)
                const long long pressNs = std::chrono::duration_cast<std::chrono::nanoseconds>(c->pressed.time_since_epoch()).count();
                c->tail = core::host::problemFiles(c->snapshot, u8(c->dir), pressNs);
            }
            writeDrawSnapshot(c);
            sa_debug::device::writeJson(u8(c->dir / "device.json")); // docs/DEBUGGING.md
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
                r(fmt("%s %s frames=%zu files=%zu before=%d mb=%.1f write_ms=%.0f failed_readbacks=%s",
                      c->frames.empty() ? "error" : "ok", u8(c->dir).c_str(), c->frames.size(), written.load(), c->before,
                      bytes.load() / 1048576.0, ms, c->failedSlots.empty() ? "0" : "see state.txt"));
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
                dir = folderRoot() / sa_clock::localStamp("%Y%m%d-%H%M%S");
                for (int n = 2; fs::exists(dir, ec); ++n)
                    dir = folderRoot() / (sa_clock::localStamp("%Y%m%d-%H%M%S") + "_" + std::to_string(n));
            }
            g_afterThis = reason.empty() ? g_after : 0; // a bundle: the frames already kept, nothing after
            fs::create_directories(dir, ec);
            if (ec)
            {
                std::fprintf(stderr, "[bugshot] cannot make %s: %s\n", u8(dir).c_str(), ec.message().c_str());
                for (ps2control::Reply &r : replies)
                    r("error cannot make " + u8(dir));
                core::host::sayFor("Bug capture: cannot write " + u8(dir), ui::toast::kSeconds);
                return;
            }
            c->dir = dir;
            c->waiting = std::move(replies);
            c->reason = reason;
            if (reason.empty() && sa_env::is1("PS2X_F9_DRAW_IDS"))
            {
                c->drawRequested = true;
                c->drawToken = gsdrawsnapshot::request();
            }
            c->head = core::host::problemState(reason);
            const uint64_t processBytes = platform::memoryInfo().processBytes;
            c->head += processBytes ? fmt("\nprocess memory: %llu bytes (%.1f MiB)\n", (unsigned long long)processBytes, processBytes / 1048576.0)
                                    : "\nprocess memory: unavailable\n";
            core::host::problemFolderMade(u8(dir));
            for (const std::string &cmd : core::host::problemCommands())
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

        // main thread: queue all copies, then hand the results to the writer without waiting for the GPU.
        // dup-ok: ends this module's own capture / decode step; a different job from the launcher and installer finish() functions
        void finish()
        {
            std::shared_ptr<Capture> c = std::move(g_capture);
            g_phase = Phase::Idle;
            c->snapshot = core::host::problemSnapshot(); // now (the window ends with the after-press frames), formatted by the writer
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
                uint32_t width = 0, height = 0;
                if (!present::keptTextureSize(slots[i], width, height) || !height)
                    continue; // the writer will report a missing target
                if (width > (kMaxRawBytes - raw) / 3 / height)
                {
                    first = i + 1;
                    break;
                }
                raw += static_cast<size_t>(width) * height * 3;
            }
            for (size_t i = first; i < slots.size(); ++i)
            {
                Frame f;
                f.slot = slots[i];
                f.readback = present::readKeptAsync(f.slot);
                f.ms = std::chrono::duration<double, std::milli>(times[i] - c->pressed).count();
                c->frames.push_back(std::move(f));
            }
            c->before = std::max(0, c->before - static_cast<int>(first));
            c->dropFrom = g_before;
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            std::fprintf(stderr, "[bugshot] queued %zu frame readbacks in %.1f ms\n", c->frames.size(), ms);
            std::thread(writer, std::move(c)).detach();
        }

        // dup-ok: the per-frame hook of this module, registered once with the frame loop; trainer and recorder hooks do different things
        void frameHook(const ps2control::FrameAccess &frame)
        {
            const int dropFrom = g_dropFrom.exchange(-1, std::memory_order_acquire);
            if (dropFrom >= 0)
                present::dropKept(dropFrom);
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
                    begin(std::move(r), sa_util::pathOf(b.dir), b.reason);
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
            // frames for 100 ms (loading) every new picture counts.
            // SA_BUGSHOT_ALL_PRESENTS=1 (diagnostics): every presented picture, also the repeats of one game frame
            static const bool allPresents = sa_env::is1("SA_BUGSHOT_ALL_PRESENTS");
            const unsigned long long gameFrame = core::host::gameFrameCount();
            if (!allPresents && gameFrame == g_lastGameFrame && std::chrono::steady_clock::now() - g_lastKeep < std::chrono::milliseconds(100))
                return;
            g_lastGameFrame = gameFrame;
            g_lastKeep = std::chrono::steady_clock::now();
            int w = 0, h = 0;
            captureSize(frame.windowWidth, frame.windowHeight, w, h);
            const auto now = std::chrono::steady_clock::now();
            const auto t0 = now;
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
        // dup-ok: asks this module for a capture; input_router::request is about input routing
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

    std::string changedSettingsText()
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
        const fs::path ini = settings::iniPath();
        return fmt("settings not at their default (%d; %s):\n", n, ini.empty() ? "no settings file" : (u8(ini.filename()) + ": " + u8(ini)).c_str()) +
               (s.empty() ? "  (none)\n" : s);
    }

    std::string capturesFolder() { return u8(folderRoot()); }
    // dup-ok: the capture module's frame counter; the Android one reads device status
    unsigned long long presentedFrames() { return g_presented.load(std::memory_order_relaxed); }

    void installProblem()
    {
        ps2control::setFrameHook(frameHook);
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
        std::fprintf(stderr, "[bugshot] %s (controls.bugshot_key) saves %d frames before + %d after to %s\n",
                     platform::keyName(settings::value("controls.bugshot_key")), g_before, g_after, u8(folderRoot()).c_str());
    }

    void registerProblemSettings()
    {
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

    void problemFrame()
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
                core::host::problemSaved(g_lastDir); // (San Andreas: the zip is the report page's job, Tools: Report a problem)
            }
        }
        if (!core::toolkeys::pressed(core::toolkeys::Tool::BugCapture)) // the tool-key dispatcher (mode, chord)
            return;
        request(nullptr);
    }
}
