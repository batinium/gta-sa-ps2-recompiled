// [gta-recomp] Host audio output for the SPU2 mix: a ring buffer filled in IOP time (PS2IopHostAdapter::audioSamples)
// and drained by the platform layer's audio callback (SDL3 audio stream) at 48 kHz stereo.
// The emulator produces audio in bursts (IOP time is caught up with the host clock once per IOP batch), so the
// buffer keeps a target fill that adapts: it starts at 60 ms, grows by 30 ms after every underrun (max 250 ms) and
// shrinks back by ~1 ms per second. Clock drift is absorbed by resampling within +-0.5% (inaudible), never by the
// large pitch swings an earlier version used. After an underrun playback waits for the target fill before
// resuming (one short gap instead of a crackle). PS2X_AUDIO_STATS=1 prints underruns / fill every 5 s.
#include "runtime/ps2_audio_out.h"
#include "runtime/ps2_audio_ahead.h"
#include "runtime/ps2_game_held.h" // [sa]
#include "runtime/ps2_control.h"

#include "platform/platform.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>
#include "runtime/ps2_host_std.h"

namespace
{
    constexpr uint32_t kRate = 48000u;
    constexpr size_t kCapacityFrames = kRate;             // 1 s ring
    const bool g_legacy = std::getenv("PS2X_AUDIO_LEGACY") != nullptr; // [gta-recomp] the old sizing (60 ms) and +-0.5% clamp
    // [gta-recomp] 120 ms: the game thread produces the sound, and a frame hitch of 100 ms (seen under load) between two
    // pushes must not drain a 60 ms ring
    const double kMinTargetFrames = kRate * (g_legacy ? 0.06 : 0.12);
    constexpr double kMaxTargetFrames = kRate * 0.35;     // 350 ms
    constexpr double kMaxRateOffset = 0.005;              // +-0.5% resampling for drift
    constexpr size_t kMaxQueuedFrames = kRate * 60 / 100; // hard latency cap (600 ms)

    std::mutex g_mutex;
    std::vector<int16_t> g_ring(kCapacityFrames * 2u);
    size_t g_read = 0, g_write = 0, g_queued = 0;
    double g_frac = 0.0; // fractional position between g_read and g_read + 1
    double g_rate = 1.0; // smoothed playback rate
    double g_target = kMinTargetFrames; // adaptive target fill
    bool g_primed = false;
    int16_t g_last[2] = {0, 0};
    bool g_started = false;
    FILE *g_dump = nullptr; // PS2X_AUDIO_DUMP=<file.wav>: everything the SPU2 produced
    uint32_t g_dumpFrames = 0;
    std::mutex g_dumpMutex; // [sa] the dump can be started / stopped while playing (ps2AudioDumpStart)
    uint64_t g_underrunFrames = 0, g_underruns = 0, g_droppedFrames = 0, g_playedFrames = 0, g_pushedFrames = 0;
    double g_minRate = 2.0, g_maxRate = 0.0;
    std::atomic<uint64_t> g_underrunsTotal{0};
    std::atomic<float> g_queuedMs{0.0f};
    std::atomic<uint64_t> g_producedTotal{0};                // frames pushed since the first (ps2AudioProducedAheadMs)
    std::atomic<double> g_letGoMs{0.0};                      // ps2AudioAheadOver
    std::chrono::steady_clock::time_point g_firstPush{};

    // [gta-recomp] PS2X_AUDIO_SIM=1: a virtual output device (a thread that pulls the callback at the real 48 kHz
    // pace, 1024 frames at a time, and throws the sound away, or writes it to PS2X_AUDIO_OUT_DUMP=<file.wav>). It
    // lets hidden test runs (no device, muted) measure underruns, callback timing and the post-ring signal.
    std::atomic<bool> g_simStop{false};
    std::thread g_simThread;
    FILE *g_outDump = nullptr;
    uint32_t g_outDumpFrames = 0;
    double g_cbMaxGapMs = 0.0, g_pushMaxGapMs = 0.0; // 5 s windows (g_mutex)
    std::chrono::steady_clock::time_point g_lastCb{}, g_lastPush{};

    // [gta-recomp] movie sound (g_mutex): mixed 1:1 after the SPU2 output
    std::vector<int16_t> g_movieRing(kCapacityFrames * 2u);
    size_t g_movieRead = 0, g_movieWrite = 0, g_movieQueued = 0;
    std::atomic<uint64_t> g_moviePlayed{0};

    // [gta-recomp] player settings (ps2AudioSetVolume / SetOutputMode / SetMuted): gains in 1/65536
    std::atomic<int> g_masterGain{65536}, g_movieGain{65536};
    std::atomic<int> g_outputMode{0};
    std::atomic<bool> g_muted{false};

    void writeWavHeader(FILE *f, uint32_t frames)
    {
        const uint32_t dataBytes = frames * 4u;
        const uint32_t riffSize = 36u + dataBytes;
        const uint16_t fmt[] = {1, 2};
        const uint32_t rate = kRate, byteRate = kRate * 4u;
        const uint16_t align = 4, bits = 16;
        const uint32_t fmtSize = 16;
        std::fseek(f, 0, SEEK_SET);
        std::fwrite("RIFF", 1, 4, f);
        std::fwrite(&riffSize, 4, 1, f);
        std::fwrite("WAVEfmt ", 1, 8, f);
        std::fwrite(&fmtSize, 4, 1, f);
        std::fwrite(fmt, 2, 2, f);
        std::fwrite(&rate, 4, 1, f);
        std::fwrite(&byteRate, 4, 1, f);
        std::fwrite(&align, 2, 1, f);
        std::fwrite(&bits, 2, 1, f);
        std::fwrite("data", 1, 4, f);
        std::fwrite(&dataBytes, 4, 1, f);
        std::fseek(f, 0, SEEK_END);
    }

    int16_t at(size_t frame, int channel) { return g_ring[(frame % kCapacityFrames) * 2u + channel]; }

    std::atomic<void (*)(int16_t *, uint32_t)> g_extraMixer{nullptr}; // [sa] ps2AudioSetExtraMixer
    std::atomic<void (*)(const int16_t *, uint32_t)> g_tap{nullptr};   // [sa] ps2AudioSetTap

    void mixOutput(int16_t *out, uint32_t frames)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        {
            const auto now = ps2x::hostNow();
            if (g_lastCb.time_since_epoch().count() != 0)
                g_cbMaxGapMs = std::max(g_cbMaxGapMs, std::chrono::duration<double, std::milli>(now - g_lastCb).count());
            g_lastCb = now;
        }
        if (!g_primed && g_queued >= g_target)
            g_primed = true;
        g_target = std::max(kMinTargetFrames, g_target - frames / 1000.0);
        // steer the rate toward the target fill, smoothed so the pitch never jumps
        // [gta-recomp] a large excess (more than 150 ms over the target) may be played off up to 2% faster instead of being
        // dropped in a burst later; a small drift stays within +-0.5%
        const double excess = static_cast<double>(g_queued) - g_target;
        const double maxOffset = (!g_legacy && excess > kRate * 0.15) ? 0.02 : kMaxRateOffset;
        const double wanted = 1.0 + std::clamp(excess / (kRate * 4.0), -kMaxRateOffset, maxOffset);
        g_rate += (wanted - g_rate) * 0.1;
        g_queuedMs.store(g_queued * 1000.0f / kRate, std::memory_order_relaxed);
        g_minRate = std::min(g_minRate, g_rate);
        g_maxRate = std::max(g_maxRate, g_rate);
        for (unsigned int i = 0; i < frames; ++i)
        {
            if (!g_primed || g_queued < 2u)
            {
                if (g_primed)
                {
                    g_primed = false;
                    ++g_underruns;
                    g_underrunsTotal.fetch_add(1, std::memory_order_relaxed);
                    g_target = std::min(kMaxTargetFrames, g_target + kRate * 0.03);
                }
                // hold the last sample and fade it out instead of clicking to zero
                for (int c = 0; c < 2; ++c)
                {
                    g_last[c] = static_cast<int16_t>(g_last[c] * 31 / 32);
                    out[i * 2u + c] = g_last[c];
                }
                ++g_underrunFrames;
                continue;
            }
            for (int c = 0; c < 2; ++c)
            {
                const double a = at(g_read, c), b = at(g_read + 1u, c);
                g_last[c] = static_cast<int16_t>(a + (b - a) * g_frac);
                out[i * 2u + c] = g_last[c];
            }
            g_frac += g_rate;
            while (g_frac >= 1.0 && g_queued >= 2u)
            {
                g_frac -= 1.0;
                g_read = (g_read + 1u) % kCapacityFrames;
                --g_queued;
            }
            ++g_playedFrames;
        }
        // [gta-recomp] movie sound on top
        const int movieGain = g_movieGain.load(std::memory_order_relaxed);
        uint32_t mixed = 0;
        for (; mixed < frames && g_movieQueued; ++mixed)
        {
            for (int c = 0; c < 2; ++c)
            {
                const int v = out[mixed * 2u + c] +
                              static_cast<int>((static_cast<int64_t>(g_movieRing[g_movieRead * 2u + c]) * movieGain) >> 16);
                out[mixed * 2u + c] = static_cast<int16_t>(std::clamp(v, -32768, 32767));
            }
            g_movieRead = (g_movieRead + 1u) % kCapacityFrames;
            --g_movieQueued;
        }
        g_moviePlayed.fetch_add(mixed, std::memory_order_relaxed);
        // [sa] host sound sources of the game layer (CLEO audio streams), 48 kHz stereo, added on top before the volume
        if (auto *extra = g_extraMixer.load(std::memory_order_acquire); extra && !g_ps2GameHeld.load(std::memory_order_relaxed))
            extra(out, frames);

        // [gta-recomp] the player's volume and output mode, last (the state above runs on unchanged when muted)
        const int gain = g_muted.load(std::memory_order_relaxed) ? 0 : g_masterGain.load(std::memory_order_relaxed);
        const int mode = g_outputMode.load(std::memory_order_relaxed);
        // [gta-recomp] PS2X_AUDIO_WIDTH=<w> (default 1 = as mixed): scales the side signal (L - R) / 2, so 1.5 - 2 opens up
        // near-mono material (the SPU2 mix keeps every pan; SA's music is close to mono) and 0 is mono
        static const float width = [] { const char *v = std::getenv("PS2X_AUDIO_WIDTH"); return v ? std::clamp(static_cast<float>(std::atof(v)), 0.0f, 3.0f) : 1.0f; }();
        if (gain == 65536 && mode == 0 && width == 1.0f)
            return;
        for (uint32_t i = 0; i < frames; ++i)
        {
            int l = out[i * 2u], r = out[i * 2u + 1u];
            if (width != 1.0f)
            {
                const float m = (l + r) * 0.5f, d = (l - r) * 0.5f * width;
                l = static_cast<int>(std::clamp(m + d, -32768.0f, 32767.0f));
                r = static_cast<int>(std::clamp(m - d, -32768.0f, 32767.0f));
            }
            if (mode == 1)
                l = r = (l + r) / 2;
            else if (mode == 2)
                std::swap(l, r);
            out[i * 2u] = static_cast<int16_t>((static_cast<int64_t>(l) * gain) >> 16);
            out[i * 2u + 1u] = static_cast<int16_t>((static_cast<int64_t>(r) * gain) >> 16);
        }
    }

    void reportStats()
    {
        static const bool stats = std::getenv("PS2X_AUDIO_STATS") != nullptr;
        static auto last = ps2x::hostNow();
        if (!stats)
            return;
        const auto now = ps2x::hostNow();
        if (now - last < std::chrono::seconds(5))
            return;
        const double secs = std::chrono::duration<double>(now - last).count();
        last = now;
        std::fprintf(stderr, "[audio] produced %.0f%% of real time; played %llu, underruns %llu (%llu frames), dropped %llu; queued %.0f / target %.0f ms, rate %.4f (%.4f..%.4f); max gap between pushes %.0f ms, between callbacks %.0f ms\n",
                     g_pushedFrames * 100.0 / (secs * kRate), static_cast<unsigned long long>(g_playedFrames),
                     static_cast<unsigned long long>(g_underruns), static_cast<unsigned long long>(g_underrunFrames),
                     static_cast<unsigned long long>(g_droppedFrames), g_queued * 1000.0 / kRate, g_target * 1000.0 / kRate, g_rate, g_minRate, g_maxRate,
                     g_pushMaxGapMs, g_cbMaxGapMs);
        g_pushMaxGapMs = g_cbMaxGapMs = 0.0;
        g_minRate = 2.0;
        g_maxRate = 0.0;
        g_playedFrames = g_underruns = g_underrunFrames = g_droppedFrames = g_pushedFrames = 0;
    }
}

namespace
{
    // the output block as the device gets it, then (outside the ring's lock) the recording's tap
    void callback(int16_t *out, uint32_t frames)
    {
        mixOutput(out, frames);
        if (auto *tap = g_tap.load(std::memory_order_acquire)) // [sa]
            tap(out, frames);
    }
}

void ps2AudioSetTap(void (*tap)(const int16_t *stereo, uint32_t frames)) { g_tap.store(tap, std::memory_order_release); } // [sa]

void ps2AudioSetVolume(float master, float movies)
{
    auto gain = [](float v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 65536.0f + 0.5f); };
    g_masterGain.store(gain(master), std::memory_order_relaxed);
    g_movieGain.store(gain(movies), std::memory_order_relaxed);
}

void ps2AudioSetOutputMode(int mode) { g_outputMode.store(std::clamp(mode, 0, 2), std::memory_order_relaxed); }

void ps2AudioSetExtraMixer(void (*mix)(int16_t *stereo, uint32_t frames)) { g_extraMixer.store(mix, std::memory_order_release); } // [sa]

// [sa] `audio dump FILE` / `audio dump stop` (src/game/sa_sfxmod.cpp): the SPU2's output (what PS2X_AUDIO_DUMP writes) for a
// stretch of a running game. Returns the frames written by the dump that just ended.
bool ps2AudioDumpStart(const char *path)
{
    std::lock_guard<std::mutex> dl(g_dumpMutex);
    if (g_dump)
    {
        writeWavHeader(g_dump, g_dumpFrames);
        std::fclose(g_dump);
        g_dump = nullptr;
    }
    g_dumpFrames = 0;
    if (!path || !path[0] || !(g_dump = std::fopen(path, "wb")))
        return false;
    writeWavHeader(g_dump, 0);
    return true;
}
uint32_t ps2AudioDumpStop()
{
    std::lock_guard<std::mutex> dl(g_dumpMutex);
    const uint32_t n = g_dumpFrames;
    if (g_dump)
    {
        writeWavHeader(g_dump, g_dumpFrames);
        std::fclose(g_dump);
        g_dump = nullptr;
    }
    g_dumpFrames = 1; // the environment's dump does not restart after a stop
    return n;
}

void ps2AudioSetMuted(bool muted) { g_muted.store(muted, std::memory_order_relaxed); }
bool ps2AudioMuted() { return g_muted.load(std::memory_order_relaxed); } // [gta-recomp]

void ps2AudioInit()
{
    const char *setting = std::getenv("PS2X_AUDIO");
    const char *sim = std::getenv("PS2X_AUDIO_SIM");
    // [gta-recomp] hidden runs (PS2X_HIDDEN=1) default to the virtual device (silent, no host device opened);
    // PS2X_AUDIO_REAL=1 is the escape hatch. An explicit PS2X_AUDIO_SIM still wins.
    const char *real = std::getenv("PS2X_AUDIO_REAL");
    const bool realWanted = real && real[0] == '1';
    const bool simWanted = sim ? sim[0] == '1' : (ps2control::hiddenMode() && !realWanted);
    if (simWanted && !g_started)
    {
        std::fprintf(stderr, "[audio] virtual output device (no host device opened)\n");
        g_started = true;
        g_simStop = false;
        if (const char *out = std::getenv("PS2X_AUDIO_OUT_DUMP"); out && (g_outDump = std::fopen(out, "wb")) != nullptr)
            writeWavHeader(g_outDump, 0);
        g_simThread = std::thread([] {
            constexpr uint32_t kFrames = 1024;
            std::vector<int16_t> buf(kFrames * 2u);
            auto next = ps2x::hostNow();
            while (!g_simStop.load())
            {
                next += std::chrono::microseconds(1000000ll * kFrames / kRate);
                std::this_thread::sleep_until(next);
                callback(buf.data(), kFrames);
                if (g_outDump)
                {
                    std::fwrite(buf.data(), 4, kFrames, g_outDump);
                    g_outDumpFrames += kFrames;
                    if ((g_outDumpFrames / kFrames) % 94u == 0u) // ~2 s: the header stays valid (the game exits abruptly)
                    {
                        writeWavHeader(g_outDump, g_outDumpFrames);
                        std::fflush(g_outDump);
                    }
                }
            }
        });
        return;
    }
    const bool muted = setting ? setting[0] == '0' : (ps2control::hiddenMode() && !realWanted); // hidden test runs are silent by default
    if (g_started || muted || !platform::audioAvailable())
        return;
    std::fprintf(stderr, "[audio] opening host device\n");
    g_started = platform::audioOpen(kRate, 1024, &callback);
}

double ps2AudioProducedAheadMs()
{
    const uint64_t pushed = g_producedTotal.load(std::memory_order_acquire); // [sa] with it g_firstPush: the IOP thread asks
    if (!pushed)
        return 0.0;
    const double wallMs = std::chrono::duration<double, std::milli>(ps2x::hostNow() - g_firstPush).count();
    return pushed * 1000.0 / kRate - wallMs - g_letGoMs.load(std::memory_order_relaxed);
}

bool ps2AudioAheadOver(double extraMs, double maxMs)
{
    constexpr double kJumpMs = 1000.0;
    static const bool letGo = [] { const char *v = std::getenv("PS2X_IOP_LET_GO"); return !(v && v[0] == '0'); }();
    const double ahead = ps2AudioProducedAheadMs();
    if (letGo && ahead > kJumpMs)
    {
        g_letGoMs.store(g_letGoMs.load(std::memory_order_relaxed) + ahead, std::memory_order_relaxed);
        static uint32_t s_count = 0;
        if (++s_count <= 20u)
            std::fprintf(stderr, "[audio] the IOP's clock is %.0f ms ahead of the wall clock: let go (%u)\n", ahead, s_count);
        return false;
    }
    return ahead + extraMs > maxMs;
}

void ps2AudioPush(const int16_t *stereo, uint32_t frames)
{
    if (!g_producedTotal.load(std::memory_order_relaxed))
        g_firstPush = ps2x::hostNow();
    g_producedTotal.fetch_add(frames, std::memory_order_release);
    static const char *dumpPath = std::getenv("PS2X_AUDIO_DUMP");
    {
        std::lock_guard<std::mutex> dl(g_dumpMutex); // [sa] was unguarded: a control command starts / stops the dump too
        if (dumpPath && !g_dump && g_dumpFrames == 0 && (g_dump = std::fopen(dumpPath, "wb")) != nullptr)
            writeWavHeader(g_dump, 0);
        if (g_dump)
        {
            std::fwrite(stereo, 4, frames, g_dump);
            g_dumpFrames += frames;
            if ((g_dumpFrames % (kRate * 2u)) < frames) // keep the header valid every ~2 s
                writeWavHeader(g_dump, g_dumpFrames);
            std::fflush(g_dump);
        }
    }
    if (!g_started)
        return;
    std::lock_guard<std::mutex> lock(g_mutex);
    {
        const auto now = ps2x::hostNow();
        if (g_lastPush.time_since_epoch().count() != 0)
            g_pushMaxGapMs = std::max(g_pushMaxGapMs, std::chrono::duration<double, std::milli>(now - g_lastPush).count());
        g_lastPush = now;
    }
    g_pushedFrames += frames;
    for (uint32_t i = 0; i < frames; ++i)
    {
        g_ring[g_write * 2u] = stereo[i * 2u];
        g_ring[g_write * 2u + 1u] = stereo[i * 2u + 1u];
        g_write = (g_write + 1u) % kCapacityFrames;
        if (g_queued < kCapacityFrames)
            ++g_queued;
        else
            g_read = (g_read + 1u) % kCapacityFrames;
    }
    while (g_queued > kMaxQueuedFrames)
    {
        g_read = (g_read + 1u) % kCapacityFrames;
        --g_queued;
        ++g_droppedFrames;
    }
    reportStats();
}

void ps2AudioShutdown()
{
    if (!g_started)
        return;
    if (g_simThread.joinable())
    {
        g_simStop = true;
        g_simThread.join();
        if (g_outDump)
        {
            writeWavHeader(g_outDump, g_outDumpFrames);
            std::fclose(g_outDump);
            g_outDump = nullptr;
        }
    }
    else
        platform::audioClose();
    g_started = false;
}

float ps2AudioQueuedMs() { return g_queuedMs.load(std::memory_order_relaxed); }
uint64_t ps2AudioUnderrunCount() { return g_underrunsTotal.load(std::memory_order_relaxed); }

bool ps2AudioMovieActive() { return g_started; }

uint32_t ps2AudioMoviePush(const int16_t *stereo, uint32_t frames)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    uint32_t taken = 0;
    for (; taken < frames && g_movieQueued < kCapacityFrames; ++taken)
    {
        g_movieRing[g_movieWrite * 2u] = stereo[taken * 2u];
        g_movieRing[g_movieWrite * 2u + 1u] = stereo[taken * 2u + 1u];
        g_movieWrite = (g_movieWrite + 1u) % kCapacityFrames;
        ++g_movieQueued;
    }
    return taken;
}

uint64_t ps2AudioMoviePlayed() { return g_moviePlayed.load(std::memory_order_relaxed); }

uint32_t ps2AudioMovieQueued()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return static_cast<uint32_t>(g_movieQueued);
}

void ps2AudioMovieReset()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_movieRead = g_movieWrite = g_movieQueued = 0;
    g_moviePlayed.store(0, std::memory_order_relaxed);
}
