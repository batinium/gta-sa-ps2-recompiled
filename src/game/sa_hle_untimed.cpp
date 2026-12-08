// [sa] Untimed VU1 programs (docs/PERFORMANCE.md "Untimed VU1 programs"). The programs listed with "@untimed" in
// game/sa/vu1_uploads.txt (tools/vu1_recomp.py) are run here as one C++ function each, on the VU1's data memory, instead
// of on the emulated VU1: the same arithmetic as the compiled VU1 code, without the cycle-by-cycle bookkeeping, the GS
// packets sent as the XGKICKs would send them. Same method as the water (sa_hle_water.cpp), for:
//   sa_bld_a / sa_bld_b  CCustomBuildingPipeline (interior buildings; the casino's and Caligula's clip loops ran ~1 M VU1
//                        pairs a frame)
//   sa_unk               the 0x03e0f3f9 program (part of CJ, casino staff; random unit R)
//   sa_part              particle quads (rain, smoke, fire, sparks)
//   sa_ce54 / sa_da89 / sa_dd4c / sa_d806   vehicle / env-map / ped / world programs, for the batches their native paths
//                        decline (night lights, rarely used modes) - the native paths run first and are unchanged.
//   sa_im2d / sa_text / sa_matfx / sa_post / sa_lit / sa_unlit   HUD sprites (0xa2f3), text and sky (0xcb88), UV-animated
//                        world (0xe52a), post effects (0xedce), stock PS2All lit / unlit (0x1173 / 0x0cf8)
// A resident program's registers live in g_u between its set-up batch (MSCAL at 0x0000) and its continuations (MSCNT); a
// continuation without that set-up goes to the VU1.
//
// SA_UNTIMED=0: all off (the VU1 runs these as before). SA_UNTIMED_ONLY=name,name: only these. SA_UNTIMED_SKIP=name,...:
// all but these. SA_UNTIMED_VERIFY=1: both run, the VU1's result is used and the untimed GS packets / data memory are
// compared with it (differences on stderr; SA_UNTIMED_DUMP=<dir> keeps the first ones). SA_UNTIMED_STAT=1: every 5 s the
// batches, kicks and microseconds per program (in verify mode also the VU1's microseconds for the same batches).
#include "game/sa_hle_untimed.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "runtime/gs/gs_draw_source.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/ps2_vu1_tap.h"
#include "runtime/ps2_vu1_untimed.h"

#include <algorithm>
#include <atomic>
#include <cfenv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

extern void *g_saVu1StatePtr; // ps2_runtime.cpp: the VU1's registers

uint32_t g_vu1UntimedFlagLat = 4u, g_vu1UntimedQAdj = 0u;

namespace sa::hleuntimed
{
    namespace
    {
        const bool kTuned = [] {
            if (sa_env::isSet("SA_UNTIMED_FLAG_LAT"))
                g_vu1UntimedFlagLat = static_cast<uint32_t>(sa_env::intOr("SA_UNTIMED_FLAG_LAT", 0));
            if (sa_env::isSet("SA_UNTIMED_Q_ADJ"))
                g_vu1UntimedQAdj = static_cast<uint32_t>(sa_env::intOr("SA_UNTIMED_Q_ADJ", 0));
            return true;
        }();

        const bool kEnabledEnv = sa_env::flag("SA_UNTIMED", true);
        std::atomic<int> g_override{-1}; // `untimed 0|1` (A/B in one run)
        inline bool kEnabledNow() { const int o = g_override.load(std::memory_order_relaxed); return o < 0 ? kEnabledEnv : o != 0; }
        const bool kVerify = sa_env::flag("SA_UNTIMED_VERIFY", false);
        const bool kStat = sa_env::flag("SA_UNTIMED_STAT", false);

        struct Entry
        {
            const char *name;
            uint32_t tag; // what the VU1 path tags the draws with (ps2_runtime.cpp)
            const Vu1UntimedProgram *prog = nullptr;
            bool enabled = true;
            bool broken = false; // stopped on something it cannot run: VU1 from now on
            bool resident = false;
            uint64_t codeGen = ~0ull;
            // stats
            uint64_t batches = 0, kicks = 0, ns = 0, vuNs = 0, declined = 0;
            uint64_t verified = 0, differed = 0; // verify mode, running totals
        };
        Entry g_entries[] = {
            {"sa_bld_a", 0xd59bu}, {"sa_bld_b", 0xd59bu}, {"sa_unk", 0x0000u}, {"sa_part", 0xcb2du},
            {"sa_ce54", 0xce54u},  {"sa_da89", 0xda89u},  {"sa_dd4c", 0xdd4cu}, {"sa_d806", 0xd806u},
            {"sa_im2d", 0xa2f3u},  {"sa_text", 0xcb88u},  {"sa_matfx", 0xe52au}, {"sa_post", 0xedceu},
            {"sa_lit", 0x1173u},   {"sa_unlit", 0x0cf8u},   {"sa_part2", 0xcb2du}, {"sa_part3", 0xcb2du}, {"sa_part4", 0xcb2du},
            // building-pass images of w00b0 40000010 (vu1_uploads.txt, @untimed_segs); tag 0 as the VU1 path gives an unknown program
            {"sa_cas_02f759bd", 0x0000u}, {"sa_cas_072cc301", 0x0000u}, {"sa_cas_5a60fd9a", 0x0000u}, {"sa_cas_845cd30c",
            0x0000u}, {"sa_cas_8a5de5e9", 0x0000u}, {"sa_cas_06e36893", 0x0000u}, {"sa_cas_e6e4f25d", 0x0000u},
            {"sa_cas_f6be1bca", 0x0000u}, {"sa_cas_39d8b6fb", 0x0000u}, {"sa_cas_a8f36afd", 0x0000u}, {"sa_cas_b0247d61",
            0x0000u}, {"sa_cas_c81555f2", 0x0000u},
            {"sa_cas_5a15900a", 0x0000u}, // w00b0 100c05f8 / w1038 520857e2 (stock lit / unlit pieces; night, sandstorm)
        };
        constexpr size_t kEntries = sizeof(g_entries) / sizeof(g_entries[0]);
        constexpr uint64_t kMaxPairs = 50'000'000u;

        std::atomic<const char *> g_dropName{nullptr}; // `untimed drop NAME`: the program's kicks are not sent
        const char *g_traceName = nullptr; // SA_UNTIMED_TRACE
        const char *g_curName = nullptr;
        uint32_t g_curItop = 0, g_curStart = 0;

        void init()
        {
            static bool done = false;
            if (done)
                return;
            done = true;
            g_traceName = sa_env::nonEmpty("SA_UNTIMED_TRACE");
            const bool only = sa_env::isNonEmpty("SA_UNTIMED_ONLY");
            for (Entry &e : g_entries)
            {
                e.prog = vu1FindUntimed(e.name);
                e.enabled = (!only || sa_env::inList("SA_UNTIMED_ONLY", e.name)) && !sa_env::inList("SA_UNTIMED_SKIP", e.name);
                if (kEnabledEnv && e.enabled && !e.prog)
                    std::fprintf(stderr, "[sa-untimed] the generated VU1 code has no untimed program %s (recompile): the VU1 runs it\n", e.name);
            }
        }

        Vu1UntimedState g_u;

        // verify mode
        std::vector<uint8_t> g_scratch, g_input;
        Vu1UntimedState g_stateBefore;
        uint32_t g_startPc = 0;
        std::vector<std::vector<uint8_t>> g_nativeKicks, g_vuKicks;
        bool g_verifyPending = false;
        Entry *g_verifyEntry = nullptr;
        std::chrono::steady_clock::time_point g_vuStart;
        uint64_t g_verified = 0, g_mismatches = 0;

        int g_callerRounding = FE_TONEAREST;
        uint32_t g_tag = 0;
        uint64_t g_kickCount = 0;
        // SA_UNTIMED_TRACE=<program name>: one line per kick of that program, the first 400 of a run (GIF tag, vertex count, screen
        // box of the XYZ2/XYZF2 words, TEX0 TBP); finding what a heavy batch draws (docs/PERFORMANCE.md "Untimed VU1 programs")
        struct TraceAcc
        {
            uint32_t kicks = 0, verts = 0, tbp = ~0u, prim = 0, firstBytes = 0, imageQw = 0, tags[4] = {0, 0, 0, 0};
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        } g_acc;
        void traceKick(const uint8_t *packet, uint32_t bytes)
        {
            ++g_acc.kicks;
            if (g_acc.kicks == 1)
            {
                g_acc.firstBytes = bytes;
                static int dumps = 0;
                if (dumps < 3 && bytes >= 64)
                {
                    ++dumps;
                    std::fprintf(stderr, "[sa-untimed-trace] first kick head:");
                    for (uint32_t i = 0; i < 64; ++i)
                        std::fprintf(stderr, "%s%02x", i % 16 ? "" : " ", packet[i]);
                    std::fprintf(stderr, "\n");
                }
            }
            uint32_t off = 0;
            while (off + 16 <= bytes) // a kick may hold several GIF tags
            {
                uint64_t t0, t1;
                std::memcpy(&t0, packet + off, 8);
                std::memcpy(&t1, packet + off + 8, 8);
                const uint32_t nloop = t0 & 0x7FFF, flg = (t0 >> 58) & 3, nreg = (t0 >> 60) ? static_cast<uint32_t>(t0 >> 60) : 16u;
                if ((t0 >> 46) & 1)
                    g_acc.prim = static_cast<uint32_t>((t0 >> 47) & 0x7FF);
                ++g_acc.tags[flg];
                off += 16;
                uint32_t qw = flg == 0 ? nloop * nreg : flg == 1 ? (nloop * nreg + 1) / 2 : nloop;
                if (flg == 3 || off + qw * 16 > bytes)
                    break;
                if (flg == 0)
                {
                    for (uint32_t i = 0; i < nloop; ++i)
                        for (uint32_t r = 0; r < nreg; ++r)
                        {
                            const uint32_t reg = (t1 >> (r * 4)) & 0xF;
                            const uint8_t *q = packet + off + (i * nreg + r) * 16;
                            if (reg == 4 || reg == 5)
                            {
                                uint32_t w0, w1;
                                std::memcpy(&w0, q, 4);
                                std::memcpy(&w1, q + 4, 4);
                                const float x = ((w0 & 0xFFFF) / 16.0f) - 2048.0f, y = ((w1 & 0xFFFF) / 16.0f) - 2048.0f;
                                ++g_acc.verts;
                                g_acc.x0 = std::min(g_acc.x0, x), g_acc.x1 = std::max(g_acc.x1, x);
                                g_acc.y0 = std::min(g_acc.y0, y), g_acc.y1 = std::max(g_acc.y1, y);
                            }
                            else if (reg == 0xE && (q[8] == 6 || q[8] == 7) && g_acc.tbp == ~0u)
                            {
                                uint64_t v;
                                std::memcpy(&v, q, 8);
                                g_acc.tbp = static_cast<uint32_t>(v & 0x3FFF);
                            }
                        }
                }
                else if (flg == 2)
                    g_acc.imageQw += nloop;
                off += qw * 16;
            }
        }
        void traceEnd()
        {
            static int lines = 0;
            if (g_acc.kicks >= 12 && lines < 300)
            {
                ++lines;
                std::fprintf(stderr, "[sa-untimed-trace] %s start 0x%04x itop %u: %u kicks, tags packed/reglist/image %u/%u/%u, %u vertices, image %u qw, first kick %u bytes prim 0x%x tbp %d box %.0f,%.0f..%.0f,%.0f\n",
                             g_curName, g_curStart, g_curItop, g_acc.kicks, g_acc.tags[0], g_acc.tags[1], g_acc.tags[2], g_acc.verts, g_acc.imageQw, g_acc.firstBytes, g_acc.prim,
                             g_acc.tbp == ~0u ? -1 : static_cast<int>(g_acc.tbp), g_acc.x0, g_acc.y0, g_acc.x1, g_acc.y1);
            }
            g_acc = TraceAcc();
        }
        void sendKick(void *, const uint8_t *packet, uint32_t bytes)
        {
            GS *gs = ps2hle::gs();
            if (!gs)
                return;
            if (g_traceName && g_curName && std::strcmp(g_traceName, g_curName) == 0)
                traceKick(packet, bytes);
            if (const char *d = g_dropName.load(std::memory_order_relaxed); d && g_curName && std::strcmp(d, g_curName) == 0)
                return;
            ++g_kickCount;
            std::fesetround(g_callerRounding); // the GS front end runs in the caller's rounding (as finishXgkick does)
            gsSetPath1Producer(g_tag, false);
            gsSetCurrentGifPath(1u);
            gs->processGIFPacket(packet, bytes);
            gsSetCurrentGifPath(3u);
            std::fesetround(FE_TOWARDZERO);
        }
        void captureKick(void *, const uint8_t *packet, uint32_t bytes)
        {
            g_nativeKicks.emplace_back(packet, packet + bytes);
        }


        // Equal as far as the GS reads them: PACKED registers compare the bits the GS uses (the unused lanes of a qword are
        // stale data memory: ST's w, RGBAQ's upper bytes, XYZ's w but for the ADC bit ...); other formats byte for byte.
        void packedMasks(uint32_t desc, uint32_t m[4])
        {
            m[0] = m[1] = m[2] = m[3] = 0xFFFFFFFFu;
            switch (desc)
            {
            case 0x0: m[0] = 0x7FFu; m[1] = m[2] = m[3] = 0u; break;                       // PRIM
            case 0x1: m[0] = m[1] = m[2] = m[3] = 0xFFu; break;                            // RGBAQ
            case 0x2: m[3] = 0u; break;                                                    // ST
            case 0x3: m[0] = m[1] = 0x3FFFu; m[2] = m[3] = 0u; break;                      // UV
            case 0x4: case 0xD: m[0] = m[1] = 0xFFFFu; m[2] = 0x0FFFFFF0u; m[3] = 0x8FF0u; break; // XYZF2 / XYZF3
            case 0x5: case 0xC: m[0] = m[1] = 0xFFFFu; m[3] = 0x8000u; break;              // XYZ2 / XYZ3
            case 0xA: m[0] = m[1] = m[2] = 0u; m[3] = 0x0FF0u; break;                      // FOG
            case 0xF: m[0] = m[1] = m[2] = m[3] = 0u; break;                               // NOP
            default: break;
            }
        }
        bool packetsEqual(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, size_t &firstByte)
        {
            firstByte = 0;
            if (a.size() != b.size())
            {
                firstByte = std::min(a.size(), b.size());
                return false;
            }
            size_t pos = 0;
            while (pos + 16 <= a.size())
            {
                if (std::memcmp(&a[pos], &b[pos], 16) != 0)
                {
                    firstByte = pos;
                    return false; // the GIF tag itself
                }
                uint64_t lo, hi;
                std::memcpy(&lo, &a[pos], 8);
                std::memcpy(&hi, &a[pos + 8], 8);
                pos += 16;
                const uint32_t nloop = static_cast<uint32_t>(lo & 0x7FFFu), flg = static_cast<uint32_t>((lo >> 58) & 3u);
                uint32_t nreg = static_cast<uint32_t>((lo >> 60) & 0xFu);
                if (nreg == 0)
                    nreg = 16;
                const size_t qwords = flg == 0 ? size_t(nloop) * nreg : flg == 1 ? (size_t(nloop) * nreg + 1) / 2 : nloop;
                for (size_t q = 0; q < qwords && pos + 16 <= a.size(); ++q, pos += 16)
                {
                    uint32_t m[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
                    if (flg == 0)
                        packedMasks(static_cast<uint32_t>((hi >> (4 * (q % nreg))) & 0xFu), m);
                    uint32_t x[4], y[4];
                    std::memcpy(x, &a[pos], 16);
                    std::memcpy(y, &b[pos], 16);
                    for (int w = 0; w < 4; ++w)
                        if ((x[w] ^ y[w]) & m[w])
                        {
                            firstByte = pos + size_t(w) * 4;
                            return false;
                        }
                }
            }
            return true;
        }

        Entry *residentEntry(const ps2hle::MscalContext &c)
        {
            for (Entry &e : g_entries)
            {
                if (!e.prog || !e.enabled || e.broken)
                    continue;
                if (c.codeGeneration != e.codeGen)
                {
                    e.codeGen = c.codeGeneration;
                    e.resident = c.vuCode && std::memcmp(c.vuCode + e.prog->vuAddress, e.prog->code, e.prog->bytes) == 0;
                }
                if (e.resident)
                    return &e;
            }
            return nullptr;
        }

        // the program runs long after the previous one ended: whatever was still in flight has landed
        void settle()
        {
            g_u.t += 1000u;
            Vu1Untimed::commitQ(g_u);
            Vu1Untimed::commitP(g_u);
            Vu1Untimed::commitFlags(g_u);
        }

        // SA_UNTIMED_STAT=1: the programs the VU1 still runs - by the words at VU 0x00b0 / 0x1038 (the draw tag's signature)
        uint64_t g_whyGen = ~0ull, g_whyHash = 0;
        bool g_whyNew = false;
        std::map<std::pair<uint64_t, uint32_t>, std::pair<uint64_t, uint64_t>> g_vu1Left; // (signature, hash of the code image) -> batches, vertices (itop)

        void report()
        {
            static auto last = std::chrono::steady_clock::now();
            const auto now = std::chrono::steady_clock::now();
            if (now - last < std::chrono::seconds(5))
                return;
            last = now;
            for (Entry &e : g_entries)
            {
                if (e.batches + e.declined == 0)
                    continue;
                std::fprintf(stderr, "[sa-untimed] %-8s batches %llu declined %llu kicks %llu untimed %.1f ms%s", e.name,
                             (unsigned long long)e.batches, (unsigned long long)e.declined, (unsigned long long)e.kicks, e.ns / 1e6,
                             kVerify ? "" : "\n");
                if (kVerify)
                    std::fprintf(stderr, " | VU1 %.1f ms (%.2fx)\n", e.vuNs / 1e6, e.ns ? double(e.vuNs) / double(e.ns) : 0.0);
                e.batches = e.declined = e.kicks = e.ns = e.vuNs = 0;
            }
            for (const auto &kv : g_vu1Left)
                std::fprintf(stderr, "[sa-untimed] VU1 still runs w00b0 %08x w1038 %08x image %08x: %llu batches, %llu vertices\n",
                             static_cast<uint32_t>(kv.first.first >> 32), static_cast<uint32_t>(kv.first.first), kv.first.second,
                             (unsigned long long)kv.second.first, (unsigned long long)kv.second.second);
            g_vu1Left.clear();
        }
    }

    void setDrop(const char *name)
    {
        init();
        for (Entry &e : g_entries)
            if (name && std::strcmp(name, e.name) == 0)
            {
                g_dropName.store(e.name);
                return;
            }
        g_dropName.store(nullptr);
    }

    void setEnabled(int on) { g_override.store(on, std::memory_order_relaxed); }
    int enabled() { return kEnabledNow() ? 1 : 0; }

    bool beforeMscal(const ps2hle::MscalContext &c)
    {
        if (!kEnabledNow() || !c.vuData)
            return false;
        init();
        Entry *e = residentEntry(c);
        if (!e)
        {
            if (kStat && c.vuCode)
            {
                uint32_t w00b0, w1038;
                std::memcpy(&w00b0, c.vuCode + 0x00b0, 4);
                std::memcpy(&w1038, c.vuCode + 0x1038, 4);
                // [sa] programs built from small uploads come in several variants of one signature: told apart by a hash of the image
                static std::set<uint64_t> s_whySeen;
                if (c.codeGeneration != g_whyGen)
                {
                    g_whyGen = c.codeGeneration;
                    uint64_t h = 1469598103934665603ull;
                    for (uint32_t i = 0; i < 0x4000; ++i)
                        h = (h ^ c.vuCode[i]) * 1099511628211ull;
                    g_whyNew = sa_env::flag("SA_UNTIMED_WHY", false) && s_whySeen.insert(h).second; // one report per distinct image
                    g_whyHash = h;
                }
                auto &l = g_vu1Left[{(uint64_t(w00b0) << 32) | w1038, static_cast<uint32_t>(g_whyHash)}];
                if (g_whyNew)
                {
                    g_whyNew = false;
                    if (const char *dir = sa_env::nonEmpty("SA_UNTIMED_DUMP")) // and the code memory itself (tools/vudis.py)
                    {
                        char path[512];
                        std::snprintf(path, sizeof(path), "%s/left_%08x_%08x_%08x_code.bin", dir, w00b0, w1038, static_cast<uint32_t>(g_whyHash));
                        if (FILE *f = std::fopen(path, "wb")) { std::fwrite(c.vuCode, 1, 0x4000, f); std::fclose(f); }
                    }
                    for (const Entry &x : g_entries)
                    {
                        if (!x.prog)
                            continue;
                        const uint8_t *want = reinterpret_cast<const uint8_t *>(x.prog->code);
                        uint32_t at = 0;
                        while (at < x.prog->bytes && c.vuCode[x.prog->vuAddress + at] == want[at])
                            ++at;
                        if (at < x.prog->bytes && at >= 0xb4)
                            std::fprintf(stderr, "[sa-untimed] signature %08x/%08x: %s differs first at VU 0x%04x (of 0x%x)%s\n", w00b0, w1038, x.name,
                                         x.prog->vuAddress + at, x.prog->bytes, x.enabled && !x.broken ? "" : " (off / stopped)");
                    }
                }
                ++l.first;
                l.second += c.itop;
                if (!kVerify)
                    report();
            }
            return false;
        }
        // The registers are the VU1's: a batch starts from them (what an earlier program left is what this one reads where
        // it does not set a register itself) and leaves its result there again, so a batch the VU1 runs next - a declined
        // continuation, another program - finds the state it would have had; no register state is kept here.
        VU1State *const vs = static_cast<VU1State *>(g_saVu1StatePtr);
        if (!vs)
            return false;
        const uint32_t startPc = c.isMscnt ? static_cast<uint32_t>(vs->pc) : c.startPc;
        static bool s_announced[kEntries] = {};
        const size_t idx = static_cast<size_t>(e - g_entries);
        if (!s_announced[idx])
        {
            s_announced[idx] = true;
            std::fprintf(stderr, "[sa-untimed] program %s runs untimed%s (SA_UNTIMED=0: VU1)\n", e->name, kVerify ? ", verifying against the VU1" : "");
        }
        const VU1State vuBefore = *vs;
        g_u.s = vuBefore;
        g_u.qPending = false; // nothing in flight: the VU1's last program is long over
        g_u.fqCount = g_u.fqHead = 0;
        g_u.pq[0].valid = g_u.pq[1].valid = false;
        g_u.workingClip = vuBefore.clip & 0xFFFFFFu;
        g_u.efuFree = g_u.kickEnd = 0;
        g_u.t += 1000u;
        g_u.s.top = c.top;
        g_u.s.itop = c.itop;
        g_u.error = false;
        g_tag = e->tag;
        g_curName = e->name, g_curItop = c.itop, g_curStart = startPc;
        g_acc = TraceAcc();
        const auto t0 = kStat ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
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
        const uint64_t kicks0 = g_kickCount;
        std::fesetround(FE_TOWARDZERO); // the VU's rounding, as VU1Interpreter::runLoop sets it
        const Vu1UntimedResult r = e->prog->fn(g_u, startPc, kMaxPairs);
        std::fesetround(g_callerRounding);
        if (g_traceName && std::strcmp(g_traceName, e->name) == 0)
            traceEnd();
        if (kStat)
        {
            e->ns += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
            ++e->batches;
            e->kicks += kVerify ? g_nativeKicks.size() : g_kickCount - kicks0;
            if (!kVerify)
                report();
        }
        if (r != Vu1UntimedResult::Ended)
        {
            std::fprintf(stderr, "[sa-untimed] %s stopped at VU 0x%04x (start 0x%04x): VU1 from now on\n", e->name, g_u.errorPc, startPc);
            e->broken = true;
            if (kVerify)
                return false;
            return true; // its packets went out already: the VU1 cannot redo the batch
        }
        if (!kVerify)
        {
            settle(); // what is still in flight lands (Q, P, flags) before the registers go back
            *vs = g_u.s; // the VU1's own bookkeeping stays
            vs->cycles = vuBefore.cycles;
            vs->ebit = vuBefore.ebit;
            vs->haltAfterDelaySlot = vuBefore.haltAfterDelaySlot;
            vs->branchPending = vuBefore.branchPending;
            vs->branchTarget = vuBefore.branchTarget;
            vs->branchDelay = vuBefore.branchDelay;
            vs->dBitEnabled = vuBefore.dBitEnabled;
            vs->tBitEnabled = vuBefore.tBitEnabled;
            vs->stoppedByD = vuBefore.stoppedByD;
            vs->stoppedByT = vuBefore.stoppedByT;
            return true;
        }
        g_vuKicks.clear();
        ps2vu1tap::g_kicks = &g_vuKicks;
        g_verifyPending = true;
        g_verifyEntry = e;
        g_vuStart = std::chrono::steady_clock::now();
        return false;
    }

    void afterMscal(const ps2hle::MscalContext &c)
    {
        if (!g_verifyPending)
            return;
        g_verifyPending = false;
        ps2vu1tap::g_kicks = nullptr;
        ++g_verified;
        Entry *e = g_verifyEntry;
        if (e)
            ++e->verified;
        if (kStat && e)
            e->vuNs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - g_vuStart).count());
        bool same = g_nativeKicks.size() == g_vuKicks.size();
        size_t firstKick = 0, firstByte = 0;
        for (size_t k = 0; same && k < g_vuKicks.size(); ++k)
        {
            if (!packetsEqual(g_nativeKicks[k], g_vuKicks[k], firstByte))
            {
                same = false;
                firstKick = k;
            }
        }
        size_t memDiff = 0, firstMem = 0;
        if (c.vuData)
            for (size_t i = 0; i < 0x4000; ++i)
                if (g_scratch[i] != c.vuData[i] && memDiff++ == 0)
                    firstMem = i;
        if (!same)
        {
            static const char *dumpDir = sa_env::rawValue("SA_UNTIMED_DUMP");
            if (dumpDir && *dumpDir && g_mismatches < 8)
            {
                char path[512];
                std::snprintf(path, sizeof(path), "%s/untimed_%s_%llu.bin", dumpDir, e ? e->name : "x", (unsigned long long)g_verified);
                if (FILE *f = std::fopen(path, "wb"))
                {
                    writeVerifyDump(f, g_nativeKicks, g_vuKicks, g_scratch.data(), c.vuData, g_input.data(), g_startPc, g_stateBefore.s);
                    std::fclose(f);
                }
            }
            ++g_mismatches;
            if (e)
                ++e->differed;
            if (g_mismatches <= 30)
                std::fprintf(stderr, "[sa-untimed] verify #%llu %s start 0x%04x: kicks untimed %zu / VU1 %zu%s (kick %zu byte %zu), data bytes differing %zu (first 0x%zx)\n",
                             (unsigned long long)g_verified, e ? e->name : "?", g_startPc, g_nativeKicks.size(), g_vuKicks.size(),
                             same ? " same" : " DIFFER", firstKick, firstByte, memDiff, firstMem);
        }
        if ((g_verified & 4095u) == 0u)
        {
            std::fprintf(stderr, "[sa-untimed] verify: %llu batches, %llu differed;", (unsigned long long)g_verified, (unsigned long long)g_mismatches);
            for (const Entry &x : g_entries)
                if (x.verified)
                    std::fprintf(stderr, " %s %llu/%llu", x.name, (unsigned long long)x.differed, (unsigned long long)x.verified);
            std::fprintf(stderr, "\n");
        }
        if (kStat)
            report();
    }

    void writeVerifyDump(std::FILE *f, const std::vector<std::vector<uint8_t>> &nativeKicks, const std::vector<std::vector<uint8_t>> &vuKicks,
                         const uint8_t *scratch, const uint8_t *vuData, const uint8_t *input, const uint32_t &startPc, const VU1State &before)
    {
        auto put = [f](const std::vector<std::vector<uint8_t>> &kicks) {
            const uint32_t n = static_cast<uint32_t>(kicks.size());
            std::fwrite(&n, 4, 1, f);
            for (const auto &k : kicks)
            {
                const uint32_t b = static_cast<uint32_t>(k.size());
                std::fwrite(&b, 4, 1, f);
                std::fwrite(k.data(), 1, k.size(), f);
            }
        };
        put(nativeKicks);
        put(vuKicks);
        std::fwrite(scratch, 1, 0x4000, f);
        std::fwrite(vuData, 1, 0x4000, f);
        std::fwrite(input, 1, 0x4000, f);
        std::fwrite(&startPc, 4, 1, f);
        std::fwrite(&before, sizeof(VU1State), 1, f);
    }
}
