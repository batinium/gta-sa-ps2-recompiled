// [sa] Load times: loading screens, the idle thread, the EE clock while loading (SLUS_209.46 v1.03).
//
// Boot to the intro cutscene took ~105-115 s (LTO, hidden run); three causes, all timing, none disc I/O (CDSTREAM's
// reads through the emulated IOP cost ~25 ms per 14 MB, no busy polls):
//
// 1. The loading screen is a clock, not a progress bar (read from the EE code):
//    - 0x592430 LoadingScreenStart(bootScreen) creates a render thread (entry 0x593260, one priority below the caller)
//      and a VBlank handler that wakes it; the thread draws one frame per loop (0x592DE0 update, 0x5927A0 / 0x592940
//      draw, RwCameraShowRaster) while the main thread loads.
//    - 0x592DE0: the bar = 100 * (now - first bar) / (36 - (first bar - start)) seconds, a slide every 6 s, a 0.6-2 s
//      fade; the screen ends (gp+0x19EC) only once the bar is at 100 %.
//    - 0x5925D0 LoadingScreenFinish(immediate), called by the main thread when its load is done: sets gp+0x19E8, stores
//      `immediate` in gp+0x19B8 and waits on a semaphore for the render thread. immediate = 0: the thread draws on until
//      the clock bar is full and faded; immediate != 0: it leaves at its next loop (a path the game itself uses).
//    The boot screen therefore lasts ~36 s of emulated time however fast the load is.
//    SA_LOADSCREEN / setting game.fast_loading: 1 (default) the screen ends when the main thread is done (Finish gets
//    immediate = 1); 0 the PS2's timed screen.
// 2. The idle thread (0x245EA0 creates it: entry 0x245E80, priority 127, `nop; b 0x245E80`) spins whenever every other
//    thread waits. Each spin is a dispatch costing ~100-200 ns of host time (clock read, locks) but charged 8-32 EE
//    cycles, so emulated time - VBlanks, timers, the IOP - ran at ~1/3 of real time whenever the game waited: the 36 s
//    clock bar took ~95 s, the legal / black start ~7 s. SA_IDLE (EeScheduler::idleStep): 1 (default) the EE clock
//    follows real time while idle and the host thread sleeps until the next deadline / event; 0 the old spin;
//    2 (experimental) each idle step runs the EE clock to the next deadline (loads as fast as 1, but walking in
//    Ganton dropped to ~18 fps: the IOP took 3-10 ms a frame instead of ~1).
// 3. While loading the EE clock ran AHEAD of real time: guest work is charged its estimated PS2 cycles, the host runs
//    it faster, and the scheduler then holds the EE at every VBlank until its real-time moment - 75 % of the 6.9 s
//    load was that wait (`sample`). During a loading screen guest work is charged 1/2^n of its cycles
//    (SA_LOAD_CHARGE_SHIFT, default 3; -1 = unchanged), restored when the screen ends: the load takes ~0.9 s (n = 3),
//    ~0.5 s (n = 4). Larger n starves time-based spins in the load (n = 8 never reached its first read).
// 4. The boot waits DelayThread(2 s) after starting mc.nm's card check (see delayThread below): SA_BOOT_DELAY_MS.
//
// SA_LOAD_LOG=1: a time line on stderr ("[load] +12.345 s ..."): loading screen start / main done / screen gone, CDSTREAM
// reads (count, MB, host time inside the read / poll / sync calls) per loading screen and every 5 s. Control command
// `loadtime [fast 0|1 | idle 1|2]`.
#include "game/sa_loading.h"
#include "game/sa_addr.h" // its guest addresses
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "core/guest/game_function.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ee_fast_clock.h"
#include "runtime/ee_scheduler.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace gtasa::loading
{
    namespace
    {
        using ::gtasa::addr::kGp;
        // kFnLoadingScreenStart (bootScreen), kFnLoadingScreenFinish (immediate), kFnStreamPoll / kFnStreamSync, the idle
        // thread and the boot delay: src/game/sa_addr.h
        using namespace ::gtasa::addr::byfile::loading;
        constexpr uint32_t kActive = kGp + 0x19ACu;   // byte: a loading screen is up
        constexpr uint32_t kPercent = kGp + 0x19DCu;  // float: the clock bar
        // CDSTREAM.IRX's EE client (SIF RPC 0x65686577; bound by 0x2FFFB0): fn 1 read(channel, dest, lsn, size),
        // fn 2 poll(channel), fn 3 sync(channel)
        using ::gtasa::addr::worldrender::drawdist::kFnStreamRead;

        using Clock = std::chrono::steady_clock;
        const Clock::time_point g_t0 = Clock::now(); // static init: process start (close enough: before main)
        std::atomic<int> g_mode{1};                  // 1 fast, 0 authentic
        bool g_log = false;

        struct Stats
        {
            std::atomic<uint64_t> reads{0}, sectors{0}, polls{0}, busyPolls{0}, syncs{0};
            std::atomic<uint64_t> readNs{0}, pollNs{0}, syncNs{0};
        };
        Stats g_stats, g_screenStats;
        std::atomic<uint64_t> g_screenStartNs{0};
        std::atomic<int> g_screens{0};
        std::atomic<int> g_loadShift{3}; // SA_LOAD_CHARGE_SHIFT: guest work charged 1/2^n of its cycles during a load (-1: as outside)
        int g_savedShift = -1;           // EE thread
        uint64_t g_lastReportNs = 0;

        uint64_t nowNs() { return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - g_t0).count()); }
        double secs(uint64_t ns) { return static_cast<double>(ns) / 1e9; }

        void resetStats(Stats &s)
        {
            for (std::atomic<uint64_t> *p : {&s.reads, &s.sectors, &s.polls, &s.busyPolls, &s.syncs, &s.readNs, &s.pollNs, &s.syncNs})
                p->store(0);
        }

        std::string statsText(const Stats &s)
        {
            char b[256];
            std::snprintf(b, sizeof(b), "%llu reads %.1f MB (read %.0f ms), %llu polls %llu busy (%.0f ms), %llu syncs (%.0f ms)",
                          (unsigned long long)s.reads.load(), s.sectors.load() * 2048.0 / 1048576.0, s.readNs.load() / 1e6,
                          (unsigned long long)s.polls.load(), (unsigned long long)s.busyPolls.load(), s.pollNs.load() / 1e6,
                          (unsigned long long)s.syncs.load(), s.syncNs.load() / 1e6);
            return b;
        }

        void add(std::atomic<uint64_t> Stats::*field, uint64_t v)
        {
            (g_stats.*field).fetch_add(v, std::memory_order_relaxed);
            (g_screenStats.*field).fetch_add(v, std::memory_order_relaxed);
        }

        void maybeReport()
        {
            if (!g_log)
                return;
            const uint64_t t = nowNs();
            if (t - g_lastReportNs < 5'000'000'000ull)
                return;
            g_lastReportNs = t;
            std::fprintf(stderr, "[load] +%.3f s stream (5 s): %s\n", secs(t), statsText(g_stats).c_str());
            resetStats(g_stats);
        }

        uint8_t rd8(uint8_t *rdram, uint32_t a) { return rdram[a & 0x1FFFFFFFu]; }
        float rdf(uint8_t *rdram, uint32_t a)
        {
            float f;
            std::memcpy(&f, rdram + (a & 0x1FFFFFFFu), 4);
            return f;
        }

        PS2_GUEST_CC void start(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t boot = GPR_U32(ctx, 4);
            const bool wasActive = rd8(rdram, kActive) != 0;
            if (g_log && !wasActive)
            {
                g_screenStartNs.store(nowNs());
                resetStats(g_screenStats);
                std::fprintf(stderr, "[load] +%.3f s loading screen %d start (boot %u)\n", secs(nowNs()), g_screens.load() + 1, boot);
            }
            if (!wasActive)
                g_screens.fetch_add(1);
            // the load runs on the EE as fast as the host allows: its guest work is charged a fraction of the estimated
            // cycles, so the EE clock no longer runs ahead of real time and holds the loading thread at every VBlank
            const int shift = g_loadShift.load(std::memory_order_relaxed);
            if (!wasActive && shift >= 0 && g_mode.load(std::memory_order_relaxed) == 1)
            {
                EeScheduler &scheduler = runtime->eeScheduler();
                g_savedShift = static_cast<int>(scheduler.fastClock().chargeShift);
                scheduler.setGuestChargeShift(static_cast<uint32_t>(shift));
            }
            ps2GameFunction<kFnLoadingScreenStart>(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void finish(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const bool active = rd8(rdram, kActive) != 0;
            const uint32_t asked = GPR_U32(ctx, 4);
            const bool fast = g_mode.load(std::memory_order_relaxed) == 1;
            const uint64_t t = nowNs();
            if (g_log && active)
                std::fprintf(stderr, "[load] +%.3f s loading screen %d: main thread done after %.3f s (bar %.0f %%, immediate %u%s)\n",
                             secs(t), g_screens.load(), secs(t - g_screenStartNs.load()), rdf(rdram, kPercent), asked,
                             fast ? " -> 1 (fast)" : "");
            if (fast && active)
                SET_GPR_U32(ctx, 4, 1u);
            ps2GameFunction<kFnLoadingScreenFinish>(rdram, ctx, runtime);
            if (g_savedShift >= 0)
            {
                runtime->eeScheduler().setGuestChargeShift(static_cast<uint32_t>(g_savedShift));
                g_savedShift = -1;
            }
            if (g_log && active)
            {
                const uint64_t e = nowNs();
                std::fprintf(stderr, "[load] +%.3f s loading screen %d gone: %.3f s on screen, %.3f s waiting for it; %s\n", secs(e),
                             g_screens.load(), secs(e - g_screenStartNs.load()), secs(e - t), statsText(g_screenStats).c_str());
            }
        }

        PS2_GUEST_CC void streamRead(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const int32_t size = static_cast<int32_t>(GPR_U32(ctx, 7));
            const uint64_t t = nowNs();
            ps2GameFunction<kFnStreamRead>(rdram, ctx, runtime);
            add(&Stats::readNs, nowNs() - t);
            add(&Stats::reads, 1);
            add(&Stats::sectors, size < 0 ? (static_cast<uint64_t>(-size) + 2047u) / 2048u : static_cast<uint64_t>(size));
            maybeReport();
        }

        // [sa] The game says "Error reading the disc" and reads the same place until it works: which files these are, for the reports.
        PS2_GUEST_CC void retryLoad(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            using namespace ::gtasa::addr::byfile::rwcheck;
            const uint32_t channel = GPR_U32(ctx, 4);
            static std::atomic<uint32_t> times{0};
            if (ctx->pc == kFnRetryLoadFile && channel < 2u && times.fetch_add(1) < 8u)
            {
                auto word = [&](uint32_t off) {
                    uint32_t v = 0;
                    std::memcpy(&v, rdram + ((kStreamChannels + channel * kStreamChannelStride + off) & 0x1FFFFFFFu), 4);
                    return v;
                };
                std::string ids;
                for (uint32_t i = 0; i < 16u; ++i)
                    if (const int32_t id = static_cast<int32_t>(word(4u * i)); id >= 0)
                        ids += " " + std::to_string(id);
                std::fprintf(stderr, "[sa-stream] \"Error reading the disc\": channel %u, sector %u, %u sectors, state %u, polls %d, error %u, streaming ids%s\n",
                             channel, word(0x88u), word(0x8Cu), word(kStreamChannelState), static_cast<int32_t>(word(0x84u)), word(0x94u), ids.c_str());
            }
            ps2GameFunction<kFnRetryLoadFile>(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void streamPoll(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint64_t t = nowNs();
            ps2GameFunction<kFnStreamPoll>(rdram, ctx, runtime);
            add(&Stats::pollNs, nowNs() - t);
            add(&Stats::polls, 1);
            if (GPR_U32(ctx, 2) != 0u)
                add(&Stats::busyPolls, 1);
        }

        PS2_GUEST_CC void streamSync(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint64_t t = nowNs();
            ps2GameFunction<kFnStreamSync>(rdram, ctx, runtime);
            add(&Stats::syncNs, nowNs() - t);
            add(&Stats::syncs, 1);
        }
    }

    // [sa] The idle thread (created by 0x245EA0: entry 0x245E80, priority 127, `nop x5; b 0x245E80`): see the top of
    // this file and EeScheduler::idleStep. SA_IDLE=0 the old spin, 1 (default) emulated time follows real time while
    // idle (host sleeps), 2 the EE clock runs ahead to the next deadline while idle (experimental).
    using ::gtasa::addr::byfile::loading::kIdleEntry; // src/game/sa_addr.h
    using ::gtasa::addr::byfile::loading::kIdleBranch;
    std::atomic<int> g_idleMode{1};
    std::atomic<uint64_t> g_idleSteps{0};

    PS2_GUEST_CC void idleLoop(uint8_t *, R5900Context *ctx, PS2Runtime *runtime)
    {
        g_idleSteps.fetch_add(1, std::memory_order_relaxed);
        const int mode = g_idleMode.load(std::memory_order_relaxed);
        if (mode != 0)
            runtime->eeScheduler().idleStep(mode == 1, 1000u);
        ctx->pc = kIdleBranch;
    }

    // [sa] Boot delay: the boot (0x245710) loads mc.nm, calls its card check (0x88DCD0), then DelayThread(2000000)
    // (0x245770 / 0x2457D4) before reading the result (0x88E240): 2 s of a black screen, the EE idle. The card here is
    // the runtime's (answers at once). SA_BOOT_DELAY_MS=<ms> (default 0; -1 = the original 2000).
    using ::gtasa::addr::byfile::loading::kFnDelayThread; // src/game/sa_addr.h
    using ::gtasa::addr::byfile::loading::kBootDelayRa1;
    using ::gtasa::addr::byfile::loading::kBootDelayRa2;
    std::atomic<int> g_bootDelayMs{0};

    PS2_GUEST_CC void delayThread(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t ra = GPR_U32(ctx, 31);
        if ((ra == kBootDelayRa1 || ra == kBootDelayRa2) && GPR_U32(ctx, 4) == 2000000u)
        {
            const int ms = g_bootDelayMs.load(std::memory_order_relaxed);
            if (ms >= 0)
            {
                if (g_log)
                    std::fprintf(stderr, "[load] +%.3f s boot delay 2000 ms -> %d ms (SA_BOOT_DELAY_MS)\n", secs(nowNs()), ms);
                if (ms == 0)
                {
                    SET_GPR_U32(ctx, 2, 0u); // DelayThread's success
                    ctx->pc = ra;
                    return;
                }
                SET_GPR_U32(ctx, 4, static_cast<uint32_t>(ms) * 1000u);
            }
        }
        ps2GameFunction<kFnDelayThread>(rdram, ctx, runtime);
    }

    double secondsSinceStart() { return secs(nowNs()); }

    // [sa] the freeze watchdog (sa_diag.h) waits while a loading screen is up
    namespace
    {
        std::atomic<uint8_t *> g_screenRam{nullptr};
    }
    bool screenUp()
    {
        uint8_t *ram = g_screenRam.load(std::memory_order_relaxed);
        return ram && rd8(ram, kActive) != 0;
    }

    void setFastLoadingScreens(bool on) { g_mode.store(on ? 1 : 0); }
    bool fastLoadingScreens() { return g_mode.load() == 1; }

    void install(PS2Runtime &runtime)
    {
        if (sa_env::off("SA_LOADSCREEN"))
            g_mode.store(0);
        g_log = sa_env::is1("SA_LOAD_LOG");
        if (const auto e = sa_env::optInt("SA_LOAD_CHARGE_SHIFT"))
            g_loadShift.store(*e);
        if (const auto e = sa_env::optInt("SA_IDLE"))
            g_idleMode.store(*e);
        if (const auto e = sa_env::optInt("SA_BOOT_DELAY_MS"))
            g_bootDelayMs.store(*e);
        if (g_bootDelayMs.load() >= 0)
            runtime.replaceFunction(kFnDelayThread, &delayThread);
        if (g_idleMode.load() != 0)
        {
            runtime.replaceFunction(kIdleEntry, &idleLoop);
            runtime.replaceFunction(kIdleBranch, &idleLoop);
        }
        g_screenRam.store(runtime.memory().getRDRAM()); // [sa] screenUp()
        runtime.replaceFunction(kFnLoadingScreenStart, &start);
        runtime.replaceFunction(kFnLoadingScreenFinish, &finish);
        runtime.replaceFunction(kFnRetryLoadFile, &retryLoad);
        if (g_log)
        {
            runtime.replaceFunction(kFnStreamRead, &streamRead);
            runtime.replaceFunction(kFnStreamPoll, &streamPoll);
            runtime.replaceFunction(kFnStreamSync, &streamSync);
        }
        std::fprintf(stderr, "[load] idle thread: %s\n",
                     g_idleMode.load() == 0 ? "spins (SA_IDLE=0)" : g_idleMode.load() == 1 ? "waits in real time (SA_IDLE=1)" : "runs the EE clock to the next deadline (SA_IDLE=2, experimental)");
        std::fprintf(stderr, "[load] loading screens: %s%s\n",
                     g_mode.load() ? "end when loading is done (SA_LOADSCREEN=0: the PS2's timed screen)" : "the PS2's timed screen (SA_LOADSCREEN=0)",
                     g_log ? ", time line on (SA_LOAD_LOG=1)" : "");
        ps2control::addCommand("loadtime", [](const std::string &args, ps2control::Reply reply) {
            if (args == "fast 1" || args == "fast 0")
                g_mode.store(args.back() == '1' ? 1 : 0);
            if (args.rfind("idle ", 0) == 0 && g_idleMode.load() != 0) // live 1 / 2 (0 at start only: the hook stays)
                g_idleMode.store(std::max(1, std::atoi(args.c_str() + 5)));
            char b[224];
            std::snprintf(b, sizeof(b), "ok t=%.3f screens=%d fast=%d idle=%d idle_steps=%llu ", secondsSinceStart(), g_screens.load(),
                          g_mode.load(), g_idleMode.load(), (unsigned long long)g_idleSteps.load());
            reply(b + statsText(g_screenStats));
        });
    }
}
