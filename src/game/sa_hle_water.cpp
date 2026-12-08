// [sa] Native water (docs/PERFORMANCE.md "Water"). The detailed sea / lake water near the camera is one VU1 program
// (ELF 0x5e3820, four uploads at VU 0x0000-0x1a50): per patch it tessellates 2 m cells, computes the wave heights,
// colours and texture coordinates, transforms and clips the triangles and kicks them to the GS. Up to ~1 M VU1 cycles a
// batch: on the emulated VU1 (even compiled) that was about half the render worker's time near water.
//
// Here the program runs as its untimed copy (tools/vu1_recomp.py "@untimed sa_water", runtime/ps2_vu1_untimed.h): the
// same arithmetic as the compiled VU1 code, without the cycle-by-cycle bookkeeping, on the VU1's own data memory, its
// GS packets sent as the XGKICKs would send them. Its registers live here between batches (the game starts a batch
// at 0x0000, which sets them up, then continues at 0x0390); a continuation without that set-up goes to the VU1.
//
// SA_WATER_THREADS=N: a batch's patches run on N threads (default cores / 4, at most 4; 1 = serial).
// SA_WATER_NATIVE=0: the VU1 runs it as before. SA_WATER_NATIVE_VERIFY=1: both run, the VU1's result is used and the
// native GS packets / VU1 data memory are compared with it (differences on stderr).
#include "game/sa_hle_water.h"
#include "util/clock.h" // sa_clock: the one steady clock
#include "game/sa_hle_untimed.h" // [sa] writeVerifyDump (the verify dump format both share)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "runtime/gs/gs_draw_source.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/ps2_vu1_tap.h"
#include "runtime/ps2_vu1_untimed.h"

#include <chrono>
#include <algorithm>
#include <atomic>
#include <cfenv>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace sa::hlewater
{
    namespace
    {
        const bool kEnabled = sa_env::flag("SA_WATER_NATIVE", true);
        const bool kVerify = sa_env::flag("SA_WATER_NATIVE_VERIFY", false);
        // SA_WATER_NATIVE=2 (diagnostics): the program runs but its GS packets are dropped - no water drawn
        const bool kDropDraws = sa_env::firstIs("SA_WATER_NATIVE", '2');
        constexpr uint32_t kProducerTag = 0xedceu; // what the VU1 path tags these draws with (ps2_runtime.cpp)
        constexpr uint64_t kMaxPairs = 50'000'000u; // a batch is ~1 M pairs at most

        const Vu1UntimedProgram *program()
        {
            static const Vu1UntimedProgram *p = [] {
                const Vu1UntimedProgram *found = vu1FindUntimed("sa_water");
                if (kEnabled && !found)
                    std::fprintf(stderr, "[sa-water] the generated VU1 code has no untimed water program (recompile): "
                                         "the VU1 draws the water\n");
                return found;
            }();
            return p;
        }

        Vu1UntimedState g_u;
        bool g_haveSetup = false;  // a 0x0000 batch ran here: the registers are the program's
        bool g_broken = false;     // the untimed copy stopped on something it cannot run: VU1 from now on
        uint64_t g_codeGen = ~0ull;
        bool g_resident = false;

        // verify mode
        std::vector<uint8_t> g_scratch, g_input;
        Vu1UntimedState g_stateBefore;
        uint32_t g_startPc = 0;
        std::vector<std::vector<uint8_t>> g_nativeKicks, g_vuKicks;
        bool g_verifyPending = false;
        uint64_t g_verified = 0, g_mismatches = 0;

        int g_callerRounding = FE_TONEAREST;
        // SA_WATER_PROF=1: wall time of the water program's arithmetic vs the kicks' GS processing, every 256 batches
        const bool kProf = sa_env::flag("SA_WATER_PROF", false);
        double g_kickMs = 0, g_totMs = 0; uint64_t g_profN = 0, g_kickBytes = 0, g_kicks = 0;
        using sa_clock::nowMsF; // util/clock.h (milliseconds with the fraction)

        void sendKick(void *, const uint8_t *packet, uint32_t bytes)
        {
            GS *gs = ps2hle::gs();
            if (!gs || kDropDraws)
                return;
            const double t0 = kProf ? nowMsF() : 0.0;
            struct Acc { double t0; ~Acc() { if (kProf) g_kickMs += nowMsF() - t0; } } acc{t0};
            g_kickBytes += bytes; ++g_kicks;
            std::fesetround(g_callerRounding); // the GS front end runs in the caller's rounding (as finishXgkick does)
            gsSetPath1Producer(kProducerTag, false);
            gsSetCurrentGifPath(1u);
            gs->processGIFPacket(packet, bytes);
            gsSetCurrentGifPath(3u);
            std::fesetround(FE_TOWARDZERO);
        }
        void captureKick(void *, const uint8_t *packet, uint32_t bytes)
        {
            g_nativeKicks.emplace_back(packet, packet + bytes);
        }


        // ---- parallel batches (SA_WATER_THREADS) -------------------------------------------------------------------
        // A batch is `count` independent patches (5 qwords each from `ptr`; VU 1001.z / 1001.w hold the pointer and the
        // number left, the loop 0x0110-0x0378). After the set-up (pairs up to 0x0110) the patches are cut into chunks that
        // helper threads run on private copies of the registers and data memory (same untimed function, same arithmetic);
        // the GS packets of each chunk are kept and handed over in patch order, so the packet stream is the serial one.
        // The last chunk runs on the real state (the registers and data memory the next MSCNT continues from). Nothing
        // carries from one patch to the next (SA_WATER_NATIVE_VERIFY=1 compares the packets with the VU1's).
        const int kThreads = [] {
            const int hc = static_cast<int>(std::thread::hardware_concurrency());
            return std::max(1, std::min(8, sa_env::intOr("SA_WATER_THREADS", std::min(4, std::max(1, hc / 4)))));
        }();

        struct ChunkOut
        {
            std::vector<uint8_t> bytes; // [u32 size][packet] ...
        };
        void captureChunk(void *ctx, const uint8_t *packet, uint32_t bytes)
        {
            auto &v = static_cast<ChunkOut *>(ctx)->bytes;
            const size_t at = v.size();
            v.resize(at + 4 + bytes);
            std::memcpy(v.data() + at, &bytes, 4);
            std::memcpy(v.data() + at + 4, packet, bytes);
        }

        struct Job
        {
            const Vu1UntimedProgram *prog = nullptr;
            Vu1UntimedState s0;               // after the set-up
            uint8_t data0[0x4000];            // data memory after the set-up
            uint32_t ptr = 0, count = 0, nchunks = 0;
            std::atomic<uint64_t> next{0};    // (generation << 32) | next chunk to take
            std::atomic<uint32_t> done{0};
            std::atomic<bool> failed{false};
            std::vector<ChunkOut> out;
        };
        Job g_job;
        std::mutex g_poolMutex;
        std::condition_variable g_poolCv;
        std::atomic<uint32_t> g_poolGen{0};
        std::atomic<bool> g_poolStop{false};

        uint32_t chunkFirst(const Job &j, uint32_t i) { return static_cast<uint32_t>((uint64_t)j.count * i / j.nchunks); }

        void setPatchRange(uint8_t *data, uint32_t ptr, uint32_t n)
        {
            std::memcpy(data + 1001 * 16 + 8, &ptr, 4);
            std::memcpy(data + 1001 * 16 + 12, &n, 4);
        }

        // chunks [0, nchunks - 1) are taken by whoever is free; `scratch` is the thread's own data memory
        void runChunks(Job &j, Vu1UntimedState &st, uint8_t *scratch, uint32_t gen)
        {
            for (;;)
            {
                uint64_t v = j.next.load(std::memory_order_acquire);
                uint32_t i;
                do
                {
                    i = static_cast<uint32_t>(v);
                    if (static_cast<uint32_t>(v >> 32) != gen || i + 1u >= j.nchunks) // the last chunk is the caller's, on the real state
                        return;
                } while (!j.next.compare_exchange_weak(v, v + 1u, std::memory_order_acq_rel));
                st = j.s0;
                std::memcpy(scratch, j.data0, 0x4000);
                const uint32_t a = chunkFirst(j, i), b = chunkFirst(j, i + 1u);
                setPatchRange(scratch, j.ptr + 5u * a, b - a);
                st.data = scratch;
                st.kick = &captureChunk;
                st.kickCtx = &j.out[i];
                st.error = false;
                if (j.prog->fn(st, 0x0110u, kMaxPairs) != Vu1UntimedResult::Ended)
                    j.failed.store(true);
                j.done.fetch_add(1u);
            }
        }

        void helperMain()
        {
            static thread_local Vu1UntimedState st;
            static thread_local uint8_t scratch[0x4000];
            uint32_t seen = g_poolGen.load();
            for (;;)
            {
                // spin a little: the next batch of a burst follows within a few hundred microseconds
                const auto t0 = std::chrono::steady_clock::now();
                while (g_poolGen.load(std::memory_order_acquire) == seen && !g_poolStop.load())
                {
                    if (std::chrono::steady_clock::now() - t0 > std::chrono::microseconds(300))
                    {
                        std::unique_lock<std::mutex> lk(g_poolMutex);
                        g_poolCv.wait(lk, [&] { return g_poolGen.load() != seen || g_poolStop.load(); });
                    }
                    else
                        std::this_thread::yield();
                }
                if (g_poolStop.load())
                    return;
                seen = g_poolGen.load();
                std::fesetround(FE_TOWARDZERO);
                runChunks(g_job, st, scratch, seen);
            }
        }

        void startPool()
        {
            static bool started = false;
            if (started)
                return;
            started = true;
            for (int i = 1; i < kThreads; ++i)
                std::thread(helperMain).detach();
        }

        // the batch from the pair at `startPc` on
        Vu1UntimedResult runBatch(const Vu1UntimedProgram &p, uint32_t startPc)
        {
            const bool canSplit = kThreads > 1 && (startPc == 0x0000u || startPc == 0x0390u);
            if (!canSplit)
                return p.fn(g_u, startPc, kMaxPairs);
            // set-up: 34 pairs from 0x0000, 6 pairs from the continuation at 0x0390 (B 0x00f0, XTOP / XITOP), up to 0x0110
            const Vu1UntimedResult pre = p.fn(g_u, startPc, startPc == 0u ? 34u : 6u);
            // stops on the pair limit before the pair at 0x0110 (errorPc keeps the start: s.pc is only written at branches)
            if (pre != Vu1UntimedResult::Error || g_u.errorPc != startPc)
                return pre;
            g_u.error = false;
            uint32_t ptr, count;
            std::memcpy(&ptr, g_u.data + 1001 * 16 + 8, 4);
            std::memcpy(&count, g_u.data + 1001 * 16 + 12, 4);
            ptr &= 0xFFFFu;
            count &= 0xFFFFu;
            if (count < 8u || count > 4096u)
                return p.fn(g_u, 0x0110u, kMaxPairs);
            startPool();
            Job &j = g_job;
            j.prog = &p;
            j.s0 = g_u;
            std::memcpy(j.data0, g_u.data, 0x4000);
            j.ptr = ptr;
            j.count = count;
            j.nchunks = std::min<uint32_t>(count, static_cast<uint32_t>(kThreads) * 4u);
            j.done.store(0);
            j.failed.store(false);
            j.out.assign(j.nchunks, ChunkOut{});
            const uint32_t gen = g_poolGen.load() + 1u;
            j.next.store(static_cast<uint64_t>(gen) << 32, std::memory_order_release); // last: opens the job to the helpers
            {
                std::lock_guard<std::mutex> lk(g_poolMutex);
                g_poolGen.store(gen, std::memory_order_release);
            }
            g_poolCv.notify_all();
            // the caller: chunks the helpers have not taken, then the last chunk on the real state
            static Vu1UntimedState st;
            static uint8_t scratch[0x4000];
            runChunks(j, st, scratch, gen);
            const uint32_t a = chunkFirst(j, j.nchunks - 1u);
            setPatchRange(g_u.data, ptr + 5u * a, count - a);
            const auto realKick = g_u.kick;
            void *const realCtx = g_u.kickCtx;
            g_u.kick = &captureChunk;
            g_u.kickCtx = &j.out[j.nchunks - 1u];
            const Vu1UntimedResult r = p.fn(g_u, 0x0110u, kMaxPairs);
            g_u.kick = realKick;
            g_u.kickCtx = realCtx;
            while (j.done.load(std::memory_order_acquire) + 1u < j.nchunks)
                std::this_thread::yield();
            if (j.failed.load())
                return Vu1UntimedResult::Error;
            for (const ChunkOut &o : j.out)
                for (size_t at = 0; at < o.bytes.size();)
                {
                    uint32_t n;
                    std::memcpy(&n, o.bytes.data() + at, 4);
                    g_u.kick(g_u.kickCtx, o.bytes.data() + at + 4, n);
                    at += 4u + n;
                }
            return r;
        }

        bool resident(const ps2hle::MscalContext &c, const Vu1UntimedProgram &p)
        {
            if (c.codeGeneration != g_codeGen)
            {
                g_codeGen = c.codeGeneration;
                g_resident = c.vuCode && std::memcmp(c.vuCode + p.vuAddress, p.code, p.bytes) == 0;
            }
            return g_resident;
        }

        // the program runs long after the previous one ended: whatever was still in flight has landed
        void settle()
        {
            g_u.t += 1000u;
            Vu1Untimed::commitQ(g_u);
            Vu1Untimed::commitP(g_u);
            Vu1Untimed::commitFlags(g_u);
        }
    }

    bool beforeMscal(const ps2hle::MscalContext &c)
    {
        if (!kEnabled || g_broken)
            return false;
        const Vu1UntimedProgram *p = program();
        if (!p || !c.vuData || !resident(c, *p))
            return false;
        uint32_t startPc;
        if (c.isMscnt)
        {
            if (!g_haveSetup)
                return false;
            startPc = g_u.s.pc;
        }
        else
        {
            startPc = c.startPc;
            if (startPc == 0u)
                g_haveSetup = true;
            else if (!g_haveSetup)
                return false; // the VU1 has the registers of the set-up batch
        }
        static bool s_announced = false;
        if (!s_announced)
        {
            s_announced = true;
            std::fprintf(stderr, "[sa-water] native water program%s (SA_WATER_NATIVE=0: VU1)\n", kVerify ? ", verifying against the VU1" : "");
        }
        settle();
        g_u.s.top = c.top;
        g_u.s.itop = c.itop;
        g_u.error = false;
        if (kVerify)
        {
            g_scratch.assign(c.vuData, c.vuData + 0x4000);
            g_input = g_scratch;
            g_stateBefore = g_u;
            g_startPc = startPc;
            g_u.data = g_scratch.data();
            g_u.kick = &captureKick;
            g_nativeKicks.clear();
        }
        else
        {
            g_u.data = c.vuData;
            g_u.kick = &sendKick;
        }
        g_u.kickCtx = nullptr;
        g_callerRounding = std::fegetround();
        std::fesetround(FE_TOWARDZERO); // the VU's rounding, as VU1Interpreter::runLoop sets it
        const double tStart = kProf ? nowMsF() : 0.0;
        const Vu1UntimedResult r = runBatch(*p, startPc);
        std::fesetround(g_callerRounding);
        if (kProf)
        {
            g_totMs += nowMsF() - tStart;
            if ((++g_profN & 255u) == 0u)
            {
                std::fprintf(stderr, "[sa-water-prof] %llu batches: total %.1f ms (per batch %.3f), of which kicks (GS) %.1f ms; %llu kicks %llu bytes\n",
                             (unsigned long long)g_profN, g_totMs, g_totMs / 256.0, g_kickMs, (unsigned long long)g_kicks, (unsigned long long)g_kickBytes);
                g_totMs = g_kickMs = 0; g_kicks = g_kickBytes = 0;
            }
        }
        if (r != Vu1UntimedResult::Ended)
        {
            std::fprintf(stderr, "[sa-water] the untimed water program stopped at VU 0x%04x (start 0x%04x): VU1 from now on\n",
                         g_u.errorPc, startPc);
            g_broken = true;
            if (kVerify)
                return false;
            return true; // its packets went out already: the VU1 cannot redo the batch
        }
        if (!kVerify)
            return true;
        g_vuKicks.clear();
        ps2vu1tap::g_kicks = &g_vuKicks;
        g_verifyPending = true;
        return false;
    }

    void afterMscal(const ps2hle::MscalContext &c)
    {
        if (!g_verifyPending)
            return;
        g_verifyPending = false;
        ps2vu1tap::g_kicks = nullptr;
        ++g_verified;
        if (kThreads > 1)
        {
            // a split batch starts its chunks from the registers of the set-up, not of the patch before: the lanes the program
            // never writes (W of the packed ST, which the GS ignores) can differ. Compare without them.
            auto mask = [](std::vector<std::vector<uint8_t>> &kicks) {
                for (auto &k : kicks)
                    for (size_t at = 0; at + 16 <= k.size();)
                    {
                        uint64_t lo, hi;
                        std::memcpy(&lo, k.data() + at, 8);
                        std::memcpy(&hi, k.data() + at + 8, 8);
                        const uint32_t nloop = static_cast<uint32_t>(lo & 0x7FFFu);
                        const uint32_t flg = static_cast<uint32_t>((lo >> 58) & 3u);
                        uint32_t nreg = static_cast<uint32_t>(lo >> 60);
                        if (nreg == 0u)
                            nreg = 16u;
                        at += 16;
                        if (flg != 0u)
                            break;
                        for (uint32_t l = 0; l < nloop; ++l)
                            for (uint32_t r = 0; r < nreg; ++r, at += 16)
                                if (at + 16 <= k.size() && ((hi >> (4 * r)) & 15u) == 2u)
                                    std::memset(k.data() + at + 12, 0, 4);
                    }
            };
            mask(g_nativeKicks);
            mask(g_vuKicks);
        }
        bool same = g_nativeKicks.size() == g_vuKicks.size();
        size_t firstKick = 0, firstByte = 0;
        for (size_t k = 0; same && k < g_vuKicks.size(); ++k)
        {
            if (g_nativeKicks[k] != g_vuKicks[k])
            {
                same = false;
                firstKick = k;
                const size_t n = std::min(g_nativeKicks[k].size(), g_vuKicks[k].size());
                while (firstByte < n && g_nativeKicks[k][firstByte] == g_vuKicks[k][firstByte])
                    ++firstByte;
            }
        }
        size_t memDiff = 0, firstMem = 0;
        if (c.vuData && kThreads <= 1)
            for (size_t i = 0; i < 0x4000; ++i)
                if (g_scratch[i] != c.vuData[i] && memDiff++ == 0)
                    firstMem = i;
        if (!same || memDiff)
        {
            // SA_WATER_DUMP=<dir>: the first differing batches (kicks of both, data memory after both)
            static const char *dumpDir = sa_env::rawValue("SA_WATER_DUMP");
            if (dumpDir && *dumpDir && g_mismatches < 8)
            {
                char path[512];
                std::snprintf(path, sizeof(path), "%s/water_%llu.bin", dumpDir, (unsigned long long)g_verified);
                if (FILE *f = std::fopen(path, "wb"))
                {
                    sa::hleuntimed::writeVerifyDump(f, g_nativeKicks, g_vuKicks, g_scratch.data(), c.vuData, g_input.data(), g_startPc,
                                                    g_stateBefore.s);
                    std::fclose(f);
                }
            }
            ++g_mismatches;
            if (g_mismatches <= 20)
                std::fprintf(stderr, "[sa-water] verify #%llu: kicks native %zu / VU1 %zu%s (kick %zu byte %zu), data bytes differing %zu (first 0x%zx)\n",
                             (unsigned long long)g_verified, g_nativeKicks.size(), g_vuKicks.size(), same ? " same" : " DIFFER",
                             firstKick, firstByte, memDiff, firstMem);
        }
        if ((g_verified & 1023u) == 0u)
            std::fprintf(stderr, "[sa-water] verify: %llu batches, %llu differed\n", (unsigned long long)g_verified,
                         (unsigned long long)g_mismatches);
    }
}
