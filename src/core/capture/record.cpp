// [sa] Gameplay recording (record.h, docs/RECORDING.md).
//
// Threads:
// - main: the key / `record` command start and stop a Session. While one runs, the frame hook (after the window's
//   picture is drawn, before present) takes one picture per video frame on a fixed 1/fps grid: present::grab draws the
//   window as shown into the recording target at the recording size and queues an asynchronous copy (no GPU wait).
//   The indicator and the messages (start, saved, errors, disk space) are drawn in a Dear ImGui window of their own
//   that captures leave out: they never show in a recording, a screenshot or a bug capture.
// - audio: the output callback hands each finished block to tap(), which copies it into a lock-free ring (one writer,
//   one reader) and notes the time of its end. It never waits; a full ring drops sound.
// - worker (one per Session): hands copied frames to the encoder once the GPU is done with them, places the sound on
//   the same timeline (sample count from the start, re-anchored to the clock when they drift apart by more than 60 ms:
//   silence for a gap, samples cut for an excess), watches the disk, and at the end finishes the file.
// Video time: frame n at n / fps s after the start (steady clock); sound: sample n at n / 48000 s. One clock for both.
#include "core/capture/record.h"
#include "util/clock.h" // sa_clock: the one steady clock
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/strfmt.h" // sa_str::fmt
#include "util/u8path.h" // sa_util::u8
#include "util/show_folder.h" // the recordings folder in the file browser

#include "core/capture/record_encoder.h"
#include "core/input/tool_keys.h"
#include "platform/platform.h"
#include "render/presenter.h"
#include "rhi/rhi.h"
#include "runtime/ps2_audio_out.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h"
#include "ui/settings_menu.h"

#include "imgui.h"
#include "ui/gametext.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace core::record
{
    namespace
    {
        using sa_str::fmt; // printf into a std::string (util/strfmt.h); the default cap 1024 is this file's old buffer
        using sa_util::u8;  // path as UTF-8 text (util/u8path.h)


        std::string clockText(double seconds)
        {
            const int s = static_cast<int>(seconds);
            return s >= 3600 ? fmt("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60) : fmt("%02d:%02d", s / 60, s % 60);
        }

        // ---- sound: the output callback's blocks, one writer (audio thread) and one reader (worker) -------------------
        constexpr uint64_t kRingFrames = 1u << 18; // ~5.5 s at 48 kHz
        int16_t g_ring[kRingFrames * 2];
        std::atomic<uint64_t> g_written{0};      // frames written in all
        std::atomic<uint64_t> g_anchorFrame{0};  // the end of the last block ...
        std::atomic<int64_t> g_anchorNs{0};      // ... and when it was handed over (steady clock)
        std::atomic<uint64_t> g_readPos{0};      // the reader's position (frames)
        std::atomic<uint64_t> g_audioDropped{0}; // frames the ring had no room for
        std::atomic<const void *> g_reader{nullptr}; // the Session that reads the ring (one at a time)
        std::atomic<bool> g_syncTest{false};     // SA_RECORD_SYNCTEST: beeps in the recording's sound ...
        std::atomic<int64_t> g_syncT0Ns{0};      // ... every 2 s from here

        using sa_clock::nowNs; // util/clock.h

        // dup-ok: taps the recorder's own control; the launcher tap() is a UI event
        void tap(const int16_t *stereo, uint32_t frames)
        {
            const int64_t now = nowNs();
            const uint64_t w = g_written.load(std::memory_order_relaxed);
            if (w + frames - g_readPos.load(std::memory_order_acquire) > kRingFrames)
            {
                g_audioDropped.fetch_add(frames, std::memory_order_relaxed);
                return;
            }
            for (uint32_t i = 0; i < frames; ++i)
            {
                const size_t at = static_cast<size_t>((w + i) % kRingFrames) * 2u;
                g_ring[at] = stereo[i * 2u];
                g_ring[at + 1] = stereo[i * 2u + 1u];
            }
            if (g_syncTest.load(std::memory_order_relaxed)) // a 1 kHz beep of 100 ms every 2 s, on the recording only
            {
                const int64_t t0 = g_syncT0Ns.load(std::memory_order_relaxed);
                for (uint32_t i = 0; i < frames; ++i)
                {
                    const int64_t t = now - static_cast<int64_t>(frames - i) * 1000000000ll / kAudioRate - t0;
                    if (t < 0 || t % 2000000000ll >= 100000000ll)
                        continue;
                    const int16_t v = static_cast<int16_t>(12000.0 * std::sin(2.0 * 3.14159265358979 * 1000.0 * t / 1e9));
                    const size_t at = static_cast<size_t>((w + i) % kRingFrames) * 2u;
                    g_ring[at] = g_ring[at + 1] = v;
                }
            }
            g_anchorNs.store(now, std::memory_order_relaxed);
            g_anchorFrame.store(w + frames, std::memory_order_relaxed);
            g_written.store(w + frames, std::memory_order_release);
        }

        // ---- one recording (one file) ---------------------------------------------------------------------------
        struct Grabbed
        {
            std::shared_ptr<rhi::Readback> readback;
            int64_t frame = 0;
        };

        struct Session
        {
            EncoderConfig config;
            bool useFfmpeg = false;
            Clock::time_point t0;
            int part = 1;
            std::string base; // folder / <name prefix><stamp> (parts add _partN)
            // main <-> worker
            std::mutex mutex;
            std::condition_variable wake;
            std::deque<Grabbed> queue;
            std::vector<ps2control::Reply> stopReplies;
            std::atomic<bool> stopping{false}, finished{false}, failed{false}, started{false};
            std::atomic<uint64_t> frames{0}, dropped{0}, bytes{0};
            std::atomic<int> diskState{0}; // 0 fine, 1 under the warning level, 2 under the stop level
            std::string error;             // set by the worker before finished / failed
            std::string encoderName;       // main thread
            int64_t lastFrame = -1;    // main: the last grid frame taken
            double grabUsSum = 0.0;    // main: CPU time of the grabs (status)
            uint64_t grabN = 0;
            std::thread worker;
        };

        // settings (main thread)
        int g_fps = 30, g_size = 1080, g_quality = 1, g_maxMinutes = 0, g_encoder = 0;
        bool g_indicator = true;
        fs::path g_dataDir;
        std::string g_namePrefix; // install(): "sa_", "bully_"
        std::string g_ffmpeg;          // found at install
        bool g_ffmpegLooked = false;

        std::shared_ptr<Session> g_session;           // the recording in progress
        std::vector<std::shared_ptr<Session>> g_closing; // stopped ones still finishing their file
        std::chrono::steady_clock::time_point g_clipStart; // the first part's start (the indicator's time)
        std::mutex g_toastMutex;
        std::vector<std::pair<std::string, double>> g_toasts; // text and seconds; worker -> main thread (shown as notes)
        std::string g_note;                // the indicator window's own message (left out of the video) ...
        Clock::time_point g_noteUntil;     // ... shown until then
        bool g_warnedDisk = false;
        // disk space limits (MB): SA_RECORD_WARN_FREE_MB / SA_RECORD_MIN_FREE_MB, `record minfree` (tests)
        std::atomic<int64_t> g_warnMb{5 * 1024}, g_stopMb{2 * 1024};
        int g_splitSeconds = 0;        // SA_RECORD_SPLIT_SECONDS: split after this many seconds (tests); 0: the setting
        bool g_indicatorInCaptures = false; // SA_RECORD_INDICATOR_IN_CAPTURES=1: the indicator is left in (tests)
        std::string g_lastFile;

        void postToast(const std::string &text, double seconds)
        {
            std::lock_guard<std::mutex> lock(g_toastMutex);
            g_toasts.push_back({text, seconds});
        }

        // dup-ok: adds a line to the recorder log; the diag note() writes the debug overlay
        void note(const std::string &text, double seconds = 5.0)
        {
            g_note = text;
            g_noteUntil = Clock::now() + std::chrono::milliseconds(static_cast<int>(seconds * 1000));
        }

        const std::string &ffmpegPath()
        {
            if (!g_ffmpegLooked)
            {
                g_ffmpeg = findFfmpeg();
                g_ffmpegLooked = true;
            }
            return g_ffmpeg;
        }

        bool useFfmpeg()
        {
#if defined(__APPLE__)
            return g_encoder == 1;
#else
            return true;
#endif
        }

        fs::path recordingsDir()
        {
            if (const char *e = sa_env::nonEmpty("SA_RECORD_DIR"))
                return fs::u8path(e);
            const std::string ini = settings::state("record.dir");
            if (!ini.empty())
                return fs::u8path(ini);
            return (g_dataDir.empty() ? fs::current_path() : g_dataDir) / "recordings";
        }

        double freeGb(fs::path dir)
        {
            std::error_code ec;
            while (!dir.empty() && !fs::exists(dir, ec) && dir.has_parent_path() && dir.parent_path() != dir)
                dir = dir.parent_path(); // not made yet: the drive it will be on
            const fs::space_info s = fs::space(dir, ec);
            return ec ? -1.0 : static_cast<double>(s.available) / (1024.0 * 1024.0 * 1024.0);
        }

        void recordingSize(int &w, int &h)
        {
            int ww = 0, wh = 0;
            platform::windowSize(ww, wh);
            if (ww <= 0 || wh <= 0)
                ww = 1280, wh = 720;
            h = g_size > 0 ? std::min(wh, g_size) : wh;
            w = static_cast<int>(std::lround(static_cast<double>(ww) * h / wh));
            w = std::max(16, w & ~1);
            h = std::max(16, h & ~1);
        }

        // ---- worker -------------------------------------------------------------------------------------------
        // the sound read so far placed on the timeline at audioPos (samples since the start)
        void pumpAudio(Session &s, Encoder &enc, int64_t &audioPos, int64_t t0Ns, bool final, int64_t endPos)
        {
            constexpr int64_t kTolerance = kAudioRate * 60 / 1000; // 60 ms
            std::vector<int16_t> silence;
            auto emitSilence = [&](int64_t n) {
                while (n > 0)
                {
                    const uint32_t k = static_cast<uint32_t>(std::min<int64_t>(n, 4800));
                    silence.assign(static_cast<size_t>(k) * 2u, 0);
                    enc.audio(silence.data(), k, audioPos);
                    audioPos += k;
                    n -= k;
                }
            };
            // a stopped recording reads no more (the next one may have started on the ring): it only pads to its end
            const bool reading = g_reader.load(std::memory_order_acquire) == &s;
            const uint64_t w = reading ? g_written.load(std::memory_order_acquire) : 0;
            uint64_t r = reading ? g_readPos.load(std::memory_order_relaxed) : 0;
            const int64_t anchorNs = g_anchorNs.load(std::memory_order_relaxed);
            const uint64_t anchorFrame = g_anchorFrame.load(std::memory_order_relaxed);
            if (w > r)
            {
                // where sample r belongs on the timeline, from the clock
                const double wallPos = (anchorNs - t0Ns) * 1e-9 * kAudioRate - static_cast<double>(anchorFrame - r);
                const int64_t drift = static_cast<int64_t>(std::llround(wallPos)) - audioPos;
                if (drift > kTolerance) // sound missing (no output for a while, underruns): silence up to here
                    emitSilence(drift);
                else if (drift < -kTolerance) // more sound than time: the excess is cut
                    r += static_cast<uint64_t>(std::min<int64_t>(-drift, static_cast<int64_t>(w - r)));
                std::vector<int16_t> block;
                while (r < w)
                {
                    const uint32_t k = static_cast<uint32_t>(std::min<uint64_t>(w - r, 4800));
                    block.resize(static_cast<size_t>(k) * 2u);
                    for (uint32_t i = 0; i < k; ++i)
                    {
                        const size_t at = static_cast<size_t>((r + i) % kRingFrames) * 2u;
                        block[i * 2u] = g_ring[at];
                        block[i * 2u + 1u] = g_ring[at + 1];
                    }
                    if (audioPos >= 0)
                        enc.audio(block.data(), k, audioPos);
                    audioPos += k;
                    r += k;
                }
                g_readPos.store(r, std::memory_order_release);
            }
            else
            {
                // no sound arriving (no audio device, a muted hidden run): silence keeps the track as long as the video
                const int64_t now = nowNs();
                const bool quiet = anchorNs == 0 || now - anchorNs > 300000000ll;
                const int64_t target = static_cast<int64_t>((now - t0Ns) * 1e-9 * kAudioRate) - kAudioRate / 4;
                if (quiet && reading && audioPos < target)
                    emitSilence(target - audioPos);
            }
            if (final && audioPos < endPos)
                emitSilence(endPos - audioPos);
        }

        // the worker's last step: who asked for the stop gets the answer (one who asks from now on: stop())
        void answerStops(Session &s, const std::string &answer)
        {
            std::vector<ps2control::Reply> replies;
            {
                std::lock_guard<std::mutex> lock(s.mutex);
                replies.swap(s.stopReplies);
                s.finished.store(true);
            }
            for (auto &r : replies)
                r(answer);
        }

        // dup-ok: the encoder thread of this module; each mod/sfx/tex worker is its own thread body
        void workerMain(std::shared_ptr<Session> s)
        {
            std::unique_ptr<Encoder> enc = s->useFfmpeg ? makeFfmpegEncoder() : makeSystemEncoder();
            std::string error;
            if (!enc || !enc->start(s->config, error))
            {
                s->error = enc ? error : "no encoder in this build";
                std::fprintf(stderr, "[record] cannot start %s: %s\n", s->config.path.c_str(), s->error.c_str());
                s->failed.store(true);
                answerStops(*s, "error " + s->error);
                return;
            }
            s->started.store(true);
            const int64_t t0Ns = std::chrono::duration_cast<std::chrono::nanoseconds>(s->t0.time_since_epoch()).count();
            int64_t audioPos = 0;
            auto lastStat = Clock::now() - std::chrono::seconds(5);
            const fs::path file = fs::u8path(s->config.path);
            const fs::path dir = file.parent_path();

            int64_t lastVideo = -1;
            Clock::time_point stopDeadline{};
            for (;;)
            {
                Grabbed g;
                bool have = false, stopping = false;
                {
                    std::unique_lock<std::mutex> lock(s->mutex);
                    s->wake.wait_for(lock, std::chrono::milliseconds(8), [&] {
                        return s->stopping.load() || (!s->queue.empty() && s->queue.front().readback->done());
                    });
                    stopping = s->stopping.load();
                    if (stopping && stopDeadline == Clock::time_point{}) // the copies still on the GPU get 0.5 s in all
                        stopDeadline = Clock::now() + std::chrono::milliseconds(500);
                    if (!s->queue.empty() && (s->queue.front().readback->done() || stopping))
                    {
                        g = std::move(s->queue.front());
                        s->queue.pop_front();
                        have = true;
                    }
                }
                if (have)
                {
                    // at the stop the last copies may still be on the GPU: wait for them (the main thread keeps presenting)
                    while (!g.readback->done() && stopping && Clock::now() < stopDeadline)
                        std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    if (g.readback->done() && !g.readback->failed() &&
                        enc->video(g.readback->data(), g.readback->rowPitch(), g.frame))
                    {
                        s->frames.fetch_add(1, std::memory_order_relaxed);
                        lastVideo = std::max(lastVideo, g.frame);
                    }
                    else
                        s->dropped.fetch_add(1, std::memory_order_relaxed);
                    g.readback.reset(); // the staging memory goes back to its pool
                }
                if (enc->broken()) // what there is gets finished and the player is told now, not after an hour of sound alone
                    break;
                pumpAudio(*s, *enc, audioPos, t0Ns, false, 0);
                if (Clock::now() - lastStat > std::chrono::seconds(1))
                {
                    lastStat = Clock::now();
                    std::error_code ec;
                    uint64_t bytes = fs::file_size(file, ec);
                    if (ec) // the ffmpeg encoder's parts
                    {
                        bytes = 0;
                        for (const char *suffix : {".video.mp4", ".audio.wav"})
                        {
                            const uint64_t b = fs::file_size(dir / (u8(file.stem()) + suffix), ec);
                            bytes += ec ? 0 : b;
                        }
                    }
                    s->bytes.store(bytes, std::memory_order_relaxed);
                    const double gb = freeGb(dir);
                    const double warnGb = g_warnMb.load() / 1024.0, stopGb = g_stopMb.load() / 1024.0;
                    s->diskState.store(gb < 0.0 ? 0 : gb < stopGb ? 2 : gb < warnGb ? 1 : 0, std::memory_order_relaxed);
                }
                if (stopping && !have)
                {
                    bool empty;
                    {
                        std::lock_guard<std::mutex> lock(s->mutex);
                        empty = s->queue.empty();
                    }
                    if (empty)
                        break;
                }
            }
            // the sound up to the end of the last frame
            const int64_t endPos = lastVideo < 0 ? 0 : (lastVideo + 1) * kAudioRate / s->config.fps;
            pumpAudio(*s, *enc, audioPos, t0Ns, true, endPos);
            const bool ok = enc->finish(lastVideo + 1, error);
            enc.reset();
            std::error_code ec;
            const uint64_t bytes = fs::file_size(file, ec);
            if (!ec)
                s->bytes.store(bytes);
            const double seconds = (lastVideo + 1) / static_cast<double>(s->config.fps);
            std::string answer;
            if (ok)
            {
                answer = fmt("ok %s seconds=%.2f frames=%llu dropped=%llu mb=%.1f audio_dropped=%llu", s->config.path.c_str(), seconds,
                             static_cast<unsigned long long>(s->frames.load()), static_cast<unsigned long long>(s->dropped.load()),
                             s->bytes.load() / 1048576.0, static_cast<unsigned long long>(g_audioDropped.load()));
                std::fprintf(stderr, "[record] finished %s: %.1f s, %llu frames (%llu dropped), %.1f MB\n", s->config.path.c_str(),
                             seconds, static_cast<unsigned long long>(s->frames.load()),
                             static_cast<unsigned long long>(s->dropped.load()), s->bytes.load() / 1048576.0);
                postToast("Recording saved: " + s->config.path, 6.0);
            }
            else
            {
                s->error = error;
                answer = "error " + error;
                std::fprintf(stderr, "[record] %s: %s\n", s->config.path.c_str(), error.c_str());
                postToast("Recording failed: " + error, 20.0); // it names files: time to read it
            }
            s->failed.store(!ok);
            answerStops(*s, answer);
        }

        // ---- main thread: start / stop ---------------------------------------------------------------------------
        void stop(ps2control::Reply reply, const char *why);

        // dup-ok: starts this module's own job (recording, profile page, touch editor); each is a different state machine
        bool start(std::string &message, int part = 1, const std::string &base = {})
        {
            if (g_session)
            {
                message = "already recording " + g_session->config.path;
                return false;
            }
            const bool ff = useFfmpeg();
            if (ff && ffmpegPath().empty())
            {
                message = "no ffmpeg found: install it (or set SA_RECORD_FFMPEG); see docs/RECORDING.md";
                return false;
            }
#if !defined(__APPLE__)
            (void)ff;
#endif
            const fs::path dir = recordingsDir();
            std::error_code ec;
            fs::create_directories(dir, ec);
            if (ec || !fs::is_directory(dir, ec))
            {
                message = "cannot make the folder " + u8(dir);
                return false;
            }
            const double gb = freeGb(dir);
            const double stopGb = g_stopMb.load() / 1024.0;
            if (gb >= 0.0 && gb < stopGb)
            {
                message = fmt("only %.1f GB free in %s: not recording", gb, u8(dir).c_str());
                return false;
            }
            auto s = std::make_shared<Session>();
            s->part = part;
            s->base = base.empty() ? u8(dir / fs::u8path(g_namePrefix + sa_clock::localStamp("%Y%m%d-%H%M%S"))) : base;
            std::string path = s->base + (part > 1 ? fmt("_part%d", part) : std::string()) + ".mp4";
            for (int n = 2; fs::exists(fs::u8path(path), ec); ++n) // two starts in one second
                path = s->base + fmt("_%d", n) + (part > 1 ? fmt("_part%d", part) : std::string()) + ".mp4";
            s->config.path = path;
            recordingSize(s->config.width, s->config.height);
            s->config.fps = g_fps;
            const double bitsPerPixel = g_quality == 0 ? 0.08 : g_quality == 2 ? 0.3 : 0.15;
            s->config.videoKbps = std::clamp(static_cast<int>(s->config.width * s->config.height * g_fps * bitsPerPixel / 1000.0), 1500, 80000);
            s->config.ffmpeg = ffmpegPath();
            s->useFfmpeg = ff;
            s->encoderName = ff ? "ffmpeg (libx264 / AAC)" : "AVFoundation (H.264 / AAC)";
            s->t0 = Clock::now();
            g_readPos.store(g_written.load()); // only sound from now on
            g_audioDropped.store(0);
            g_syncT0Ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(s->t0.time_since_epoch()).count());
            g_reader.store(s.get(), std::memory_order_release);
            ps2AudioSetTap(&tap);
            s->worker = std::thread(workerMain, s);
            g_session = s;
            if (part == 1)
                g_clipStart = s->t0;
            g_warnedDisk = false;
            g_lastFile = path;
            message = path;
            std::fprintf(stderr, "[record] recording %dx%d at %d fps (%d kbit/s, %s) to %s\n", s->config.width, s->config.height,
                         s->config.fps, s->config.videoKbps, ff ? "ffmpeg" : "system encoder", path.c_str());
            note("Recording to " + path, 5.0);
            return true;
        }

        // dup-ok: stops the recorder; the CLEO stop() ends a script
        void stop(ps2control::Reply reply, const char *why)
        {
            if (!g_session)
            {
                if (reply)
                    reply("error not recording");
                return;
            }
            std::shared_ptr<Session> s = std::move(g_session);
            ps2AudioSetTap(nullptr);
            g_reader.store(nullptr, std::memory_order_release);
            bool ended;
            {
                std::lock_guard<std::mutex> lock(s->mutex);
                ended = s->finished.load();
                if (reply && !ended)
                    s->stopReplies.push_back(std::move(reply));
                s->stopping.store(true);
            }
            if (reply && ended) // it has ended by itself
                reply("error " + s->error);
            s->wake.notify_all();
            std::fprintf(stderr, "[record] stopping (%s): %s\n", why, s->config.path.c_str());
            g_closing.push_back(std::move(s));
        }

        // dup-ok: starts or stops the recorder; the widget and trainer toggles are other controls
        void toggle()
        {
            if (g_session)
                return stop(nullptr, "key");
            std::string message;
            if (!start(message))
                note("Recording: " + message);
        }

        // ---- frame hook (main thread, after the window's picture is drawn) -----------------------------------------
        // dup-ok: the per-frame hook of this module, registered once with the frame loop; trainer and recorder hooks do different things
        void frameHook(const ps2control::FrameAccess &frame)
        {
            Session *s = g_session.get();
            if (!s || !frame.grab) // nothing at all while not recording
                return;
            const auto now = Clock::now();
            const double x = std::chrono::duration<double>(now - s->t0).count() * s->config.fps;
            // the grid frame this host frame stands for; a host frame late by less than half a frame still takes the next
            int64_t n = static_cast<int64_t>(std::llround(x));
            if (n <= s->lastFrame)
            {
                if (x > s->lastFrame + 0.5)
                    n = s->lastFrame + 1;
                else
                    return;
            }
            {
                std::lock_guard<std::mutex> lock(s->mutex);
                // the encoder is behind (or still starting): this frame is skipped (the video holds the last one)
                if (s->queue.size() >= (s->started.load(std::memory_order_relaxed) ? 8u : 16u))
                {
                    s->dropped.fetch_add(1, std::memory_order_relaxed);
                    s->lastFrame = n;
                    return;
                }
            }
            const auto t0 = Clock::now();
            std::shared_ptr<rhi::Readback> rb = frame.grab(s->config.width, s->config.height);
            s->grabUsSum += std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
            ++s->grabN;
            s->lastFrame = n;
            if (!rb)
            {
                s->dropped.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            {
                std::lock_guard<std::mutex> lock(s->mutex);
                s->queue.push_back({std::move(rb), n});
            }
            s->wake.notify_one();
        }

        std::string status()
        {
            const fs::path dir = recordingsDir();
            if (!g_session)
                return fmt("ok recording=0 dir=%s free_gb=%.1f encoder=%s ffmpeg=%s last=%s", u8(dir).c_str(), freeGb(dir),
                           useFfmpeg() ? "ffmpeg" : "system", ffmpegPath().empty() ? "-" : ffmpegPath().c_str(),
                           g_lastFile.empty() ? "-" : g_lastFile.c_str());
            Session &s = *g_session;
            size_t queued;
            {
                std::lock_guard<std::mutex> lock(s.mutex);
                queued = s.queue.size();
            }
            return fmt("ok recording=1 file=%s size=%dx%d fps=%d kbps=%d seconds=%.1f frames=%llu dropped=%llu queued=%zu mb=%.1f "
                       "grab_us=%.0f audio_dropped=%llu encoder=%s dir=%s free_gb=%.1f",
                       s.config.path.c_str(), s.config.width, s.config.height, s.config.fps, s.config.videoKbps,
                       std::chrono::duration<double>(Clock::now() - s.t0).count(), static_cast<unsigned long long>(s.frames.load()),
                       static_cast<unsigned long long>(s.dropped.load()), queued, s.bytes.load() / 1048576.0,
                       s.grabN ? s.grabUsSum / s.grabN : 0.0, static_cast<unsigned long long>(g_audioDropped.load()),
                       s.encoderName.c_str(), u8(dir).c_str(), freeGb(dir));
        }

        std::string liveText()
        {
            if (!g_session)
                return ui::gametext::tagged("Not recording. Folder: {0}.", {u8(recordingsDir())});
            const double t = std::chrono::duration<double>(Clock::now() - g_clipStart).count();
            return ui::gametext::tagged("Recording {0}, {1} MB: {2}.", {clockText(t), fmt("%.1f", g_session->bytes.load() / 1048576.0), g_session->config.path});
        }

        void openFolder()
        {
            const fs::path dir = recordingsDir();
            std::error_code ec;
            fs::create_directories(dir, ec);
            if (ps2control::hiddenMode()) // test runs open nothing on the desktop
                return;
            sa_util::showFolder(dir); // [core] the one copy (util/show_folder.h); a phone or tablet: nothing to open it with
        }

        // the indicator and the messages: a window of its own that every capture leaves out
        void drawIndicator()
        {
            const bool noteOn = !g_note.empty() && Clock::now() < g_noteUntil;
            const bool dot = g_session && g_indicator;
            if (!dot && !noteOn)
            {
                present::setCaptureHiddenList(nullptr);
                return;
            }
            const ImGuiViewport *vp = ImGui::GetMainViewport();
            const float size = std::max(14.0f, vp->Size.y / 48.0f);
            ImFont *font = ImGui::GetFont();
            std::string line;
            if (dot)
            {
                const double t = std::chrono::duration<double>(Clock::now() - g_clipStart).count();
                line = fmt("REC  %s   %.1f MB", clockText(t).c_str(), g_session->bytes.load() / 1048576.0);
            }
            const std::string msg = noteOn ? g_note : std::string();
            const ImVec2 a = font->CalcTextSizeA(size, FLT_MAX, 0.0f, line.c_str());
            const float pad = size * 0.45f, dotR = size * 0.38f;
            const float wrap = vp->Size.x * 0.9f - pad * 2.0f; // a long folder wraps
            const ImVec2 b = font->CalcTextSizeA(size * 0.8f, FLT_MAX, wrap, msg.c_str());
            const float recW = dot ? a.x + dotR * 2.0f + pad * 3.0f : 0.0f;
            const float w = std::max(recW, noteOn ? b.x + pad * 2.0f : 0.0f);
            const float h = (dot ? a.y + pad * 2.0f : 0.0f) + (noteOn ? b.y + pad * (dot ? 1.0f : 2.0f) : 0.0f);
            ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + (vp->Size.x - w) * 0.5f, vp->Pos.y + size * 0.6f));
            ImGui::SetNextWindowSize(ImVec2(w, h));
            const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus;
            if (ImGui::Begin("##sa_record_indicator", nullptr, flags))
            {
                ImDrawList *dl = ImGui::GetWindowDrawList();
                const ImVec2 p = ImGui::GetWindowPos();
                dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(0, 0, 0, 150), size * 0.3f);
                float y = p.y;
                if (dot)
                {
                    const float x0 = p.x + (w - recW) * 0.5f; // the REC line centred
                    const bool blink = std::chrono::duration<double>(Clock::now() - g_clipStart).count() - std::floor(
                                           std::chrono::duration<double>(Clock::now() - g_clipStart).count()) < 0.7;
                    dl->AddCircleFilled(ImVec2(x0 + pad + dotR, y + pad + a.y * 0.5f), dotR,
                                        blink ? IM_COL32(230, 30, 30, 255) : IM_COL32(120, 20, 20, 255));
                    dl->AddText(font, size, ImVec2(x0 + pad * 2.0f + dotR * 2.0f, y + pad), IM_COL32(255, 255, 255, 240), line.c_str());
                    y += a.y + pad * 2.0f;
                }
                if (noteOn)
                    dl->AddText(font, size * 0.8f, ImVec2(p.x + pad, y + (dot ? 0.0f : pad)), IM_COL32(230, 230, 230, 240), msg.c_str(),
                                nullptr, wrap);
                present::setCaptureHiddenList(g_indicatorInCaptures ? nullptr : dl);
            }
            ImGui::End();
        }

        // SA_RECORD_SYNCTEST=1: a white square at the top left for 100 ms every 2 s from the start, in the video (the
        // matching beeps are put into the recording's sound by tap()): tools/record_sync.py measures their offset
        void drawSyncFlash()
        {
            if (!g_session || !g_syncTest.load(std::memory_order_relaxed))
                return;
            const int64_t t = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - g_session->t0).count();
            if (t % 2000000000ll >= 100000000ll)
                return;
            const ImGuiViewport *vp = ImGui::GetMainViewport();
            const float side = vp->Size.y * 0.15f;
            ImGui::GetForegroundDrawList()->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + side, vp->Pos.y + side), IM_COL32(255, 255, 255, 255));
        }
    }

    void registerSettings()
    {
        const settings::Rows recording{"Recording", "Recording"}, recordingVideo{"Recording", "Video"},
            recordingFiles{"Recording", "Files"};
        settings::Rows{"Keyboard & mouse", "Menus"}.menuKey(
            "controls.record_key", "Record video",
            "Starts and stops video recording.",
            platform::KEY_F12);

        settings::Spec s = recording.spec("record.toggle", "Start / stop recording",
                                          "Records the picture and sound to an MP4 file.",
                                          settings::Type::Action);
        s.helpExtra = [] { return liveText(); };
        s.button = "Start / stop";
        s.onChange = [](int) { toggle(); };
        settings::add(s);

        s = recording.spec("record.open_folder", "Recordings folder",
                           "Shows your recordings. The game never deletes them.",
                           settings::Type::Action);
        s.helpExtra = [] { return ui::gametext::tagged("Now: {0} ({1} GB free).", {u8(recordingsDir()), fmt("%.1f", freeGb(recordingsDir()))}); };
        s.button = "Open folder";
        s.onChange = [](int) { openFolder(); };
        settings::add(s);

        recordingVideo.choice("record.fps", "Frame rate",
                              "Frames per second of the video. 60 costs the game a little more and makes larger files.",
                              {{"30", 30}, {"60", 60}}, 30, "SA_RECORD_FPS", [](int v) { g_fps = v == 60 ? 60 : 30; });

        recordingVideo.choice("record.size", "Resolution",
                              "Video height. Applies to the next recording.",
                              {{"Window size", 0}, {"1080p", 1080}, {"720p", 720}}, 1080, "SA_RECORD_SIZE",
                              [](int v) { g_size = std::max(0, v); });

        recordingVideo.choice("record.quality", "Quality",
                              "Higher quality makes bigger files.",
                              {{"Small", 0}, {"Normal", 1}, {"High", 2}}, 1, "SA_RECORD_QUALITY",
                              [](int v) { g_quality = std::clamp(v, 0, 2); });

        recordingVideo.toggle("record.indicator", "Recording indicator",
                              "A red dot while recording. It is not in the video.",
                              1, {}, [](int v) { g_indicator = v != 0; });

        recordingFiles.choice("record.max_minutes", "Split files after",
                              "Starts a new file after this long.",
                              {{"Off", 0}, {"10 min", 10}, {"30 min", 30}, {"60 min", 60}}, 0, "SA_RECORD_MAX_MINUTES",
                              [](int v) { g_maxMinutes = std::max(0, v); });

        s = recordingFiles.spec("record.encoder", "Encoder", {}, settings::Type::Choice);
#if defined(__APPLE__)
        s.help = "System: macOS's own H.264 / AAC encoders (hardware). ffmpeg: an installed ffmpeg program (libx264).";
        s.choices = {{"System", 0}, {"ffmpeg", 1}};
#else
        s.help = "Recording uses an installed ffmpeg program (libx264 / AAC); the game does not ship one.";
        s.choices = {{"ffmpeg", 0}};
#endif
        s.helpExtra = [] { return ffmpegPath().empty() ? std::string(TR_NOOP("No ffmpeg found.")) : "ffmpeg: " + ffmpegPath() + "."; };
        s.defaultValue = 0;
        s.env = "SA_RECORD_ENCODER";
        s.onChange = [](int v) { g_encoder = v; };
        settings::add(s);
    }

    void install(const fs::path &dataDir, const std::string &namePrefix)
    {
        g_dataDir = dataDir;
        g_namePrefix = namePrefix;
        if (sa_env::is1("SA_RECORD_SYNCTEST"))
            g_syncTest.store(true);
        if (sa_env::is1("SA_RECORD_INDICATOR_IN_CAPTURES"))
            g_indicatorInCaptures = true;
        g_warnMb.store(sa_env::int64Or("SA_RECORD_WARN_FREE_MB", 5 * 1024));
        g_stopMb.store(sa_env::int64Or("SA_RECORD_MIN_FREE_MB", 2 * 1024));
        g_splitSeconds = static_cast<int>(sa_env::int64Or("SA_RECORD_SPLIT_SECONDS", 0));
        ps2control::addFrameHook(frameHook);
        // record start|stop|status|dir [folder]
        ps2control::addCommand("record", [](const std::string &args, ps2control::Reply reply) {
            if (args == "start")
            {
                std::string message;
                return reply(start(message) ? "ok recording " + message : "error " + message);
            }
            if (args == "stop")
                return stop(std::move(reply), "command");
            if (args.empty() || args == "status")
                return reply(status());
            if (args.rfind("minfree ", 0) == 0) // minfree <stop MB> [<warn MB>]: the disk space limits (tests)
            {
                long long stopMb = 0, warnMb = -1;
                if (std::sscanf(args.c_str() + 8, "%lld %lld", &stopMb, &warnMb) < 1)
                    return reply("error usage: record minfree <stop MB> [<warn MB>]");
                g_stopMb.store(stopMb);
                if (warnMb >= 0)
                    g_warnMb.store(warnMb);
                return reply(fmt("ok stop_mb=%lld warn_mb=%lld", static_cast<long long>(g_stopMb.load()),
                                 static_cast<long long>(g_warnMb.load())));
            }
            if (args.rfind("dir", 0) == 0)
            {
                const std::string dir = args.size() > 4 ? args.substr(4) : std::string();
                settings::setState({{"record.dir", dir}});
                return reply("ok " + u8(recordingsDir()));
            }
            reply("error usage: record start|stop|status|dir [folder]|minfree <stop MB> [<warn MB>]");
        });
        std::fprintf(stderr, "[record] %s (controls.record_key) records to %s\n",
                     platform::keyName(settings::value("controls.record_key")), u8(recordingsDir()).c_str());
    }

    void frame()
    {
        // finished files: their toasts, their threads
        {
            std::vector<std::pair<std::string, double>> toasts;
            {
                std::lock_guard<std::mutex> lock(g_toastMutex);
                toasts.swap(g_toasts);
            }
            for (const auto &[text, seconds] : toasts)
                note(text, seconds);
            for (auto it = g_closing.begin(); it != g_closing.end();)
                if ((*it)->finished.load())
                {
                    if ((*it)->worker.joinable())
                        (*it)->worker.join();
                    it = g_closing.erase(it);
                }
                else
                    ++it;
        }
        if (g_session)
        {
            Session &s = *g_session;
            if (s.failed.load()) // the encoder did not start, or ended by itself (the worker has left a toast then)
            {
                const std::string error = s.error;
                const bool started = s.started.load();
                stop(nullptr, "encoder failed");
                if (!started)
                    note("Recording failed: " + error, 20.0);
            }
            else if (s.diskState.load() == 2)
            {
                stop(nullptr, "disk nearly full");
                note(fmt("Recording stopped: less than %.1f GB free", g_stopMb.load() / 1024.0));
            }
            else
            {
                if (s.diskState.load() == 1 && !g_warnedDisk)
                {
                    g_warnedDisk = true;
                    note(fmt("Less than %.1f GB free: recording stops at %.1f GB", g_warnMb.load() / 1024.0, g_stopMb.load() / 1024.0),
                         8.0);
                }
                const int split = g_splitSeconds > 0 ? g_splitSeconds : g_maxMinutes * 60;
                if (split > 0 && Clock::now() - s.t0 >= std::chrono::seconds(split)) // the next part
                {
                    const std::string base = s.base;
                    const int part = s.part + 1;
                    stop(nullptr, "split");
                    std::string message;
                    if (!start(message, part, base))
                        note("Recording: " + message);
                }
            }
        }
        drawSyncFlash();
        drawIndicator();
        if (!toolkeys::pressed(toolkeys::Tool::Record)) // [sa] the tool-key dispatcher (mode, chord)
            return;
        toggle();
    }

    void shutdown()
    {
        if (g_session)
            stop(nullptr, "game closing");
        // the files are finished on their workers; the quit watchdog ends the process after 3 s, so wait at most 2.5 s
        const auto until = Clock::now() + std::chrono::milliseconds(2500);
        for (auto &s : g_closing)
        {
            while (!s->finished.load() && Clock::now() < until)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            if (s->worker.joinable())
            {
                if (s->finished.load())
                    s->worker.join();
                else
                    s->worker.detach();
            }
        }
        g_closing.clear();
    }

    void showMessage(const std::string &text, double seconds) { postToast(text, seconds); }

    // dup-ok: the recorder's status line; the coop and limits ones describe other state
    std::string statusText()
    {
        return g_session ? status() : std::string("not recording");
    }
}
