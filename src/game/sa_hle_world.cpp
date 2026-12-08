// [sa] Native building renderer for CCustomBuildingDNPipeline (0xd806)
#include "game/sa_hle_world.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_hle_vehicles.h"
#include "game/sa_vu1_window.h" // [sa] the VU1 setup fold + VcsWorld constants (shared with sa_hle_vehicles / sa_moddraw)
#include "game/sa_hle_water.h"
#include "game/sa_hle_untimed.h"
#include "game/sa_moddraw.h"

#include "runtime/gs/gs_backend.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/ps2_hle_survey.h"
#include "runtime/ps2_vu1_untimed.h"
#include "runtime/gs/gs_hw.h"

#include <atomic>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace sa::hleworld
{
    namespace
    {
        bool is0xd806(const ps2hle::MscalContext &c)
        {
            if (!c.vuCode)
                return false;
            uint32_t w1038 = 0, w00b0 = 0;
            std::memcpy(&w1038, c.vuCode + 0x1038u, sizeof(w1038));
            if (w1038 != vu1win::kCode1038BuildingDN)
                return false;
            std::memcpy(&w00b0, c.vuCode + 0x00b0u, sizeof(w00b0));
            if (vu1win::helperProgram(w00b0))
                return false;
            return true;
        }

        // [sa] SA_BLD_NATIVE: the CCustomBuildingPipeline program sa_bld_a (0xd59b, w00b0 40000010) as a d806 sibling. Its set-up, back-face
        // pass and loops are d806's (the code after the in-place pass is d806's shifted by 0x180); only the in-place pass differs: the
        // colour is the raw byte, min(d975.xyz * d1020.x + col * d1019, 255), i.e. d806's blend with both factors 0. 0 = untimed C++
        bool bldNativeEnabled()
        {
            static const bool e = sa_env::defaultOn("SA_BLD_NATIVE");
            return e;
        }

        // tests: SA_BLD_NATIVE_TOGGLE=<file>: while the file exists sa_bld_a goes to the untimed C++ (checked at a mesh start only)
        bool bldToggledOff(bool isMscnt)
        {
            static const char *toggle = sa_env::rawValue("SA_BLD_NATIVE_TOGGLE");
            static bool s_off = false;
            static uint32_t s_n = 0;
            if (!toggle || !toggle[0])
                return false;
            if (!isMscnt && (++s_n & 63u) == 0u)
            {
                FILE *f = std::fopen(toggle, "rb");
                s_off = f != nullptr;
                if (f)
                    std::fclose(f);
            }
            return s_off;
        }

        // sa_bld_a: the generated code's own copy of the program is what VU1 code memory holds
        bool isBldA(const ps2hle::MscalContext &c)
        {
            static const Vu1UntimedProgram *prog = vu1FindUntimed("sa_bld_a");
            return prog && c.vuCode && std::memcmp(c.vuCode + prog->vuAddress, prog->code, prog->bytes) == 0;
        }


        // sa_bld_b: the generated code's own copy of the program is what VU1 code memory holds
        bool isBldB(const ps2hle::MscalContext &c)
        {
            static const Vu1UntimedProgram *prog = vu1FindUntimed("sa_bld_b");
            return prog && c.vuCode && std::memcmp(c.vuCode + prog->vuAddress, prog->code, prog->bytes) == 0;
        }

        // [sa] SA_BLDB_NATIVE (default on, 0 = untimed C++): sa_bld_b, the lit interior pipeline (0xd59b, w00b0 100c059e), on the CPU light pass +
        // the transient world draw. Decoded from the microcode (internal notes): 4-qword vertices (position, uv as floats, colour as ints 0..255,
        // normal as ints / 128); the light block at d976 (3x3 rotation + translation, d980.w = the first light's type word): type 2 ambient
        // (1 qword, colour * d1020.x), 1 directional (2 qwords, colour * d1020.z * max(n . -L, 0)), 0x80 positional (2: P, radius), 0x81 spot (3:
        // + axis and cut-off, a hard cone), 0x82 spot (3, soft cone); any other word ends the list; then colour = min(accum, 255) * d1019 and the
        // output loops (cull on the screen-space winding, fog, clip) that d806 shares. Declined (untimed C++ runs): mode&4, other clip loops,
        // d1023.z != 0, morph (d1020.w != 0), colours > 255. SA_BLDB_VERIFY=1: the untimed C++ runs and its per-vertex colours are compared.
        bool bldBEnabled()
        {
            static const bool e = sa_env::defaultOn("SA_BLDB_NATIVE");
            return e;
        }
        // tests: SA_BLDB_NATIVE_TOGGLE=<file>: while the file exists sa_bld_b goes to the untimed C++ (checked at a mesh start only)
        bool bldBToggledOff(bool isMscnt)
        {
            static const char *toggle = sa_env::rawValue("SA_BLDB_NATIVE_TOGGLE");
            static bool s_off = false;
            static uint32_t s_n = 0;
            if (!toggle || !toggle[0])
                return false;
            if (!isMscnt && (++s_n & 63u) == 0u)
            {
                FILE *f = std::fopen(toggle, "rb");
                s_off = f != nullptr;
                if (f)
                    std::fclose(f);
            }
            return s_off;
        }

        // [sa] SA_BLDB_LOG=1: what the sa_bld_b batches look like (first ones in full, then a histogram)
        void bldBLog(const ps2hle::MscalContext &c)
        {
            static int s_n = 0;
            static uint64_t s_hist[16][4] = {};
            const uint32_t *d = reinterpret_cast<const uint32_t *>(c.vuData);
            const float *f = reinterpret_cast<const float *>(c.vuData);
            ++s_n;
            s_hist[d[1023 * 4] & 15][c.isMscnt ? 1 : 0] += 1;
            if (s_n <= 6 || (s_n % 3000) == 0)
            {
                std::fprintf(stderr, "[sa-bldb] #%d mscnt=%d startPc=%03x top=%u itop=%u d1023=%x,%x,%x,%x d1018=%08x %08x %08x %08x\n", s_n, c.isMscnt, c.startPc, c.top, c.itop,
                             d[1023 * 4], d[1023 * 4 + 1], d[1023 * 4 + 2], d[1023 * 4 + 3], d[1018 * 4], d[1018 * 4 + 1], d[1018 * 4 + 2], d[1018 * 4 + 3]);
                std::fprintf(stderr, "[sa-bldb]   d1019=%g %g %g %g d1020=%g %g %g %g\n", f[1019 * 4], f[1019 * 4 + 1], f[1019 * 4 + 2], f[1019 * 4 + 3], f[1020 * 4],
                             f[1020 * 4 + 1], f[1020 * 4 + 2], f[1020 * 4 + 3]);
                for (int q = 976; q < 992; ++q)
                    std::fprintf(stderr, "[sa-bldb]   d%d: %08x %08x %08x %08x | %g %g %g %g\n", q, d[q * 4], d[q * 4 + 1], d[q * 4 + 2], d[q * 4 + 3], f[q * 4], f[q * 4 + 1],
                                 f[q * 4 + 2], f[q * 4 + 3]);
                const uint32_t top = c.top & 0x3FFu;
                for (uint32_t i = 0; i < 4; ++i)
                    for (uint32_t q = 0; q < 4; ++q)
                    {
                        const uint32_t a = ((top + i * 4 + q) & 0x3FFu) * 4;
                        std::fprintf(stderr, "[sa-bldb]   v%u q%u: %08x %08x %08x %08x | %g %g %g %g\n", i, q, d[a], d[a + 1], d[a + 2], d[a + 3], f[a], f[a + 1], f[a + 2], f[a + 3]);
                    }
                for (uint32_t k = 0; k < 6; ++k)
                {
                    const uint32_t a = ((top + 3 * c.itop + k) & 0x3FFu) * 4;
                    std::fprintf(stderr, "[sa-bldb]   at top+3*itop+%u: %08x %08x %08x %08x | %g %g %g %g\n", k, d[a], d[a + 1], d[a + 2], d[a + 3], f[a], f[a + 1], f[a + 2], f[a + 3]);
                }
                if (const char *dir = sa_env::nonEmpty("SA_BLDB_DUMP"); dir && s_n <= 3)
                {
                    char path[512];
                    std::snprintf(path, sizeof(path), "%s/bldb_%d_data.bin", dir, s_n);
                    if (FILE *fp = std::fopen(path, "wb")) { std::fwrite(c.vuData, 1, 16384, fp); std::fclose(fp); }
                }
            }
            if ((s_n % 3000) == 0)
            {
                std::fprintf(stderr, "[sa-bldb] modes (mode: mscal/mscnt):");
                for (int m = 0; m < 16; ++m)
                    if (s_hist[m][0] + s_hist[m][1])
                        std::fprintf(stderr, " %x: %llu/%llu", m, (unsigned long long)s_hist[m][0], (unsigned long long)s_hist[m][1]);
                std::fprintf(stderr, "\n");
            }
        }

        // [sa] SA_WORLD_MESH_HINT (default on, 0 = every batch sends its vertices, the renderer's LRU owns the meshes): the render worker
        // keeps the set of world meshes it has SENT and not released; for those the draw carries the meshKey and the constants only (no
        // 48 B per vertex copy into the GS stage queue). Safe by construction: the worker -> GS stage queue is one ordered FIFO, so a mesh
        // sent earlier (GSNativeDraw::worldResidency 1) exists when a later hint (2) is handled; the renderer never evicts a mesh sent
        // that way, only this set's owner releases one (oldest quarter past SA_WORLD_MESH_CAP, GS::releaseWorldMeshes in the same FIFO),
        // and a release only ever removes meshes the owner no longer hints. If the renderer ever lacks a hinted mesh (it counts that:
        // gsHwWorldHintMisses) the set is dropped and the next batches send their vertices again. Only the thread that first uses it
        // (the render worker) hints; any other thread sends vertices as before.
        bool worldHintEnabled()
        {
            static const bool e = sa_env::defaultOn("SA_WORLD_MESH_HINT");
            return e;
        }

        // tests: SA_WORLD_MESH_HINT_TOGGLE=<file>: while the file exists every batch sends its vertices (checked now and then)
        bool worldHintToggledOff()
        {
            static const char *toggle = sa_env::rawValue("SA_WORLD_MESH_HINT_TOGGLE");
            static bool s_off = false;
            static uint32_t s_n = 0;
            if (!toggle || !toggle[0])
                return false;
            if ((++s_n & 63u) == 0u)
            {
                FILE *f = std::fopen(toggle, "rb");
                s_off = f != nullptr;
                if (f)
                    std::fclose(f);
            }
            return s_off;
        }

        // [sa] SA_WORLD_BIGBATCH: positions are the first three words of each 48-byte vertex, in 1/128 units
        void reportBigBatch(uint64_t key, const uint32_t *raw, uint32_t vertexCount, double limit)
        {
            static std::mutex mu;
            static std::unordered_map<uint64_t, bool> seen;
            std::lock_guard<std::mutex> lock(mu);
            if (!seen.emplace(key, true).second)
                return;
            int32_t lo[3] = {}, hi[3] = {};
            for (uint32_t i = 0; i < vertexCount; ++i)
                for (int a = 0; a < 3; ++a)
                {
                    const int32_t v = static_cast<int32_t>(raw[size_t(i) * 12u + a]);
                    lo[a] = i ? std::min(lo[a], v) : v;
                    hi[a] = i ? std::max(hi[a], v) : v;
                }
            const double ext[3] = {(double(hi[0]) - lo[0]) / 128.0, (double(hi[1]) - lo[1]) / 128.0, (double(hi[2]) - lo[2]) / 128.0};
            if (std::max({ext[0], ext[1], ext[2]}) <= limit)
                return;
            std::fprintf(stderr, "[sa-world] big batch %016llx: %u vertices span %.0f %.0f %.0f; first positions %d %d %d | %d %d %d | %d %d %d\n",
                         static_cast<unsigned long long>(key), vertexCount, ext[0], ext[1], ext[2], int(raw[0]), int(raw[1]), int(raw[2]), int(raw[12]),
                         int(raw[13]), int(raw[14]), int(raw[24]), int(raw[25]), int(raw[26]));
        }

        // [sa] SA_WORLD_NORMALS (default on, 0 = as before): 4-quadword vertices (position, uv, day / night colours, normal)
        // that reach the day / night program. That program steps 3 quadwords a vertex, so it draws them as giant streaked
        // triangles across the sky (the Las Venturas Royale casino after a long session: the game does not upload the
        // casino's own program before these batches; why is not known). The first three quadwords are the day / night
        // format, so the batch is drawn from those. A 3-quadword batch cannot pass the test: its quadwords 3, 7, 11 are a
        // position, a uv and a colour, and the colour's w is not 0.
        bool hasNormalQword(const uint8_t *vuData, uint32_t top, uint32_t count)
        {
            if (count < 3u || count > 256u)
                return false;
            for (uint32_t i = 0; i < count; ++i)
            {
                int32_t n[4];
                std::memcpy(n, vuData + ((top + 4u * i + 3u) & 0x3FFu) * 16u, sizeof(n));
                if (n[3] != 0 || std::abs(n[0]) > 128 || std::abs(n[1]) > 128 || std::abs(n[2]) > 128)
                    return false;
                const int32_t len2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
                if (len2 < 118 * 118 || len2 > 136 * 136)
                    return false;
            }
            return true;
        }

        struct WorldMeshSent
        {
            std::thread::id owner;
            bool haveOwner = false;
            std::unordered_map<uint64_t, uint64_t> use; // meshKey -> last use (a batch counter)
            uint64_t tick = 0;
            uint64_t missesSeen = 0;
            size_t cap = 0;
            uint64_t hints = 0, fulls = 0, released = 0, resets = 0;
            bool stat = false;

            bool mine()
            {
                const std::thread::id me = std::this_thread::get_id();
                if (!haveOwner)
                {
                    owner = me;
                    haveOwner = true;
                    cap = size_t(sa_env::ulongOr("SA_WORLD_MESH_CAP", 11000u));
                    cap = std::max<size_t>(cap, 64u);
                    use.reserve(cap + cap / 2);
                    stat = sa_env::isSet("SA_WORLD_MESH_STAT");
                }
                return owner == me;
            }
            // the renderer lost a hinted mesh: forget everything (the next batches send their vertices)
            void checkMisses()
            {
                const uint64_t m = gsHwWorldHintMisses();
                if (m != missesSeen)
                {
                    missesSeen = m;
                    use.clear();
                    ++resets;
                }
            }
            void releaseOldest(GS *gs)
            {
                // past the cap: the oldest quarter goes (never one used in the last cap / 4 batches)
                std::vector<std::pair<uint64_t, uint64_t>> byAge(use.begin(), use.end());
                const size_t n = byAge.size() / 4;
                std::nth_element(byAge.begin(), byAge.begin() + n, byAge.end(), [](const auto &a, const auto &b) { return a.second < b.second; });
                std::vector<uint64_t> keys;
                keys.reserve(n);
                for (size_t i = 0; i < n; ++i)
                {
                    keys.push_back(byAge[i].first);
                    use.erase(byAge[i].first);
                }
                released += keys.size();
                gs->releaseWorldMeshes(keys.data(), keys.size());
            }
            void report()
            {
                if (stat && ((hints + fulls) % 50000u) == 0u)
                    std::fprintf(stderr, "[sa-meshhint] hints=%llu fulls=%llu resident=%zu released=%llu resets=%llu misses=%llu\n", (unsigned long long)hints,
                                 (unsigned long long)fulls, use.size(), (unsigned long long)released, (unsigned long long)resets, (unsigned long long)missesSeen);
            }
        };
        WorldMeshSent g_worldSent;

        bool nativeWorldEnabled()
        {
            static const bool enabled = sa_env::defaultOn("SA_NATIVE_WORLD"); // [sa] on by default; SA_NATIVE_WORLD=0 is the debug switch back
            return enabled;
        }

        struct alignas(16) NativeWorldVertex
        {
            float pos[3];
            float uv[3];
            uint32_t col;
            uint32_t pad;
        };
        static_assert(sizeof(NativeWorldVertex) == 32, "NativeWorldVertex must be 32 bytes");

        struct RawVertex
        {
            float x, y, z;
            float u, v;
            uint32_t col;
            int32_t adc;
        };

        inline NativeWorldVertex makeNativeVertex(const RawVertex &rv)
        {
            NativeWorldVertex nv;
            nv.pos[0] = rv.x;
            nv.pos[1] = rv.y;
            nv.pos[2] = rv.z;
            nv.uv[0] = rv.u;
            nv.uv[1] = rv.v;
            nv.uv[2] = 1.0f;
            nv.col = rv.col;
            nv.pad = 0;
            return nv;
        }

        enum Reason { R_NATIVE, R_OFF, R_NOTD806, R_STARTPC, R_EXTRA, R_BIGCOUNT, R_SETUP, R_EMPTY, R_SUBMIT, R_NODATA, R_MODE2, R_BADCOL };
        const char *kReason[] = {"NATIVE", "off", "not-d806", "startPc!=0", "extraTransform", "itop>256", "setup(itop=0)", "no-tris", "submit-fail", "nodata", "mode&2", "colour>255"};
        const int s_cullSign = sa_env::firstIs("SA_NATIVE_WORLD_CULL", '-') ? -1 : sa_env::off("SA_NATIVE_WORLD_CULL") ? 0 : 1; // debug: 1 cull as the VU (default), -1 inverted, 0 none

        const bool s_nativeClip = sa_env::defaultOn("SA_NATIVE_WORLD_CLIP"); // [sa] debug: 0 = mode&2 batches back to VU1

        bool gpuMeshEnabled()
        {
            static const bool e = sa_env::defaultOn("SA_WORLD_GPU_MESH"); // [sa] 0 = the transient vertex path
            return e;
        }

        // [sa] tests: SA_WORLD_GPU_MESH_TOGGLE=<file>: while the file exists the transient path draws (checked at a mesh start only)
        bool gpuMeshToggledOff(bool isMscnt)
        {
            static const char *toggle = sa_env::rawValue("SA_WORLD_GPU_MESH_TOGGLE");
            static bool s_off = false;
            static uint32_t s_n = 0;
            if (!toggle || !toggle[0])
                return false;
            if (!isMscnt && (++s_n & 255u) == 0u)
            {
                FILE *f = std::fopen(toggle, "rb");
                s_off = f != nullptr;
                if (f)
                    std::fclose(f);
            }
            return s_off;
        }

        // the PRIM value of the batch (VU data 1018: GIF tag, PRIM at bit 47)
        inline uint64_t d1018Prim(const ps2hle::MscalContext &c)
        {
            return vu1win::primOf(c.vuData);
        }

        bool nativeWorldLog()
        {
            static const bool e = sa_env::nonZero("SA_NATIVE_WORLD_LOG");
            return e;
        }

        // ------------------------------------------------------------------------------------------------------------------------
        // sa_bld_b (see the comment at bldBEnabled)
        enum BldBWhy { B_OK, B_MODE4, B_CLIP, B_CULLZ, B_SETUP, B_COUNT, B_BADCOL, B_MORPH, B_NODATA, B_EMPTY, B_SUBMIT, B_LOST, B_LIGHT, B_N };
        const char *kBldBWhy[B_N] = {"native", "mode&4", "clip variant", "d1023.z", "setup", "count", "colour>255", "morph", "nodata", "no-tris", "submit-fail", "mscnt-lost", "pos-light"};

        struct BldBBatch
        {
            uint32_t n = 0;
            std::vector<RawVertex> v;
            std::vector<float> colF; // 4 floats per vertex: the colour the output loop converts (FTOI0)
            uint32_t mode = 0;
            bool clipLoop = false, doFog = false;
        };

        // positional lights (0x80..0x82): decoded from the microcode but not seen in the scenes tried (mansion, 4 Dragons,
        // Caligula's), so unverified: a batch whose list has one goes to the untimed C++ unless SA_BLDB_POSLIGHT=1
        bool bldBPosLights()
        {
            static const bool e = sa_env::is1("SA_BLDB_POSLIGHT");
            return e;
        }

        // the number of vertices of a batch (d1018's GIF tag NLOOP is what the output loops send)
        inline uint32_t bldBCount(const ps2hle::MscalContext &c)
        {
            return c.itop;
        }

        // The light pass: colF = min(accumulated light, 255) * d1019. Reads the batch from the VU data memory, writes nothing there.
        int bldBCompute(const ps2hle::MscalContext &c, BldBBatch &b)
        {
            const uint32_t *d = reinterpret_cast<const uint32_t *>(c.vuData);
            const float *f = reinterpret_cast<const float *>(c.vuData);
            const uint32_t mode = d[1023 * 4];
            b.mode = mode;
            if (mode & 4u)
                return B_MODE4;
            b.clipLoop = (mode & 2u) != 0;
            if (b.clipLoop && (!s_nativeClip || (mode & 8u) == 0))
                return B_CLIP;
            if (d[1023 * 4 + 2] != 0)
                return B_CULLZ;
            b.doFog = b.clipLoop || (mode & 1u) != 0;
            const uint32_t n = bldBCount(c);
            if (n == 0)
                return B_SETUP;
            if (n > 255 || n * 4u + 32u > 1024u)
                return B_COUNT;
            const float t = f[1020 * 4 + 3];
            if (t != 0.0f)
                return B_MORPH;
            b.n = n;
            const uint32_t top = c.top & 0x3FFu;
            auto qaddr = [&](uint32_t i, uint32_t q) { return ((top + i * 4u + q) & 0x3FFu) * 4u; };
            b.v.resize(n);
            b.colF.resize(size_t(n) * 4u);
            static thread_local std::vector<float> nrm;
            nrm.resize(size_t(n) * 3u);
            for (uint32_t i = 0; i < n; ++i)
            {
                RawVertex &rv = b.v[i];
                const uint32_t a0 = qaddr(i, 0), a1 = qaddr(i, 1), a2 = qaddr(i, 2), a3 = qaddr(i, 3);
                rv.x = f[a0], rv.y = f[a0 + 1], rv.z = f[a0 + 2];
                rv.u = f[a1], rv.v = f[a1 + 1];
                rv.adc = 0;
                rv.col = 0;
                if ((d[a2] | d[a2 + 1] | d[a2 + 2] | d[a2 + 3]) > 0xFFu)
                    return B_BADCOL;
                for (int l = 0; l < 4; ++l)
                    b.colF[size_t(i) * 4u + l] = float(int32_t(d[a2 + l]));
                for (int l = 0; l < 3; ++l)
                    nrm[size_t(i) * 3u + l] = float(int32_t(d[a3 + l])) * 0.0078125f;
            }
            // the lights: d976..978 rotation rows (xyz; d976.w scales a radius), d979 translation (xyz) and d979.w (a sign / scale)
            const float *r0 = f + 976 * 4, *r1 = f + 977 * 4, *r2 = f + 978 * 4, *tr = f + 979 * 4;
            const float w08 = r0[3], w11 = tr[3];
            const float *d1020 = f + 1020 * 4;
            auto rot = [&](const float *q, float o[3]) {
                for (int l = 0; l < 3; ++l)
                    o[l] = r0[l] * q[0] + r1[l] * q[1] + r2[l] * q[2];
            };
            uint32_t at = 980;
            for (int guard = 0; guard < 40 && at < 1008; ++guard)
            {
                const float *q0 = f + at * 4;
                const uint32_t type = d[at * 4 + 3];
                {
                    static uint64_t s_types[4] = {};
                    static uint64_t s_n = 0;
                    static const bool s_on = sa_env::isSet("SA_BLDB_LOG");
                    if (s_on)
                    {
                        ++s_types[type == 2u ? 0 : type == 1u ? 1 : type >= 0x80u && type <= 0x82u ? 2 : 3];
                        if ((++s_n % 50000u) == 0)
                            std::fprintf(stderr, "[sa-bldb] light types: ambient=%llu dir=%llu pos=%llu end/other=%llu\n", (unsigned long long)s_types[0], (unsigned long long)s_types[1], (unsigned long long)s_types[2], (unsigned long long)s_types[3]);
                    }
                }
                if (type == 2u) // ambient
                {
                    const float cr = q0[0] * d1020[0], cg = q0[1] * d1020[0], cb = q0[2] * d1020[0];
                    for (uint32_t i = 0; i < n; ++i)
                    {
                        float *c4 = &b.colF[size_t(i) * 4u];
                        c4[0] += cr, c4[1] += cg, c4[2] += cb;
                    }
                    at += 1;
                }
                else if (type == 1u) // directional
                {
                    float L[3];
                    rot(f + (at + 1) * 4, L);
                    const float s = -w11;
                    L[0] *= s, L[1] *= s, L[2] *= s;
                    const float cr = q0[0] * d1020[2], cg = q0[1] * d1020[2], cb = q0[2] * d1020[2];
                    for (uint32_t i = 0; i < n; ++i)
                    {
                        const float *nv = &nrm[size_t(i) * 3u];
                        float dot = nv[0] * L[0] + nv[1] * L[1] + nv[2] * L[2];
                        if (dot < 0.0f)
                            dot = 0.0f;
                        float *c4 = &b.colF[size_t(i) * 4u];
                        c4[0] += cr * dot, c4[1] += cg * dot, c4[2] += cb * dot;
                    }
                    at += 2;
                }
                else if ((type == 0x80u || type == 0x81u || type == 0x82u) && bldBPosLights()) // positional: falloff (1 / |d| - 1 / R); 0x81 / 0x82 with a cone
                {
                    const float *q1 = f + (at + 1) * 4;
                    float P[3];
                    rot(q1, P);
                    P[0] += tr[0], P[1] += tr[1], P[2] += tr[2];
                    const float R = q1[3] * w08;
                    const float invR = R != 0.0f ? 1.0f / R : 0.0f;
                    float axis[3] = {0, 0, 0};
                    float cutoff = 0.0f, soft = 1.0f;
                    if (type != 0x80u)
                    {
                        const float *q2 = f + (at + 2) * 4;
                        rot(q2, axis);
                        axis[0] *= w11, axis[1] *= w11, axis[2] *= w11;
                        cutoff = q2[3] * w11;
                        if (type == 0x82u)
                        {
                            const float den = w11 * (1.0f + q2[3]);
                            soft = den != 0.0f ? 1.0f / den : 0.0f;
                        }
                    }
                    const float cr = q0[0] * d1020[2], cg = q0[1] * d1020[2], cb = q0[2] * d1020[2];
                    for (uint32_t i = 0; i < n; ++i)
                    {
                        const RawVertex &rv = b.v[i];
                        const float dv[3] = {P[0] - rv.x, P[1] - rv.y, P[2] - rv.z};
                        const float *nv = &nrm[size_t(i) * 3u];
                        float nd = nv[0] * dv[0] + nv[1] * dv[1] + nv[2] * dv[2];
                        if (nd < 0.0f)
                            nd = 0.0f;
                        const float d2 = dv[0] * dv[0] + dv[1] * dv[1] + dv[2] * dv[2];
                        const float inv = d2 > 0.0f ? 1.0f / std::sqrt(d2) : 0.0f;
                        float *c4 = &b.colF[size_t(i) * 4u];
                        const float k = nd * (inv - invR);
                        if (type == 0x80u)
                        {
                            // col = max(col + C * nd * (inv - invR), col)
                            c4[0] = std::max(c4[0] + cr * k, c4[0]);
                            c4[1] = std::max(c4[1] + cg * k, c4[1]);
                            c4[2] = std::max(c4[2] + cb * k, c4[2]);
                        }
                        else
                        {
                            const float cosv = (dv[0] * axis[0] + dv[1] * axis[1] + dv[2] * axis[2]) * inv;
                            float s;
                            if (type == 0x81u)
                                s = (cutoff - cosv) < 0.0f ? 0.0f : 1.0f;
                            else
                                s = std::max(soft * (cutoff - cosv), 0.0f);
                            c4[0] += std::max(cr * k, 0.0f) * s;
                            c4[1] += std::max(cg * k, 0.0f) * s;
                            c4[2] += std::max(cb * k, 0.0f) * s;
                        }
                    }
                    at += type == 0x80u ? 2 : 3;
                }
                else if (type >= 0x80u && type <= 0x82u)
                    return B_LIGHT; // positional lights switched off
                else
                    break;
            }
            const float *sc = f + 1019 * 4;
            for (uint32_t i = 0; i < n; ++i)
                for (int l = 0; l < 4; ++l)
                {
                    float &v = b.colF[size_t(i) * 4u + l];
                    v = std::min(v, 255.0f) * sc[l];
                }
            return B_OK;
        }

        // Submits the batch as a transient world draw (the tail of beforeMscalImpl, with the colour already final: scale 1, offset 0).
        int bldBSubmit(const ps2hle::MscalContext &c, BldBBatch &b)
        {
            const uint32_t n = b.n;
            for (uint32_t i = 0; i < n; ++i)
            {
                uint32_t col = 0;
                for (int l = 0; l < 4; ++l)
                {
                    const float v = b.colF[size_t(i) * 4u + l];
                    if (!(v < 256.0f))
                        return B_BADCOL;
                    col |= uint32_t(v < 0.0f ? 0.0f : v) << (8 * l);
                }
                b.v[i].col = col;
            }
            float k[64] = {};
            const float *clipZW = vu1win::windowFromData(c.vuData, k).clipZW;
            // the output loops' cull: the strip triangle ending at vertex i gets ADC when the screen-space winding of (i-2, i-1, i) is
            // positive for even i, negative for odd i (det of the homogeneous x, y, w rows = w0 w1 w2 * the screen area)
            if (s_cullSign != 0)
            {
                static thread_local std::vector<float> hv;
                hv.resize(size_t(n) * 3u);
                for (uint32_t i = 0; i < n; ++i)
                {
                    const RawVertex &v = b.v[i];
                    vu1win::homXYW(k, v.x, v.y, v.z, &hv[i * 3]);
                }
                for (uint32_t i = 2; i < n; ++i)
                {
                    const float *a = &hv[(i - 2) * 3], *bb = &hv[(i - 1) * 3], *cc = &hv[i * 3];
                    float det = vu1win::stripDet(a, bb, cc);
                    if (a[2] * bb[2] * cc[2] < 0.0f)
                        det = -det;
                    bool culled = (i & 1u) == 0u ? (det > 0.0f) : (det < 0.0f);
                    if (s_cullSign < 0)
                        culled = !culled;
                    if (culled)
                        b.v[i].adc |= 0x8000;
                }
            }
            static thread_local std::vector<NativeWorldVertex> outVerts;
            outVerts.clear();
            uint64_t batchKey = 1469598103934665603ull ^ (uint64_t(n) << 32);
            for (uint32_t i = 0; i < n; ++i)
            {
                uint32_t bits[3];
                std::memcpy(bits, &b.v[i].x, 12);
                for (int l = 0; l < 3; ++l)
                    batchKey = (batchKey ^ bits[l]) * 1099511628211ull;
            }
            vu1win::bridgeStrip(outVerts, n, [&](uint32_t i) { return b.v[i].adc; }, [&](uint32_t i) { return makeNativeVertex(b.v[i]); });
            if (outVerts.empty())
                return B_EMPTY;
            GSNativeDraw dr;
            vu1win::transientStrip(dr, outVerts.data(), static_cast<uint32_t>(outVerts.size()), batchKey);
            float *kk = dr.constants;
            vu1win::windowTex(kk, k);
            vu1win::colourFinal(kk); // the colour is final (d1019 applied in the light pass)
            if (b.doFog)
                vu1win::fog(kk, clipZW);
            vu1win::clip(kk, c.vuData, k, b.clipLoop);
            dr.constantCount = 60;
            GS *gs = ps2hle::gs();
            const uint64_t prim = d1018Prim(c);
            if (!gs || !gs->submitNative(prim, dr))
                return B_SUBMIT;
            return B_OK;
        }

        // The hook for sa_bld_b: returns true when the batch is consumed (drawn natively, or - SA_BLDB_VERIFY - run untimed and compared)
        bool bldBTry(const ps2hle::MscalContext &c, bool &consumed)
        {
            consumed = false;
            static thread_local uint64_t s_gen = ~0ull;
            static thread_local bool s_isB = false;
            static thread_local bool s_nativeLive = false; // the last MSCAL of the program was drawn natively (a MSCNT then has no VU registers)
            if (!c.vuCode || !c.vuData)
                return false;
            if (c.codeGeneration != s_gen)
            {
                s_gen = c.codeGeneration;
                s_isB = isBldB(c);
            }
            if (!s_isB)
                return false;
            static const bool s_verify = sa_env::nonZero("SA_BLDB_VERIFY");
            static const bool s_log = sa_env::isSet("SA_BLDB_LOG");
            static uint64_t s_cnt[B_N + 1] = {}, s_total = 0, s_vChecked = 0, s_vBad = 0, s_vVerts = 0, s_vBadVerts = 0;
            static float s_vMax = 0.0f;
            if (!bldBEnabled() || bldBToggledOff(c.isMscnt) || !nativeWorldEnabled())
            {
                if (!c.isMscnt)
                    s_nativeLive = false;
                return false;
            }
            if (!c.isMscnt && c.startPc != 0x0000u)
            {
                s_nativeLive = false;
                return false;
            }
            if (c.isMscnt && !s_nativeLive && !s_verify)
                return false; // its set-up ran on the VU / untimed: it continues there
            static thread_local BldBBatch batch;
            int why = bldBCompute(c, batch);
            ++s_total;
            if (why == B_OK && !s_verify)
                why = bldBSubmit(c, batch);
            ++s_cnt[why];
            if (s_log && (s_total % 4000) == 0)
            {
                std::fprintf(stderr, "[sa-bldb] batches=%llu", (unsigned long long)s_total);
                for (int i = 0; i < B_N; ++i)
                    if (s_cnt[i])
                        std::fprintf(stderr, " %s=%llu", kBldBWhy[i], (unsigned long long)s_cnt[i]);
                std::fprintf(stderr, " dropped-mscnt=%llu\n", (unsigned long long)s_cnt[B_N]);
            }
            if (s_verify)
            {
                // the untimed C++ runs on this very data memory; its result in the q2 words is the VU's float colour
                static thread_local std::vector<uint8_t> pre;
                pre.assign(c.vuData, c.vuData + 0x4000);
                const bool r = sa::hleuntimed::beforeMscal(c);
                if (why == B_OK)
                {
                    ++s_vChecked;
                    const float *f = reinterpret_cast<const float *>(c.vuData);
                    const uint32_t top = c.top & 0x3FFu;
                    float worst = 0.0f;
                    uint32_t bad = 0;
                    for (uint32_t i = 0; i < batch.n; ++i)
                    {
                        const uint32_t a = ((top + i * 4u + 2u) & 0x3FFu) * 4u;
                        for (int l = 0; l < 4; ++l)
                        {
                            const float e = std::fabs(f[a + l] - batch.colF[size_t(i) * 4u + l]);
                            if (e > worst)
                                worst = e;
                            if (e > 1.01f)
                                ++bad;
                        }
                    }
                    s_vVerts += batch.n;
                    s_vBadVerts += bad;
                    s_vMax = std::max(s_vMax, worst);
                    if (bad)
                    {
                        ++s_vBad;
                        static int s_dumps = 0;
                        if (const char *dir = sa_env::nonEmpty("SA_BLDB_DUMP"); dir && s_dumps < 6)
                        {
                            char path[512];
                            std::snprintf(path, sizeof(path), "%s/bldb_bad_%d_pre.bin", dir, s_dumps);
                            if (FILE *fp = std::fopen(path, "wb")) { std::fwrite(pre.data(), 1, 0x4000, fp); std::fclose(fp); }
                            std::snprintf(path, sizeof(path), "%s/bldb_bad_%d_post.bin", dir, s_dumps);
                            if (FILE *fp = std::fopen(path, "wb")) { std::fwrite(c.vuData, 1, 0x4000, fp); std::fclose(fp); }
                            std::fprintf(stderr, "[sa-bldb] MISMATCH #%d dumped: top=%u itop=%u n=%u bad=%u worst=%g\n", s_dumps, c.top, c.itop, batch.n, bad, worst);
                            ++s_dumps;
                        }
                    }
                    if ((s_vChecked % 500) == 0)
                        std::fprintf(stderr, "[sa-bldb] verify: batches=%llu bad=%llu verts=%llu badLanes=%llu worst=%g\n", (unsigned long long)s_vChecked,
                                     (unsigned long long)s_vBad, (unsigned long long)s_vVerts, (unsigned long long)s_vBadVerts, s_vMax);
                }
                if (!c.isMscnt)
                    s_nativeLive = false;
                consumed = r;
                return true;
            }
            if (why == B_OK || why == B_EMPTY)
            {
                if (!c.isMscnt)
                    s_nativeLive = true;
                consumed = true;
                return true;
            }
            if (c.isMscnt) // its set-up was native: the VU has no registers for it; the batch is lost
            {
                ++s_cnt[B_N];
                consumed = true;
                return true;
            }
            s_nativeLive = false;
            return false;
        }

        bool beforeMscalImpl(const ps2hle::MscalContext &c, Reason &why);
        void afterMscal(const ps2hle::MscalContext &c)
        {
            sa::hlevehicles::afterMscal(c); // [sa] ped verify (diagnostics)
            sa::hlewater::afterMscal(c);    // [sa] water verify (diagnostics)
            sa::hleuntimed::afterMscal(c);  // [sa] untimed programs verify (diagnostics)
        }
        bool beforeMscal(const ps2hle::MscalContext &c)
        {
            sa::moddraw::flushPending(); // [sa] a host-drawn atomic waiting for its last mesh goes first (stream order)
            if (sa::hlewater::beforeMscal(c)) // [sa] the detailed water program, run natively (sa_hle_water.cpp)
                return true;
            { bool handledV = false; if (sa::hlevehicles::tryHandle(c, handledV)) return handledV || sa::hleuntimed::beforeMscal(c); } // [sa] Cycle 20: vehicle pipelines; the batches they decline: untimed copies of the VU1 programs
            {
                static const bool s_bldbLog = sa_env::isSet("SA_BLDB_LOG");
                static thread_local uint64_t s_gen = ~0ull;
                static thread_local bool s_isB = false;
                if (s_bldbLog && c.vuCode && c.vuData)
                {
                    if (c.codeGeneration != s_gen)
                    {
                        s_gen = c.codeGeneration;
                        s_isB = isBldB(c);
                    }
                    if (s_isB)
                        bldBLog(c);
                }
            }
            {
                bool consumed = false;
                if (bldBTry(c, consumed))
                    return consumed;
            }
            Reason why = R_OFF;
            bool r = beforeMscalImpl(c, why);
            if (nativeWorldLog() && why == R_NATIVE && c.vuCode && c.vuData) // [sa] one-shot dump for tools/vudis.py
            {
                static bool s_dumped = false;
                if (!s_dumped)
                {
                    s_dumped = true;
                    const char *dir = sa_env::rawValue("SA_NATIVE_WORLD_DUMP");
                    if (dir && dir[0])
                    {
                        char path[512];
                        std::snprintf(path, sizeof(path), "%s/d806_vucode.bin", dir);
                        if (FILE *f = std::fopen(path, "wb")) { std::fwrite(c.vuCode, 1, 16384, f); std::fclose(f); }
                        std::snprintf(path, sizeof(path), "%s/d806_vudata.bin", dir);
                        if (FILE *f = std::fopen(path, "wb")) { std::fwrite(c.vuData, 1, 16384, f); std::fclose(f); }
                    }
                }
            }
            if (nativeWorldLog() && why != R_OFF && why != R_NOTD806)
            {
                static uint64_t s_n = 0, s_cnt[16] = {};
                ++s_n;
                ++s_cnt[why];
                uint32_t d1023[4] = {};
                if (c.vuData)
                    std::memcpy(d1023, c.vuData + 1023 * 16, sizeof(d1023));
                if (s_n <= 40 || why != R_NATIVE)
                {
                    static int s_lines = 0;
                    if (s_lines++ < 1500)
                        std::fprintf(stderr, "[sa-wlog] #%llu pc=%03x %s itop=%u top=%03x mode=%x uv=%u extra=%u -> %s handled=%d\n", (unsigned long long)s_n,
                                     c.startPc, c.isMscnt ? "MSCNT" : "MSCAL", c.itop, c.top, d1023[0], d1023[2], d1023[3], kReason[why], r ? 1 : 0);
                }
                {
                    // [sa] mode / hasExtra histogram (which VU1 loops the batches select), printed with the totals
                    static uint64_t s_mh[16][2][2] = {}; // [mode&15][hasExtra!=0][handled natively]
                    s_mh[d1023[0] & 15u][d1023[3] != 0][why == R_NATIVE || why == R_EMPTY] += 1;
                    if ((s_n % 20000) == 0)
                    {
                        std::fprintf(stderr, "[sa-wlog] modes (mode extra: native/vu1):");
                        for (int m = 0; m < 16; ++m)
                            for (int e = 0; e < 2; ++e)
                                if (s_mh[m][e][0] + s_mh[m][e][1])
                                    std::fprintf(stderr, " %x/%d: %llu/%llu", m, e, (unsigned long long)s_mh[m][e][1], (unsigned long long)s_mh[m][e][0]);
                        std::fprintf(stderr, "\n");
                    }
                }
                if ((s_n % 2000) == 0)
                {
                    std::fprintf(stderr, "[sa-wlog] totals n=%llu", (unsigned long long)s_n);
                    for (int i = 0; i < 12; ++i)
                        std::fprintf(stderr, " %s=%llu", kReason[i], (unsigned long long)s_cnt[i]);
                    std::fprintf(stderr, "\n");
                }
            }
            return r || sa::hleuntimed::beforeMscal(c); // [sa] a batch the native world declined: the untimed VU1 program (sa_hle_untimed.cpp)
        }

        bool beforeMscalImpl(const ps2hle::MscalContext &c, Reason &why)
        {
            why = R_OFF;
            if (!nativeWorldEnabled())
                return false;

            // [sa] A/B in one run (tests): SA_NATIVE_WORLD_TOGGLE=<file>: while the file exists the VU1 draws. Looked at
            // only at a mesh start (MSCAL), so a mesh is never half native
            {
                static const char *toggle = sa_env::rawValue("SA_NATIVE_WORLD_TOGGLE");
                static bool s_off = false;
                static uint32_t s_n = 0;
                if (toggle && toggle[0])
                {
                    if (!c.isMscnt && (++s_n & 511u) == 0u)
                    {
                        FILE *f = std::fopen(toggle, "rb");
                        s_off = f != nullptr;
                        if (f)
                            std::fclose(f);
                    }
                    if (s_off)
                        return false;
                }
            }

            static bool s_loggedEntry = false;
            if (!s_loggedEntry)
            {
                s_loggedEntry = true;
                std::fprintf(stderr, "[sa-world] beforeMscal active (native world on)\n");
            }

            static int s_logDiag = 0;
            // Only MSCAL at 0x0000 or MSCNT continuation
            if (!c.isMscnt && c.startPc != 0x0000u)
                { why = R_STARTPC; return false; }

            static thread_local uint64_t s_cachedGen = ~0ull;
            static thread_local bool s_cachedIs0xd806 = false, s_cachedIsBldA = false;
            if (c.codeGeneration != s_cachedGen)
            {
                s_cachedGen = c.codeGeneration;
                s_cachedIs0xd806 = is0xd806(c);
                s_cachedIsBldA = !s_cachedIs0xd806 && isBldA(c);
            }
            if (!s_cachedIs0xd806 && !(s_cachedIsBldA && bldNativeEnabled() && !bldToggledOff(c.isMscnt)))
                { why = R_NOTD806; return false; }
            const bool isBld = s_cachedIsBldA;

            if (!c.vuData)
                { why = R_NODATA; return false; }

            // data[1023] = (modeFlags, savedLoop (written by the setup block, never by us), ?, hasExtra); decoded from the
            // microcode at 0x0028..0x0138 / 0x04b0..0x04f8:
            //   mode&2 != 0     other loops (0x7f8 / 0xcb8 / ...): VU1
            //   mode&1          loop 0xb60 (fog in XYZF.F) else 0x940 (no fog)
            //   hasExtra == 0   straight to the loop
            //   hasExtra, !(mode&4)  back-face pass at 0x770 (sets ADC on back-facing strip triangles), then the loop
            //   hasExtra, mode&4     extra transform pass at 0x508: VU1
            uint32_t d1023[4];
            std::memcpy(d1023, c.vuData + 1023 * 16, sizeof(d1023));
            const uint32_t modeFlags = d1023[0];
            const uint32_t hasExtra = d1023[3];
            // [sa] Cycle 19: mode&2 = the VU1 clipping loops (0xfe8: Sutherland-Hodgman against the near 0.1 / far 400 planes and
            // the guard band, then the output routine 0x25f8, which always writes the fog). Same strip + ADC input as the
            // plain loops, so the GPU's own clipping does the work here (the near / far planes go in the clip-test rows).
            // Only the 0xfe8 variant (mode&8, !mode&4) is decoded; 0x1978 (!mode&8) / 0x1b48 / 0x2438 (mode&4) stay on VU1
            const bool clipLoop = (modeFlags & 2) != 0;
            bool normals = !isBld && hasNormalQword(c.vuData, c.top & 0x3FFu, c.itop);
            if (normals)
            {
                static const bool fix = sa_env::defaultOn("SA_WORLD_NORMALS");
                static std::atomic<uint32_t> seen{0};
                const uint32_t n = seen.fetch_add(1, std::memory_order_relaxed);
                if (n == 0u || (n & 0xFFFFu) == 0u)
                    std::fprintf(stderr, "[sa-world] batch with normals under the day/night program (%u vertices, #%u): %s\n", c.itop, n,
                                 fix ? "drawn with its own vertex size" : "SA_WORLD_NORMALS=0, drawn as before");
                normals = fix;
                if (normals && ((clipLoop && ((modeFlags & 8) == 0 || (modeFlags & 4) != 0)) || (hasExtra != 0 && (modeFlags & 4) != 0)))
                { why = R_EMPTY; return true; } // a loop only VU1 has: leave the batch out
            }
            if (clipLoop && (!s_nativeClip || (modeFlags & 8) == 0 || (modeFlags & 4) != 0))
            { why = R_MODE2; return false; }
            if (hasExtra != 0 && (modeFlags & 4) != 0)
            { why = R_EXTRA; return false; }
            const bool doCull = hasExtra != 0;
            const bool doFog = clipLoop || (modeFlags & 1) != 0;

            const uint32_t vertexCount = c.itop;
            if (vertexCount == 0)
            {
                // setup-only MSCAL: let the VU1 run it (vf28..vf31 etc.); an empty MSCNT is nothing
                why = R_SETUP;
                return c.isMscnt;
            }
            if (vertexCount > 256)
            { why = R_BIGCOUNT; return c.isMscnt; }

            const float *d974 = vu1win::vuRow(c.vuData, 974);
            const float tNightColor = isBld ? 0.0f : d974[0]; // sa_bld_a has no day / night blend: the raw byte
            const float tNightAlpha = isBld ? 0.0f : d974[1];

            const uint32_t top = c.top & 0x3FFu;

            const float *surfProps = vu1win::vuRow(c.vuData, 975);
            const float *matColor = vu1win::vuRow(c.vuData, 1020);
            const float *scaleColor = vu1win::vuRow(c.vuData, 1019);

            float k[64] = {};
            const float *clipZW = vu1win::windowFromData(c.vuData, k).clipZW;


            // [sa] SA_WORLD_GPU_MESH (default on, 0 = the transient path below): the batch's RAW vertex quadwords are hashed and sent;
            // the renderer builds the static triangle list once per hash (gs_hw.cpp buildWorldMesh) and keeps it on the GPU, the
            // vertex shader does the scaling, the day / night blend and the back-face pass (gs_draw.hlsl vs_world_mesh).
            // Flat-shaded (IIP 0) batches stay on the transient path (the provoking vertex differs between a strip and a list)
            const bool gpuMesh = gpuMeshEnabled() && !gpuMeshToggledOff(c.isMscnt) && vertexCount >= 3 && (((d1018Prim(c)) >> 3) & 1u) != 0u;
            if (normals && !gpuMesh)
            { why = R_EMPTY; return true; } // the transient path below reads 3 quadwords a vertex: leave the batch out
            if (gpuMesh)
            {
                static thread_local std::vector<uint32_t> rawCopy;
                const uint32_t *raw;
                if (!normals && top + 3 * vertexCount <= 1024u)
                    raw = reinterpret_cast<const uint32_t *>(c.vuData + top * 16u);
                else
                {
                    rawCopy.resize(size_t(vertexCount) * 12u);
                    for (uint32_t i = 0; i < vertexCount * 3u; ++i)
                    {
                        const uint32_t from = normals ? i / 3u * 4u + i % 3u : i; // (normals: the 4th quadword of each vertex left out)
                        std::memcpy(&rawCopy[size_t(i) * 4u], c.vuData + ((top + from) & 0x3FFu) * 16u, 16u);
                    }
                    raw = rawCopy.data();
                }
                // content hash of what the mesh is made from (position, ADC != 0, uv, the 16 used bits of the four colour words),
                // four independent lanes; triangles with ADC; a few vertices' mean for the frame interpolation's screen position
                constexpr uint64_t P1 = 0x9E3779B185EBCA87ull, P2 = 0xC2B2AE3D27D4EB4Full;
                uint64_t acc[4] = {P1 ^ vertexCount, P2, P1 + P2, 0x165667B19E3779F9ull};
                uint32_t tris = 0;
                const uint32_t every = std::max(1u, vertexCount / 16u);
                float cen[3] = {0, 0, 0};
                int cenN = 0;
                uint32_t colOr = 0;
                for (uint32_t i = 0; i < vertexCount; ++i)
                {
                    uint32_t w[12];
                    std::memcpy(w, raw + size_t(i) * 12u, 48u);
                    colOr |= w[8] | w[9] | w[10] | w[11];
                    const uint64_t h0 = uint64_t(w[0]) | (uint64_t(w[1]) << 32);
                    const uint64_t h1 = uint64_t(w[2]) | (uint64_t(w[3] != 0u) << 32);
                    const uint64_t h2 = uint64_t(w[4]) | (uint64_t(w[5]) << 32);
                    const uint64_t h3 = (uint64_t(w[8] & 0xFFFFu)) | (uint64_t(w[9] & 0xFFFFu) << 32);
                    const uint64_t h4 = (uint64_t(w[10] & 0xFFFFu)) | (uint64_t(w[11] & 0xFFFFu) << 32);
                    const uint64_t hv[5] = {h0, h1, h2, h3, h4};
                    for (int j = 0; j < 5; ++j)
                    {
                        uint64_t &a = acc[j & 3];
                        a += hv[j] * P2;
                        a = ((a << 31) | (a >> 33)) * P1;
                    }
                    if (i >= 2 && w[3] == 0u)
                        ++tris;
                    if ((i % every) == 0u)
                    {
                        cen[0] += float(int32_t(w[0])), cen[1] += float(int32_t(w[1])), cen[2] += float(int32_t(w[2]));
                        ++cenN;
                    }
                }
                if (isBld && colOr > 0xFFu) // the VU's colour is the raw int: the mesh and the shader model bytes
                { why = R_BADCOL; return false; }
                if (tris == 0)
                { why = R_EMPTY; return true; }
                uint64_t key = acc[0] ^ ((acc[1] << 17) | (acc[1] >> 47)) ^ ((acc[2] << 31) | (acc[2] >> 33)) ^ ((acc[3] << 45) | (acc[3] >> 19));
                key = (key ^ (key >> 29)) * 0xBF58476D1CE4E5B9ull;
                key ^= key >> 32;
                if ((key >> 56) == 0xF3u) // the host models' tag
                    key ^= 1ull << 60;
                if (key == 0)
                    key = 1;

                // [sa] SA_WORLD_BIGBATCH=<units> (diagnostic): log each new mesh whose vertices span more than that
                static const double bigBatch = sa_env::doubleOr("SA_WORLD_BIGBATCH", 0.0);
                if (bigBatch > 0.0)
                    reportBigBatch(key, raw, vertexCount, bigBatch);

                GSNativeDraw d;
                d.kind = GSNativeDraw::VcsWorld;
                d.rawWorld = true;
                d.vertexStride = 48;
                d.vertexCount = vertexCount;
                d.drawCount = tris * 3u;
                d.transient = false;
                d.meshKey = key;
                d.vertices = raw;
                // [sa] SA_WORLD_MESH_HINT: a mesh this worker already sent (and not released) is not sent again
                bool hintOn = worldHintEnabled() && !worldHintToggledOff() && g_worldSent.mine();
                if (hintOn)
                {
                    g_worldSent.checkMisses();
                    const auto it = g_worldSent.use.find(key);
                    if (it != g_worldSent.use.end())
                    {
                        d.worldResidency = 2;
                        d.vertices = nullptr; // vertexCount / drawCount still describe the draw
                        it->second = ++g_worldSent.tick;
                    }
                    else
                        d.worldResidency = 1;
                }
                float *kk = d.constants;
                vu1win::windowTex(kk, k);
                vu1win::colourScaled(kk, scaleColor, surfProps, matColor);
                if (doFog)
                    vu1win::fog(kk, clipZW);
                vu1win::clip(kk, c.vuData, k, clipLoop);
                // 60: the day / night factors (rgb, alpha); 64..67: Q, 68: back-face pass on (see cullPlane below)
                kk[60] = kk[61] = kk[62] = tNightColor;
                kk[63] = tNightAlpha;
                if (doCull && s_cullSign != 0)
                {
                    // det[h(a), h(b), h(c)] of the homogeneous (x, y, w) = sum over j of Q_j * P_j (Cauchy-Binet; H the 3 x 4 matrix of the
                    // x, y, w rows of k, P the triangle's plane vector stored in the mesh): Q_j = det of H without its column j
                    const double H[3][4] = {{k[0], k[4], k[8], k[12]}, {k[1], k[5], k[9], k[13]}, {k[3], k[7], k[11], k[15]}};
                    for (int j = 0; j < 4; ++j)
                    {
                        int col[3], n = 0;
                        for (int q = 0; q < 4; ++q)
                            if (q != j)
                                col[n++] = q;
                        double m[3][3];
                        for (int r = 0; r < 3; ++r)
                            for (int q = 0; q < 3; ++q)
                                m[r][q] = H[r][col[q]];
                        const double det = vu1win::det3d(m);
                        kk[64 + j] = float(s_cullSign < 0 ? -det : det);
                    }
                    kk[68] = 1.0f;
                }
                kk[96] = cen[0] * 0.0078125f / float(cenN);
                kk[97] = cen[1] * 0.0078125f / float(cenN);
                kk[98] = cen[2] * 0.0078125f / float(cenN);
                d.constantCount = 99;
                GS *gs = ps2hle::gs();
                if (!gs || !gs->submitNative(d1018Prim(c), d))
                {
                    if (hintOn)
                        g_worldSent.use.clear(); // (the renderer took nothing: whatever it did with a send is not relied on)
                    why = R_SUBMIT;
                    return c.isMscnt;
                }
                if (hintOn)
                {
                    if (d.worldResidency == 1)
                    {
                        g_worldSent.use[key] = ++g_worldSent.tick;
                        ++g_worldSent.fulls;
                        if (g_worldSent.use.size() > g_worldSent.cap)
                            g_worldSent.releaseOldest(gs);
                    }
                    else
                        ++g_worldSent.hints;
                    g_worldSent.report();
                }
                why = R_NATIVE;
                return true;
            }

            static thread_local std::vector<RawVertex> rawVerts;
            rawVerts.resize(vertexCount);
            // [sa] frame interpolation: the batch's identity (input positions before culling), GSNativeDraw::meshKey
            uint64_t batchKey = 1469598103934665603ull ^ (uint64_t(vertexCount) << 32);

            for (uint32_t i = 0; i < vertexCount; ++i)
            {
                const uint32_t q0_addr = ((top + 3 * i + 0) & 0x3FFu) * 16u;
                const uint32_t q1_addr = ((top + 3 * i + 1) & 0x3FFu) * 16u;
                const uint32_t q2_addr = ((top + 3 * i + 2) & 0x3FFu) * 16u;

                int32_t raw_pos[4];
                std::memcpy(raw_pos, c.vuData + q0_addr, sizeof(raw_pos));
                int32_t raw_uv[4];
                std::memcpy(raw_uv, c.vuData + q1_addr, sizeof(raw_uv));
                uint32_t raw_col[4];
                std::memcpy(raw_col, c.vuData + q2_addr, sizeof(raw_col));

                RawVertex &rv = rawVerts[i];
                // the in-place pass (0x178..0x4b0) always converts: pos = ITOF0(int) / 128, uv = ITOF0(int) / 4096
                rv.x = static_cast<float>(raw_pos[0]) * 0.0078125f;
                rv.y = static_cast<float>(raw_pos[1]) * 0.0078125f;
                rv.z = static_cast<float>(raw_pos[2]) * 0.0078125f;
                rv.adc = raw_pos[3];
                batchKey = (batchKey ^ uint32_t(raw_pos[0])) * 1099511628211ull;
                batchKey = (batchKey ^ uint32_t(raw_pos[1])) * 1099511628211ull;
                batchKey = (batchKey ^ uint32_t(raw_pos[2])) * 1099511628211ull;

                if (isBld && (raw_col[0] | raw_col[1] | raw_col[2] | raw_col[3]) > 0xFFu)
                { why = R_BADCOL; return false; }
                rv.u = static_cast<float>(raw_uv[0]) * 0.000244140625f;
                rv.v = static_cast<float>(raw_uv[1]) * 0.000244140625f;

                uint8_t colBytes[4];
                for (int lane = 0; lane < 4; ++lane)
                {
                    const uint32_t word = raw_col[lane];
                    const float day = static_cast<float>((word >> 8) & 0xFFu);
                    const float night = static_cast<float>(word & 0xFFu);
                    const float factor = (lane == 3) ? tNightAlpha : tNightColor;
                    float val = night + (day - night) * factor;
                    if (val < 0.0f)
                        val = 0.0f;
                    else if (val > 255.0f)
                        val = 255.0f;
                    colBytes[lane] = static_cast<uint8_t>(val);
                }
                rv.col = static_cast<uint32_t>(colBytes[0]) |
                         (static_cast<uint32_t>(colBytes[1]) << 8) |
                         (static_cast<uint32_t>(colBytes[2]) << 16) |
                         (static_cast<uint32_t>(colBytes[3]) << 24);
            }

            // Back-face pass (0x770): the strip triangle ending at vertex i gets ADC (not drawn) when the sign of
            // det[v(i-2), v(i-1), v(i)] of the homogeneous (x, y, w) is > 0 for even i, < 0 for odd i
            if (doCull)
            {
                static thread_local std::vector<float> hv;
                hv.resize(vertexCount * 3);
                for (uint32_t i = 0; i < vertexCount; ++i)
                {
                    const RawVertex &v = rawVerts[i];
                    vu1win::homXYW(k, v.x, v.y, v.z, &hv[i * 3]);
                }
                for (uint32_t i = 2; i < vertexCount; ++i)
                {
                    const float *a = &hv[(i - 2) * 3], *b = &hv[(i - 1) * 3], *cc = &hv[i * 3];
                    const float det = vu1win::stripDet(a, b, cc);
                    bool culled = (i & 1u) == 0u ? (det > 0.0f) : (det < 0.0f);
                    if (s_cullSign < 0)
                        culled = !culled;
                    if (culled && s_cullSign != 0)
                        rawVerts[i].adc |= 0x8000;
                }
            }

            // [sa] DEPTHPOP probe (diagnostics): SA_NATIVE_WORLD_PROBE=<file>: while the file exists, one line per transient batch
            // with a vertex near the camera: mode, count, vertices at / behind the near plane, min w, the largest depth
            // ratio Z / Zmax of a vertex in front of it
            {
                static const char *probe = sa_env::rawValue("SA_NATIVE_WORLD_PROBE");
                static bool s_on = false;
                static uint32_t s_pn = 0;
                if (probe && probe[0])
                {
                    if ((++s_pn & 255u) == 0u)
                    {
                        FILE *f = std::fopen(probe, "rb");
                        s_on = f != nullptr;
                        if (f)
                            std::fclose(f);
                    }
                    if (s_on)
                    {
                        uint32_t behind = 0, over = 0, live = 0;
                        float minW = 1e30f, maxZ = 0.0f, maxWOver = 0.0f;
                        for (uint32_t i = 0; i < vertexCount; ++i)
                        {
                            const RawVertex &v = rawVerts[i];
                            float h[3];
                            vu1win::homXYW(k, v.x, v.y, v.z, h);
                            const float sz = k[2] * v.x + k[6] * v.y + k[10] * v.z + k[14];
                            minW = std::min(minW, h[2]);
                            if (h[2] < 0.1f)
                                ++behind;
                            else
                            {
                                const float zr = sz / h[2] * (1.0f / 16777216.0f);
                                maxZ = std::max(maxZ, zr);
                                if (zr > 1.0f)
                                    ++over, maxWOver = std::max(maxWOver, h[2]);
                            }
                            if (i >= 2 && (v.adc & 0x8000) == 0)
                                ++live;
                        }
                        if (minW < 3.0f)
                            std::fprintf(stderr, "[sa-probe] clip=%d mode=%x extra=%u n=%u live=%u behind=%u over=%u maxWover=%.3f minW=%.3f maxZ=%.3f c1021z=%.4f c1022z=%.4f\n",
                                         clipLoop ? 1 : 0, modeFlags, hasExtra, vertexCount, live, behind, over, maxWOver, minW, maxZ,
                                         vu1win::vuRow(c.vuData, 1021)[2], vu1win::vuRow(c.vuData, 1022)[2]);
                    }
                }
            }

            // Bridge ADC strip restarts into a single TriangleStrip
            static thread_local std::vector<NativeWorldVertex> outVerts;
            outVerts.clear();

            // Gap: degenerate vertices bridge the restart; the odd count keeps the strip's winding parity
            vu1win::bridgeStrip(outVerts, vertexCount, [&](uint32_t i) { return rawVerts[i].adc; },
                                [&](uint32_t i) { return makeNativeVertex(rawVerts[i]); });

            if (outVerts.empty())
            { why = R_EMPTY; return true; }

            GSNativeDraw d;
            vu1win::transientStrip(d, outVerts.data(), static_cast<uint32_t>(outVerts.size()), batchKey);

            float *kk = d.constants;
            // Texture matrix: identity for standard UVs
            vu1win::windowTex(kk, k);

            const uint64_t prim = vu1win::primOf(c.vuData);

            // colour = trunc(min(offs + dn * scaleColor, 255)): scale = data[1019], offs = data[975].xyz * data[1020].x
            vu1win::colourScaled(kk, scaleColor, surfProps, matColor);

            // fog F = clamp(zs * w - wOff * zs, 0, 255) (loop 0xb60: vf13.w clamped to [wOff*zs, wOff*zs + 255]); none in loop 0x940
            if (doFog)
                vu1win::fog(kk, clipZW);

            // The plain loops do not clip: the near / far planes are left open (C = (0, 0, 0, 1)). The clip loops (mode&2) clip
            // at C.z = d1021.z + d1022.z * w against +-w: near w = 0.1, far w = 400 (CLIPw in the 0xfe8 loop)
            vu1win::clip(kk, c.vuData, k, clipLoop);
            d.constantCount = 60;

            GS *gs = ps2hle::gs();
            if (!gs || !gs->submitNative(prim, d))
            {
                static int s_logSubmit = 0;
                if (s_logSubmit++ < 5)
                    std::fprintf(stderr, "[sa-world] submitNative failed (gs=%p, verts=%zu, prim=0x%llx)\n",
                                 (void *)gs, outVerts.size(), (unsigned long long)prim);
                why = R_SUBMIT;
                return c.isMscnt; // a MSCNT cannot fall back: the VU1 registers of the setup block were never computed
            }
            why = R_NATIVE;
            return true;
        }

        struct Registrar
        {
            Registrar()
            {
                ps2hle::setMscalHooks(&beforeMscal, &afterMscal);
            }
        } s_registrar;
    }

    void install()
    {
        // Explicit installation if called
        ps2hle::setMscalHooks(&beforeMscal, &afterMscal);
    }
}
