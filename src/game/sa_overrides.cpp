// [sa] San Andreas (USA, SLUS_209.46 v1.03) bring-up bindings, applied only to that ELF.
#include "core/guest/game_function.h"
#include "util/clock.h" // sa_clock: the one steady clock
#include "game/sa_addr.h" // [sa] game addresses (stage 4: the named constants of this file)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_drawdist.h"
#include "game/sa_guest.h" // [sa] guest RAM load / store (the car door task guard)
#include "game/sa_hle_world.h"
#include "core/guest/heap.h" // the runtime's heap and pools in the kernel area, EndOfHeap
#include "core/guest/hook.h" // [sa] core::hook::replace
#include "game/sa_limits.h"
#include "game/sa_mapsave.h"
#include "game/sa_clothes_colors.h"
#include "game/sa_newids.h"
#include "game/sa_newweapons.h"
#include "game/sa_quicksave.h"
#include "game/sa_overlays.h"
#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "ps2_syscalls.h"
#include "runtime/ee_scheduler.h"
#include "runtime/ps2_audio_out.h"
#include "runtime/ps2_present.h" // [sa] ps2EndMovieFrames (a movie left by force)
#include "runtime/gs/gs_hw.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

namespace
{
    // [sa] the overlay the game has loaded (hotreload puts it back after laying INIT.NM over it for a call)
    std::mutex g_overlayNameMutex;
    std::string g_overlayName;
    void noteActiveOverlay(const char *name)
    {
        std::lock_guard<std::mutex> lock(g_overlayNameMutex);
        g_overlayName = name ? name : "";
        for (char &c : g_overlayName)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
}
namespace
{
    using namespace ::gtasa::addr::worldrender::overrides; // [sa] its game addresses: src/game/sa_addr.h
    // crt0 (0x100008): SetupHeap(0x8a5100, -1) at 0x1001e4, then jal 0x545b18 (_InitSys) at 0x1001e8.
    // SA's own CMemoryHeap starts at _end (0x8a5100+), so the runtime's guestMalloc heap and RPC/TLS pools move
    // into the kernel-reserved area (0x40000-0xC0000): core/guest/heap.h, with EndOfHeap below.
    constexpr uint32_t kRuntimeHeapBase = 0x00080000u;
    constexpr uint32_t kRuntimeHeapLimit = 0x000C0000u;
    constexpr uint32_t kRuntimePoolBase = 0x00040000u;

    PS2_GUEST_CC void cdReadDvdDualInfo(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t onDualPtr = getRegU32(ctx, 4) & 0x1FFFFFFFu;
        const uint32_t layer1Ptr = getRegU32(ctx, 5) & 0x1FFFFFFFu;
        if (onDualPtr && onDualPtr + 4u <= PS2_RAM_SIZE)
            std::memset(rdram + onDualPtr, 0, 4);
        if (layer1Ptr && layer1Ptr + 4u <= PS2_RAM_SIZE)
            std::memset(rdram + layer1Ptr, 0, 4);
        setReturnS32(ctx, 1);
        ctx->pc = GPR_U32(ctx, 31);
        (void)runtime;
    }

#ifdef SA_HAVE_SA_OVERLAYS
    PS2_GUEST_CC void loadOverlay(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        // [sa] first: an eviction call cut short by an EE checkpoint returns here again (sa_drawdist.h, SA_EVICT_RESUME)
        if (!gtasa::drawdist::ensureOverlayHeadroom(rdram, ctx, runtime))
            return;
        const uint32_t namePtr = getRegU32(ctx, 4) & 0x1FFFFFFFu;
        char name[64] = {};
        if (namePtr && namePtr < PS2_RAM_SIZE)
        {
            const size_t avail = std::min<size_t>(sizeof(name) - 1, PS2_RAM_SIZE - namePtr);
            std::memcpy(name, rdram + namePtr, avail);
            name[sizeof(name) - 1] = '\0';
        }
        sa_overlays::setActiveByName(name);
        noteActiveOverlay(name);
        gtasa::mapsave::overlayLoaded(*runtime, name); // [sa] the memory card code's hooks (sa_mapsave.h)
        gtasa::newids::hookEffectLoader(*runtime, name); // [sa] the `2dfx` lines of the IDE files (sa_newids.h)
        gtasa::newweapons::cardCodeLoaded(*runtime, name); // [sa] the mark of a mod's weapon in a save
        gtasa::quicksave::cardOverlayLoaded(*runtime, name);
        gtasa::clothescolors::clothesOverlayLoaded(*runtime, name); // [sa] sa_clothes_colors.cpp
        std::fprintf(stderr, "[sa-overlay] load %s\n", name);
        ps2GameFunction<kLoadOverlay>(rdram, ctx, runtime);
    }
    // UnloadOverlay needs nothing here: it only forgets the name, the code stays in memory until the next load, and the game
    // counts on that. "Supply Lines" and "Mike Toreno" clear their cutscene twice, the second time after the unload: with
    // the overlay switched off there, the game stopped at the end of the scene (issue #33).
#endif

    // [sa] Host strtod/atof helpers: guest newlib _strtod_r loops infinitely on small decimals like "0.002" in
    // HANDLING.CFG, and atof (0x54a340) / strtod (0x552f30) tail-call directly to _strtod_r (0x552018) in C++,
    // bypassing replaceFunction on 0x552018 alone. Handle all three entry points uniformly.
    double evalHostStrtod(uint8_t *rdram, uint32_t sRaw, uint32_t sePtr)
    {
        const uint32_t sPa = sRaw & 0x1FFFFFFFu;
        double val = 0.0;
        uint32_t endRaw = sRaw;
        if (sRaw != 0u && sPa < PS2_RAM_SIZE)
        {
            char buf[256] = {};
            const size_t maxLen = std::min<size_t>(sizeof(buf) - 1, PS2_RAM_SIZE - sPa);
            std::memcpy(buf, rdram + sPa, maxLen);
            buf[sizeof(buf) - 1] = '\0';
            char *endPtr = buf;
            val = std::strtod(buf, &endPtr);
            endRaw = sRaw + static_cast<uint32_t>(endPtr - buf);
        }
        if (sePtr != 0u)
        {
            const uint32_t sePa = sePtr & 0x1FFFFFFFu;
            if (sePa + 4u <= PS2_RAM_SIZE)
                std::memcpy(rdram + sePa, &endRaw, 4);
        }
        return val;
    }

    PS2_GUEST_CC void saStrtodR(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        const double val = evalHostStrtod(rdram, getRegU32(ctx, 5), getRegU32(ctx, 6));
        uint64_t bits = 0;
        std::memcpy(&bits, &val, sizeof(bits));
        SET_GPR_U64(ctx, 2, bits);
        ctx->pc = GPR_U32(ctx, 31);
    }

    PS2_GUEST_CC void saStrtod(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        const double val = evalHostStrtod(rdram, getRegU32(ctx, 4), getRegU32(ctx, 5));
        if (ctx->pc == kFnStrtodf)
        {
            const float fval = static_cast<float>(val);
            uint32_t fbits = 0;
            std::memcpy(&fbits, &fval, sizeof(fbits));
            setReturnU32(ctx, fbits);
            ctx->pc = GPR_U32(ctx, 31);
            return;
        }
        uint64_t bits = 0;
        std::memcpy(&bits, &val, sizeof(bits));
        SET_GPR_U64(ctx, 2, bits);
        ctx->pc = GPR_U32(ctx, 31);
    }

    // [sa] C3b: double atan2 (newlib __ieee754_atan2 0x535AE0, wrapper atan2 0x53B2F0). On the EE doubles are soft
    // floats passed whole in one 64-bit GPR (y in $a0, x in $a1, result in $v0), but the guest atan2 calls `fabs`
    // (0x53A4A8) and `atan` (0x539E70), which are bound to the runtime's float host stubs (they read $f12 / the low
    // word of $a0): the result was garbage. Its only caller is the IK joint-limit code (quat -> Euler, 0x4F93E0), so
    // every IK chain that clamps (the one-handed gun arm, PointArm) turned the arm about 90 degrees off target.
    PS2_GUEST_CC void saAtan2d(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        const uint64_t yb = GPR_U64(ctx, 4), xb = GPR_U64(ctx, 5);
        double y, x;
        std::memcpy(&y, &yb, sizeof(y));
        std::memcpy(&x, &xb, sizeof(x));
        const double r = std::atan2(y, x);
        uint64_t bits = 0;
        std::memcpy(&bits, &r, sizeof(bits));
        SET_GPR_U64(ctx, 2, bits);
        ctx->pc = GPR_U32(ctx, 31);
    }

    // [sa] Audit follow-up to saAtan2d: the other double libm entry points bound to float host stubs. Guest doubles live
    // whole in one 64-bit GPR ($a0 in, $v0 out); the stubs read $f12 and answered in $f0 (and left $v0 as the caller's
    // float->double widening of its own argument), so `sin(a)` / `cos(a)` came back as `a`.
    //   sin 0x53A968 / cos 0x53A380: only caller 0x2F9250 (a table of 32 slots, +0x1C = {cos, sin} of an angle in degrees
    //   * pi / 180, then normalised), reached from 0x527460.
    //   fabs 0x53A4A8 / floor 0x53A4E0: callers are only the guest `__ieee754_rem_pio2` (0x535E20) / `__kernel_rem_pio2`
    //   (0x5383A0), themselves reachable only through the stubbed sin / cos, and the atan2 fixed above.
    // They are replaced here with exact host versions. SA_MATHFIX=0 restores the stubs. SA_MATH_LOG=1 counts calls per
    // entry point (stderr, the first four and every 256th call of each); SA_MATH_CHECK=1 also runs the guest acos
    // (0x53B2D8, soft-double code that does not touch the stubs) next to the host one and reports the largest difference.
    struct MathLog
    {
        std::atomic<uint32_t> n[6]{};
    };
    MathLog g_mathLog;
    bool mathLogOn()
    {
        static const bool on = sa_env::is1("SA_MATH_LOG");
        return on;
    }
    void mathNote(int idx, const char *name, double a, double r)
    {
        if (!mathLogOn())
            return;
        const uint32_t k = ++g_mathLog.n[idx];
        if (k <= 4u || (k & 0xFFu) == 0u)
            std::fprintf(stderr, "[sa-math] %s #%u (%.6g) = %.9g\n", name, k, a, r);
    }
    double gprDouble(const R5900Context *ctx, int reg)
    {
        const uint64_t b = GPR_U64(ctx, reg);
        double d;
        std::memcpy(&d, &b, sizeof(d));
        return d;
    }
    void retDouble(R5900Context *ctx, double r)
    {
        uint64_t bits = 0;
        std::memcpy(&bits, &r, sizeof(bits));
        SET_GPR_U64(ctx, 2, bits);
        ctx->pc = GPR_U32(ctx, 31);
    }
    PS2_GUEST_CC void saSind(uint8_t *, R5900Context *ctx, PS2Runtime *)
    {
        const double a = gprDouble(ctx, 4), r = std::sin(a);
        mathNote(0, "sin", a, r);
        retDouble(ctx, r);
    }
    PS2_GUEST_CC void saCosd(uint8_t *, R5900Context *ctx, PS2Runtime *)
    {
        const double a = gprDouble(ctx, 4), r = std::cos(a);
        mathNote(1, "cos", a, r);
        retDouble(ctx, r);
    }
    PS2_GUEST_CC void saFabsd(uint8_t *, R5900Context *ctx, PS2Runtime *)
    {
        const double a = gprDouble(ctx, 4), r = std::fabs(a);
        mathNote(2, "fabs", a, r);
        retDouble(ctx, r);
    }
    PS2_GUEST_CC void saFloord(uint8_t *, R5900Context *ctx, PS2Runtime *)
    {
        const double a = gprDouble(ctx, 4), r = std::floor(a);
        mathNote(3, "floor", a, r);
        retDouble(ctx, r);
    }
    // acos stays the guest code; this wrapper only exists for SA_MATH_CHECK
    PS2_GUEST_CC void saAcosCheck(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const double a = gprDouble(ctx, 4);
        ps2GameFunction<kFnAcos>(rdram, ctx, runtime);
        const double got = gprDouble(ctx, 2), want = std::acos(a);
        mathNote(4, "acos(guest)", a, got);
        static double worst = 0.0;
        const double err = std::isnan(got) || std::isnan(want) ? (std::isnan(got) == std::isnan(want) ? 0.0 : 1e9) : std::fabs(got - want);
        if (err > worst)
        {
            worst = err;
            std::fprintf(stderr, "[sa-math] acos(%.9g): guest %.12g host %.12g (largest difference so far %.3g)\n", a, got, want, err);
        }
    }

    PS2_GUEST_CC void saAtof(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        const double val = evalHostStrtod(rdram, getRegU32(ctx, 4), 0u);
        uint64_t bits = 0;
        std::memcpy(&bits, &val, sizeof(bits));
        SET_GPR_U64(ctx, 2, bits);
        ctx->pc = GPR_U32(ctx, 31);
    }

    PS2_GUEST_CC void skipBootMovies(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)rdram;
        (void)runtime;
        std::fprintf(stderr, "[sa] skipping boot movies (SA_SKIP_MOVIES=1)\n");
        ctx->pc = GPR_U32(ctx, 31);
    }

    // [sa] The movie player's idle thread. mpeg.nm (the boot movies) runs its read / demux loop, a decoder thread
    // (0x89C370) and a thread that only yields, `loop: jal RotateThreadReadyQueue(2); b loop` (0x89A820, returning to
    // 0x89A830), all at priority 2; the read loop yields once per pass as well. Those yields hand the EE back and forth
    // for the whole movie, and every switch was a C++ exception through the dispatcher (~1 ms of host time) charged a
    // few EE cycles: emulated time crawled at ~1/8 of real time (7-9 VBlanks a second on a desktop, slower on a phone)
    // and the movies took minutes on a black screen. Here a rotate from the yielding loop brings the EE clock up to
    // real time first; with no other thread ready at its priority it is an idle step instead of a switch (as the
    // boot's idle thread, sa_loading.cpp: the host sleeps until the next event, at most 1 ms). The loop is recognised
    // by its code in guest memory (the overlay area is shared by all .NM files). SA_MOVIE_IDLE=0: the old rotate (and
    // none of the movie-end handling below).
    constexpr uint32_t kMovieIdleCallWord = 0x0C14ED94u, kMovieIdleBranchWord = 0x1000FFFDu;

    // another thread ready (queued, not running) at this priority: whether the rotate would switch. The snapshot is
    // the scheduler's own state, brought up to date first.
    bool readyAtPriority(EeScheduler &ee, int priority)
    {
        ee.publishSnapshot();
        const EeKernelSnapshot s = ee.snapshot();
        for (const EeThreadSnapshot &t : s.threads)
            if (t.id != s.runningThreadId && t.currentPriority == priority && t.status == EeThreadStatus::Ready)
                return true;
        return false;
    }

    // [sa] The end of a movie. The player reads the file into a ring and demuxes it (sceMpegDemuxPssRing); after the
    // last bytes it writes a sequence end code straight into its own video buffer (videoDecFlush, 0x89C230) and waits
    // for the decoder thread to see the library's end flag. The runtime's MPEG stub decodes from the demuxed stream and
    // never sees that buffer, so the decoder waited for pictures for ever after the last one (the boot hung on a black
    // screen after VCNTSC.PSS). The player's waits are recognised by where they yield: 0x89A2C8 (all input given,
    // waiting for the decoder: tell the stub the stream ended - it decodes what is left, serves it and sets the end
    // flag) and 0x89A1A8 (a movie's read loop: a new stream after an ended one).
    std::atomic<bool> g_movieInputEnded{false};
}

namespace ps2_stubs
{
    void notifyMpegCdStreamStart(PS2Runtime *runtime);
    void notifyMpegCdStreamEof(PS2Runtime *runtime);
    void mpegProgress(uint64_t &pictures, uint64_t &bytesDemuxed, uint64_t &demuxCalls);
}

namespace
{
    // [sa] Movie watchdog: the boot movies must never leave a black screen. While the player runs (its yields come
    // through here), a movie whose decoder serves no new picture for SA_MOVIE_WATCHDOG seconds (default 10, 0 = off)
    // is ended as if its file had ended (the stub decodes what is left, sets libmpeg's end flag and the player goes
    // on). SA_MOVIE_TRACE=1: a line a second with the player's progress.
    //
    // A skip (Cross, Start, Enter) pressed while the picture is stalled ends the movie after a second instead
    // (gtasa::movieSkipPressed, from the pad mapper): the player reads the pad only in its read loop, and a stalled
    // movie sits in its drain wait, where the key never reaches it.
    std::atomic<int64_t> g_movieSeenNs{0}; // steady clock of the movie player's last yield
    std::atomic<int64_t> g_movieSkipNs{0}; // steady clock of the last skip key while a movie played

    // [sa] The player's display ring. Its decoder thread decodes into two buffers (count word at +0xC of the block
    // 0x673094 into the player's data, base word at gp+0x1A64) and ends only once the display has taken both: the
    // display is a pair of VBlank handlers, switched on by the read loop once both buffers are full, and its flag is
    // the word at +0x800. A skip that comes before that (a second press of Start / Enter on the intro movie, which
    // starts as the first one skips the logos) sends the read loop to its drain wait with the buffers full and the
    // display off: the decoder thread then waits for ever on the count (0x89C3B8), the drain on the thread. Seen as
    // `ac-tex damaged`, "no new picture" and a stale window that no key skips. The drain wait calls this: display
    // off, buffers full = nobody will empty them, so the count goes to 0 and the thread ends. SA_MOVIE_RING_FIX=0:
    // not done on its own (the watchdog and a skip key still empty the ring when they fire).
    constexpr uint32_t kMoviePlayerBaseWord = 0x1A64u;     // gp-relative word: the player's data block
    constexpr uint32_t kMovieDisplayFlag = 0x800u;         // block +: the VBlank display handlers' on flag

    bool movieBlock(uint8_t *rdram, R5900Context *ctx, uint32_t &block)
    {
        std::memcpy(&block, rdram + ((GPR_U32(ctx, 28) + kMoviePlayerBaseWord) & 0x1FFFFFFFu), 4);
        return block >= ::gtasa::addr::kGuestRamLow && block < kMovieBlockEnd;
    }

    bool breakDisplayRing(uint8_t *rdram, R5900Context *ctx, bool force)
    {
        static const bool on = sa_env::defaultOn("SA_MOVIE_RING_FIX");
        uint32_t block = 0;
        if ((!on && !force) || !movieBlock(rdram, ctx, block))
            return false;
        uint32_t display = 0, count = 0;
        std::memcpy(&display, rdram + block + kMovieDisplayFlag, 4);
        std::memcpy(&count, rdram + block + kMovieRingCount, 4);
        if (count == 0 || (display != 0 && !force))
            return false;
        const uint32_t zero = 0;
        std::memcpy(rdram + block + kMovieRingCount, &zero, 4);
        std::fprintf(stderr, "[sa] movie: the display ring holds %u picture(s) and nobody takes them, emptied it\n", count);
        return true;
    }

    bool movieCallAt(uint8_t *rdram, uint32_t ra)
    {
        uint32_t call = 0;
        std::memcpy(&call, rdram + ra - 8u, 4);
        return call == (0x0C000000u | (kMovieYieldCall >> 2)); // jal 0x89A360
    }

    // [sa] A movie the watchdog (or a skip on a stalled picture) ended that is still on 2 s later is left by force: the
    // ending above only reaches the runtime's decoder stub, and a player whose decoder is not the stub (mpeg.nm built
    // without its library stubs, MOVIEHANG: the game's own libmpeg waiting for an IPU that is not emulated) or whose
    // threads wait somewhere else never saw it, so the watchdog said "ending it" every 10 s for ever. At the read
    // loop's next yield (its pass, its flush wait or its end wait: the thread whose frame is 0x89A090's) the decoder
    // state word (player struct +0xA8, s3 there) is set to 3, "decoder thread done", and the yield returns into the end
    // wait (0x89A2C8, a resume point of the generated code), which then takes the loop's own exit (display off, sound
    // stopped, return 1); the caller ends the decoder threads and the boot goes on to the next movie or the game.
    // SA_MOVIE_FORCE_END=0: never (the old watchdog).
    bool forceMovieExit(uint8_t *rdram, R5900Context *ctx, uint32_t ra)
    {
        static const bool on = sa_env::defaultOn("SA_MOVIE_FORCE_END");
        if (!on || (ra != kMovieReadLoopReturn && ra != kMovieFlushReturn && ra != kMovieDrainReturn) || !movieCallAt(rdram, ra))
            return false;
        uint32_t exitCall = 0;
        std::memcpy(&exitCall, rdram + kMovieExitPath, 4);
        if (exitCall != 0x0C226794u) // jal 0x899E50 (display off): the mpeg.nm this was read from
            return false;
        const uint32_t player = GPR_U32(ctx, 19) & 0x1FFFFFFFu; // s3: the player's mpeg struct (0x89C1C0 reads +0xA8)
        if (player < ::gtasa::addr::kGuestRamLow || player + kMovieDecoderState + 4u > kMovieBlockEnd)
            return false;
        const uint32_t done = 3; // the decoder thread's last word (0x89C3D4)
        std::memcpy(rdram + player + kMovieDecoderState, &done, 4);
        SET_GPR_U32(ctx, 31, kMovieDrainReturn);
        breakDisplayRing(rdram, ctx, true);
        ps2EndMovieFrames(); // the game's picture again, not the movie's last one
        std::fprintf(stderr, "[sa] movie: still playing 2 s after it was ended, left it (SA_MOVIE_FORCE_END)\n");
        return true;
    }

    void movieWatchdog(uint8_t *rdram, R5900Context *ctx, uint32_t ra, PS2Runtime *runtime)
    {
        if (ra != kMovieIdleReturn && ra != kMovieReadLoopReturn && ra != kMovieDrainReturn && ra != kMovieFlushReturn)
            return;
        static const int limit = sa_env::intOr("SA_MOVIE_WATCHDOG", 10);
        static const bool trace = sa_env::isSet("SA_MOVIE_TRACE");
        static uint64_t lastPictures = ~0ull;
        static auto lastProgress = std::chrono::steady_clock::now(), lastSeen = lastProgress, lastTrace = lastProgress;
        static auto endedAt = std::chrono::steady_clock::time_point{}; // when the watchdog ended this movie ({}: it did not)
        const auto now = std::chrono::steady_clock::now();
        uint64_t pictures = 0, bytes = 0, demux = 0;
        ps2_stubs::mpegProgress(pictures, bytes, demux);
        if (pictures != lastPictures || now - lastSeen > std::chrono::seconds(1)) // a new picture, or a new movie
        {
            lastPictures = pictures;
            lastProgress = now;
            endedAt = {};
        }
        lastSeen = now;
        g_movieSeenNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count(),
                            std::memory_order_relaxed);
        if (trace && now - lastTrace > std::chrono::seconds(1))
        {
            lastTrace = now;
            uint32_t block = 0, count = ~0u, display = ~0u;
            if (movieBlock(rdram, ctx, block))
            {
                std::memcpy(&display, rdram + block + kMovieDisplayFlag, 4);
                std::memcpy(&count, rdram + block + kMovieRingCount, 4);
            }
            std::fprintf(stderr, "[movie] pictures=%llu sound=%llu vsync=%llu display=%u ring=%u\n",
                         static_cast<unsigned long long>(pictures), static_cast<unsigned long long>(ps2AudioMoviePlayed()),
                         static_cast<unsigned long long>(runtime->eeScheduler().currentVSyncTick()), display, count);
        }
        if (endedAt != std::chrono::steady_clock::time_point{} && now - endedAt >= std::chrono::seconds(2) &&
            forceMovieExit(rdram, ctx, ra))
        {
            endedAt = {};
            lastProgress = now;
            g_movieInputEnded.store(true, std::memory_order_relaxed); // the next movie's read loop starts a new stream
            return;
        }
        const int64_t skipNs = g_movieSkipNs.load(std::memory_order_relaxed);
        const bool skipAsked = skipNs != 0 && sa_clock::nowNs() - skipNs < 3000000000ll;
        const bool stalled = now - lastProgress > std::chrono::seconds(1);
        if ((skipAsked && stalled) || (limit > 0 && now - lastProgress > std::chrono::seconds(limit)))
        {
            if (skipAsked)
                std::fprintf(stderr, "[sa] movie: skip pressed while the picture is stalled, ending it\n");
            else
                std::fprintf(stderr, "[sa] movie: no new picture for %d s, ending it (SA_MOVIE_WATCHDOG)\n", limit);
            lastProgress = now;
            if (endedAt == std::chrono::steady_clock::time_point{})
                endedAt = now;
            g_movieSkipNs.store(0, std::memory_order_relaxed);
            g_movieInputEnded.store(true, std::memory_order_relaxed);
            ps2_stubs::notifyMpegCdStreamEof(runtime);
            breakDisplayRing(rdram, ctx, true);
        }
    }

    PS2_GUEST_CC void rotateThreadReadyQueue(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        movieWatchdog(rdram, ctx, GPR_U32(ctx, 31), runtime);
        const uint32_t ra = GPR_U32(ctx, 31); // after a forced end (forceMovieExit) the read loop's end wait
        if (ra == kMovieDrainReturn && !g_movieInputEnded.load(std::memory_order_relaxed) && movieCallAt(rdram, ra))
        {
            g_movieInputEnded.store(true, std::memory_order_relaxed);
            ps2_stubs::notifyMpegCdStreamEof(runtime);
        }
        if (ra == kMovieDrainReturn && movieCallAt(rdram, ra))
            breakDisplayRing(rdram, ctx, false);
        else if (ra == kMovieReadLoopReturn && g_movieInputEnded.load(std::memory_order_relaxed) && movieCallAt(rdram, ra))
        {
            g_movieInputEnded.store(false, std::memory_order_relaxed);
            ps2_stubs::notifyMpegCdStreamStart(runtime);
        }
        if (ra == kMovieIdleReturn)
        {
            uint32_t call = 0, branch = 0;
            std::memcpy(&call, rdram + kMovieIdleCall, 4);
            std::memcpy(&branch, rdram + kMovieIdleReturn, 4);
            EeScheduler &ee = runtime->eeScheduler();
            const int priority = static_cast<int>(GPR_U32(ctx, 4));
            if (call == kMovieIdleCallWord && branch == kMovieIdleBranchWord)
            {
                if (!readyAtPriority(ee, priority))
                {
                    ee.idleStep(true, 1000u);
                    setReturnS32(ctx, 0);
                    ctx->pc = ra;
                    return;
                }
                ee.syncToRealTime(EeScheduler::kEeClockHz / 5u);
            }
        }
        ps2GameFunction<kRotateThreadReadyQueue>(rdram, ctx, runtime);
    }

    // [sa] libc rand() (0x550248). The generic host stub returned std::rand() & 0x7FFF, but SA's newlib rand() is the
    // 64-bit LCG whose result is 31 bits: the game scales it by 2^31 (`rand / 2147483648.0f`, 0x4f000000) and takes
    // `(rand >> 6) % n`. With 15 bits every such draw collapsed to ~0 / the first 512 entries: ambient cars were
    // created at the same two path nodes, always heading away from the player, and removed again (cycle 20b traffic).
    // This keeps newlib's exact state (_REENT->_rand_next at *(0x62ae88) + 0xa8, seeded by the game's own srand).
    // SA_RAND15=1 restores the old host stub.
    PS2_GUEST_CC void saRand(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        (void)runtime;
        uint32_t reent = 0;
        std::memcpy(&reent, rdram + kRandReentPtr, 4);
        reent &= 0x1FFFFFFFu;
        if (reent < ::gtasa::addr::kGuestRamLow || reent + 0xB0u > PS2_RAM_SIZE)
        {
            setReturnS32(ctx, std::rand() & 0x7FFFFFFF);
            ctx->pc = GPR_U32(ctx, 31);
            return;
        }
        uint64_t next = 0;
        std::memcpy(&next, rdram + reent + 0xA8u, 8);
        next = next * 6364136223846793005ull + 1ull;
        std::memcpy(rdram + reent + 0xA8u, &next, 8);
        setReturnS32(ctx, static_cast<int32_t>((next >> 32) & 0x7FFFFFFFull));
        ctx->pc = GPR_U32(ctx, 31);
    }

    // [sa] The simple car task 0x32E (made by the enter-car task for a door) starts its anim from the door at task +0x18: 8 / 9
    // -> anim 0x181, 10 / 11 -> 0x180. Any other door (-1: the enter-car task found none, e.g. a script gives the player that
    // task for a car while he sits in another one) leaves the anim id unset: BlendAnimation then copies a garbage animation of
    // the vehicle anim group (index id - 351 = -351, node count -3108) and asks the allocator for -0x12300 bytes, which retries
    // for ever (the heap-guard end of tp_sweep at ~176 s of a new game, ALLOCBISECT). Such a task now ends (its finished byte
    // +0x08, which ProcessPed 0x4397F0 checks first) instead of starting an anim. SA_CAR_DOOR_GUARD=0: the game's code.
    PS2Runtime::RecompiledFunction g_origCarDoorStartAnim = nullptr;
    PS2_GUEST_CC void carDoorTaskStartAnim(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t task = GPR_U32(ctx, 4) & sa_guest::kKsegMask;
        const bool ok = sa_guest::inRam(task, 0x1Cu);
        const int32_t door = sa_guest::load<int32_t>(rdram, task + 0x18u, ok);
        if (!ok || (door >= 8 && door <= 11))
            return g_origCarDoorStartAnim(rdram, ctx, runtime);
        static std::atomic<int> logged{0};
        if (logged.fetch_add(1) < 8)
            std::fprintf(stderr, "[sa] car door task 0x%x (vehicle 0x%x) has door %d: ended instead of starting a garbage anim (SA_CAR_DOOR_GUARD)\n",
                         task, sa_guest::load<uint32_t>(rdram, task + 0x10u, ok), door);
        sa_guest::store<uint8_t>(rdram, task + 0x08u, ok, uint8_t{1});
        ctx->pc = GPR_U32(ctx, 31);
    }

    void applySa(PS2Runtime &runtime)
    {
        std::fprintf(stderr, "[sa] San Andreas bring-up bindings\n");
        core::guestheap::Layout heap;
        heap.tag = "sa";
        heap.afterSetupHeap = kAfterSetupHeap;
        heap.runtimeHeapBase = kRuntimeHeapBase, heap.runtimeHeapLimit = kRuntimeHeapLimit, heap.poolBase = kRuntimePoolBase;
        // EndOfHeap: the main thread's stack base (SetupThread(-1, stack_size=0x4000)) as the sbrk ceiling, below a top of 32 MB (the PS2's,
        // SA_RAM_MB=32) or more (sa_limits.cpp: the game's heap grows into it)
        heap.endOfHeap = kEndOfHeap;
        heap.ramTop = &gtasa::limits::guestRamTop;
        heap.mainStack = 0x4000u;
        core::guestheap::install(runtime, heap);
        runtime.replaceFunction(kCdReadDvdDualInfo, &cdReadDvdDualInfo);
#ifdef SA_HAVE_SA_OVERLAYS
        sa_overlays::install();
        runtime.replaceFunction(kLoadOverlay, &loadOverlay);
#endif
        if (sa_env::defaultOn("SA_SKIP_MOVIES"))
            runtime.replaceFunction(kPlayBootMovies, &skipBootMovies);
        if (sa_env::defaultOn("SA_MOVIE_IDLE"))
            runtime.replaceFunction(kRotateThreadReadyQueue, &rotateThreadReadyQueue); // [sa] the movies' idle thread
        if (!sa_env::is1("SA_RAND15"))
            runtime.replaceFunction(kFnRand, &saRand); // [sa] 31-bit newlib rand (the stub gave 15 bits)
        runtime.replaceFunction(kFnAtof, &saAtof);
        runtime.replaceFunction(kFnStrtod, &saStrtod);
        runtime.replaceFunction(kFnStrtodR, &saStrtodR);
        if (sa_env::defaultOn("SA_AIMARM"))
        {
            runtime.replaceFunction(kFnAtan2, &saAtan2d); // atan2 (tail-jumps to the one below)
            runtime.replaceFunction(kFnIeee754Atan2, &saAtan2d); // __ieee754_atan2
        }
        // [sa] texture cache keys by upload content (see PATCHES): SA re-sends every texture each frame (T8 as CT32, CLUT and
        // mip levels into the same pages), so the page-generation keys missed ~99% of the time and the GS stage re-decoded
        // ~120 textures a frame. SA_BLOCK_KEYS=0 (or PS2X_HW_BLOCK_KEYS=0) = the old page keys.
        if (sa_env::defaultOn("SA_BLOCK_KEYS"))
            gsHwSetBlockContentKeys(true);
        if (sa_env::defaultOn("SA_MATHFIX"))
        {
            runtime.replaceFunction(kFnSin, &saSind); // sin
            runtime.replaceFunction(kFnCos, &saCosd); // cos
            runtime.replaceFunction(kFnFabs, &saFabsd); // fabs
            runtime.replaceFunction(kFnFloor, &saFloord); // floor
        }
        if (sa_env::is1("SA_MATH_CHECK"))
            runtime.replaceFunction(kFnAcos, &saAcosCheck); // acos: guest vs host
        // [sa] car door task guard (ALLOCBISECT, see PATCHES): SA_CAR_DOOR_GUARD=0 = the game's code as it is
        if (sa_env::defaultOn("SA_CAR_DOOR_GUARD"))
            core::hook::replace(runtime, kFnCarDoorTaskStartAnim, &carDoorTaskStartAnim, g_origCarDoorStartAnim, "overrides");
        sa::hleworld::install();
    }
}

PS2_REGISTER_GAME_OVERRIDE("GTA San Andreas (SLUS-20946)", "SLUS_209.46", kElfEntry, 0u, &applySa)

#if defined(SA_HAVE_SA_OVERLAYS) && !defined(SA_SPLIT_RUNTIME)
PS2Runtime::RecompiledFunction saOverlayLookup_cutscene(uint32_t address); // generated-sa/overlays/ovl_cutscene.cpp
#endif

// [sa] sa_overlays.h: the overlay the game has loaded ("" on a build without overlays, e.g. the split runtime)
std::string sa_overlays::activeName()
{
    std::lock_guard<std::mutex> lock(g_overlayNameMutex);
    return g_overlayName;
}

// [sa] sa_overlays.h: CUTSCENE.NM's recompiled functions, for hooks through ps2_overlay::wrap
#ifndef SA_SPLIT_RUNTIME // the split runtime (libmain.so): pack_loader.cpp forwards to the pack
PS2Runtime::RecompiledFunction sa_overlays::cutsceneFunction(uint32_t address)
{
#ifdef SA_HAVE_SA_OVERLAYS
    return saOverlayLookup_cutscene(address);
#else
    (void)address;
    return nullptr;
#endif
}
#endif // !SA_SPLIT_RUNTIME

namespace gtasa
{
    bool bootMovieActive();
    void movieSkipPressed();
}

// [sa] a skip key (Cross, Start, Enter) was pressed while a boot movie plays (sa_controls.cpp)
void gtasa::movieSkipPressed()
{
    g_movieSkipNs.store(sa_clock::nowNs(), std::memory_order_relaxed);
}

// [sa] a boot movie is playing: its player yielded within the last half second (sa_controls.cpp: Start skips it)
bool gtasa::bootMovieActive()
{
    const int64_t seen = g_movieSeenNs.load(std::memory_order_relaxed);
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return seen != 0 && now - seen < 500000000;
}
