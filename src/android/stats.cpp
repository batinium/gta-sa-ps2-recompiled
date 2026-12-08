// [android] See stats.h. The host frames are counted on the main thread and published every half second as atomics; the
// GPU's frame times are summed by the render thread and taken at each publish; the Java view reads the last published
// numbers (nativeFrameStats). Nothing here allocates or locks.
#include "android/stats.h"
#include "util/clock.h" // sa_clock: the one steady clock
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "android/power.h"

#include <jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace sa_android
{
    namespace
    {
        using Clock = std::chrono::steady_clock;

        using sa_clock::nowNs; // util/clock.h

        // main thread only (noteHostFrame)
        int64_t g_windowStart = 0, g_lastFrame = 0, g_maxGap = 0;
        uint32_t g_frames = 0;
        uint64_t g_gameAtStart = 0;

        // the game's counter, as last noted (any thread)
        std::atomic<uint64_t> g_gameFrames{0};
        std::atomic<bool> g_gameSeen{false};

        // the GPU's frame times since the last publish: microseconds summed, frames
        std::atomic<bool> g_overlayOn{false}, g_gpuWanted{false};
        std::atomic<uint64_t> g_gpuUs{0};
        std::atomic<uint32_t> g_gpuN{0};

        // published (the view reads these): fps x 100, ms x 1000, -1 for none
        std::atomic<int32_t> g_pubFps{0}, g_pubGameFps{-1}, g_pubFrameUs{0}, g_pubMaxUs{0}, g_pubGpuUs{-1};
        std::atomic<int64_t> g_pubAt{0};
        int64_t g_logAt = 0;

        // the log's numbers (every 30 s, next to power.cpp's "[power] last 30 s" line): each presented frame's gap in
        // microseconds (a fixed array: nothing allocates), and the GPU's frame times (render thread)
        constexpr size_t kLogGaps = 16384; // 30 s at 540 fps; later frames of a window are counted but not kept
        uint32_t g_logGap[kLogGaps];
        size_t g_logKept = 0;
        uint32_t g_logFrames = 0, g_logStalls = 0;
        int64_t g_logStart = 0;
        std::atomic<uint64_t> g_logGpuUs{0}, g_logGpuMaxUs{0};
        std::atomic<uint32_t> g_logGpuN{0};

        // SA_FPS_LOG=0: no fps line and no GPU timestamps for it (the overlay's own request is not affected)
        bool fpsLogOn()
        {
            static const bool on = sa_env::defaultOn("SA_FPS_LOG");
            return on;
        }

        void logFrameGap(int64_t t, int64_t gap, bool fresh)
        {
            if (!fpsLogOn())
                return;
            if (!g_logStart)
                g_logStart = t;
            if (fresh)
            {
                ++g_logFrames;
                if (g_logKept < kLogGaps)
                    g_logGap[g_logKept++] = static_cast<uint32_t>(std::min<int64_t>(gap / 1000, 0xffffffffll));
            }
            else if (gap > 0)
                ++g_logStalls;
            if (t - g_logStart < 30000000000ll)
                return;
            const double s = (t - g_logStart) / 1e9;
            if (g_logKept)
            {
                double sum = 0.0;
                // [sa] how the slow frames are spread: one long hitch or many a refresh late (12.5 ms: 1.5 refreshes at 120 Hz)
                uint32_t over12 = 0, over20 = 0, over33 = 0;
                for (size_t i = 0; i < g_logKept; ++i)
                {
                    sum += g_logGap[i];
                    over12 += g_logGap[i] > 12500u ? 1u : 0u;
                    over20 += g_logGap[i] > 20000u ? 1u : 0u;
                    over33 += g_logGap[i] > 33300u ? 1u : 0u;
                }
                // 1% low: the average of the slowest 1% of the frames, as an fps
                const size_t worst = std::max<size_t>(1, g_logKept / 100);
                std::nth_element(g_logGap, g_logGap + (g_logKept - worst), g_logGap + g_logKept);
                double worstSum = 0.0;
                uint32_t worstMax = 0;
                for (size_t i = g_logKept - worst; i < g_logKept; ++i)
                {
                    worstSum += g_logGap[i];
                    worstMax = std::max(worstMax, g_logGap[i]);
                }
                const uint32_t gn = g_logGpuN.exchange(0, std::memory_order_relaxed);
                const uint64_t gus = g_logGpuUs.exchange(0, std::memory_order_relaxed);
                const uint64_t gmax = g_logGpuMaxUs.exchange(0, std::memory_order_relaxed);
                char gpu[64] = "GPU n/a";
                if (gn)
                    std::snprintf(gpu, sizeof(gpu), "GPU %.1f ms (max %.1f)", gus / 1000.0 / gn, gmax / 1000.0);
                std::fprintf(stderr, "[fps] last 30 s: %.1f fps, frame %.1f ms avg, 1%% low %.1f fps (%.1f ms, worst %.1f), %u frames, %u stalls, %s; "
                             "frames over 12.5 / 20 / 33 ms: %u / %u / %u\n",
                             g_logFrames / s, sum / 1000.0 / g_logKept, 1e6 / (worstSum / worst), worstSum / 1000.0 / worst, worstMax / 1000.0,
                             g_logFrames, g_logStalls, gpu, over12, over20, over33);
            }
            g_logStart = t;
            g_logKept = 0;
            g_logFrames = g_logStalls = 0;
        }

        // [diag] for the heartbeat / watchdog (diagnostics.cpp): all host frames since the start, the longest gap since taken
        std::atomic<uint64_t> g_totalFrames{0};
        std::atomic<int64_t> g_hbMaxGap{0};

        constexpr int64_t kWindowNs = 500000000;   // a publish every half second
        constexpr int64_t kStaleNs = 1500000000;   // no host frame for this long (a load, the background): nothing to show
    }

    void noteHostFrame()
    {
        const int64_t t = nowNs();
        g_totalFrames.fetch_add(1, std::memory_order_relaxed);
        if (g_lastFrame && t - g_lastFrame > g_hbMaxGap.load(std::memory_order_relaxed)) // this thread is the only writer of the max
            g_hbMaxGap.store(t - g_lastFrame, std::memory_order_relaxed);
        logFrameGap(t, g_lastFrame ? t - g_lastFrame : 0, g_lastFrame && t - g_lastFrame < kStaleNs);
        if (g_lastFrame && t - g_lastFrame < kStaleNs)
        {
            g_maxGap = std::max(g_maxGap, t - g_lastFrame);
            ++g_frames;
        }
        else // the first frame, or the first after a long gap: a new window
        {
            g_windowStart = t;
            g_frames = 0;
            g_maxGap = 0;
            g_gameAtStart = g_gameFrames.load(std::memory_order_relaxed);
        }
        g_lastFrame = t;
        const int64_t span = t - g_windowStart;
        if (span < kWindowNs)
            return;
        const double s = span / 1e9;
        g_pubFps.store(static_cast<int32_t>(g_frames / s * 100.0 + 0.5), std::memory_order_relaxed);
        g_pubFrameUs.store(g_frames ? static_cast<int32_t>(span / 1000 / g_frames) : 0, std::memory_order_relaxed);
        g_pubMaxUs.store(static_cast<int32_t>(g_maxGap / 1000), std::memory_order_relaxed);
        const uint64_t game = g_gameFrames.load(std::memory_order_relaxed);
        g_pubGameFps.store(g_gameSeen.load(std::memory_order_relaxed) ? static_cast<int32_t>((game - g_gameAtStart) / s * 100.0 + 0.5) : -1,
                           std::memory_order_relaxed);
        const uint32_t n = g_gpuN.exchange(0, std::memory_order_relaxed);
        const uint64_t us = g_gpuUs.exchange(0, std::memory_order_relaxed);
        g_pubGpuUs.store(n && g_gpuWanted.load(std::memory_order_relaxed) ? static_cast<int32_t>(us / n) : -1, std::memory_order_relaxed);
        g_pubAt.store(t, std::memory_order_relaxed);
        // the log gets the same numbers now and then while the overlay is on (a slow stretch in a log, matched later)
        if (g_overlayOn.load(std::memory_order_relaxed) && t - g_logAt >= 15 * 1000000000ll)
        {
            g_logAt = t;
            std::fprintf(stderr, "[stats] %.1f fps presented, game %.1f, frame %.1f ms (max %.1f), GPU %.1f ms\n", g_frames / s,
                         g_gameSeen.load(std::memory_order_relaxed) ? (game - g_gameAtStart) / s : -1.0, g_frames ? span / 1e6 / g_frames : 0.0,
                         g_maxGap / 1e6, n ? us / 1000.0 / n : -1.0);
        }
        g_windowStart = t;
        g_frames = 0;
        g_maxGap = 0;
        g_gameAtStart = game;
    }

    void noteGameFrames(uint64_t total)
    {
        g_gameFrames.store(total, std::memory_order_relaxed);
        g_gameSeen.store(true, std::memory_order_relaxed);
    }

    void noteGpuFrameMs(double ms)
    {
        if (!(ms >= 0.0 && ms < 1000.0))
            return;
        const uint64_t us = static_cast<uint64_t>(ms * 1000.0);
        g_gpuUs.fetch_add(us, std::memory_order_relaxed);
        g_gpuN.fetch_add(1, std::memory_order_relaxed);
        g_logGpuUs.fetch_add(us, std::memory_order_relaxed);
        g_logGpuN.fetch_add(1, std::memory_order_relaxed);
        if (us > g_logGpuMaxUs.load(std::memory_order_relaxed)) // the render thread is the only writer of the max
            g_logGpuMaxUs.store(us, std::memory_order_relaxed);
    }

    uint64_t hostFrameTotal() { return g_totalFrames.load(std::memory_order_relaxed); }

    int64_t takeMaxFrameGapNs() { return g_hbMaxGap.exchange(0, std::memory_order_relaxed); }

    // the overlay shows it, or the 30 s log line does (two timestamps a frame; SA_FPS_LOG=0 turns the log's off)
    bool gpuTimingWanted() { return g_gpuWanted.load(std::memory_order_relaxed) || fpsLogOn(); }
}

using namespace sa_android;

extern "C"
{
    // out: presented fps, the game's fps (-1: no game), frame time ms (average), the longest frame ms, GPU ms a frame (-1:
    // none), cooling (1: the frame rate held at 30 while the phone is hot, game/sa_cooling.cpp); false when nothing was
    // published lately (nothing presented: a load, the background)
    JNIEXPORT jboolean JNICALL Java_io_github_batinium_sarecomp_StatsOverlay_nativeFrameStats(JNIEnv *env, jclass, jfloatArray out)
    {
        const int64_t at = g_pubAt.load(std::memory_order_relaxed);
        const bool fresh = at && nowNs() - at < kStaleNs + kWindowNs;
        const int32_t game = g_pubGameFps.load(std::memory_order_relaxed), gpu = g_pubGpuUs.load(std::memory_order_relaxed);
        const jfloat v[6] = {
            g_pubFps.load(std::memory_order_relaxed) / 100.0f,
            game < 0 ? -1.0f : game / 100.0f,
            g_pubFrameUs.load(std::memory_order_relaxed) / 1000.0f,
            g_pubMaxUs.load(std::memory_order_relaxed) / 1000.0f,
            gpu < 0 ? -1.0f : gpu / 1000.0f,
            cooling() ? 1.0f : 0.0f,
        };
        if (out)
            env->SetFloatArrayRegion(out, 0, std::min<jsize>(6, env->GetArrayLength(out)), v);
        return fresh ? JNI_TRUE : JNI_FALSE;
    }

    // the overlay is on (the log gets its numbers every 15 s) / shows the GPU's time (the RHI writes a timestamp at each
    // frame's start and reads them back)
    JNIEXPORT void JNICALL Java_io_github_batinium_sarecomp_StatsOverlay_nativeSetWanted(JNIEnv *, jclass, jboolean overlay, jboolean gpu)
    {
        g_overlayOn.store(overlay != JNI_FALSE, std::memory_order_relaxed);
        if (g_gpuWanted.exchange(gpu != JNI_FALSE, std::memory_order_relaxed) != (gpu != JNI_FALSE))
            std::fprintf(stderr, "[stats] GPU frame timing %s\n", gpu ? "on" : "off");
    }
}
