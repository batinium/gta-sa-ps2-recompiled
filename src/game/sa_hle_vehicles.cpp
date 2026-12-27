// [sa] Native vehicle renderer (and native skinned-ped renderer (VU1 program 0xdd4c); both default ON, SA_NATIVE_VEHICLES=0 / SA_NATIVE_PEDS=0 switch back (debug).
#include "game/sa_hle_vehicles.h"
#include "util/bytes.h" // sa_util::le32
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_gsreg.h" // one GS register through A+D
#include "core/vu1/vu1_window.h" // [sa] the VU1 setup fold + VcsWorld constants (shared with sa_hle_world / sa_moddraw)

#include "runtime/gs/gs_backend.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/gs/gs_hw_host.h" // kGsIndexedStrip

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace sa::hlevehicles
{
    namespace
    {
        enum Prog { P_NONE = 0, P_CE54 = 1, P_DA89 = 2, P_DD4C = 3 };

        Prog identify(const ps2hle::MscalContext &c)
        {
            if (!c.vuCode)
                return P_NONE;
            uint32_t w1038 = 0, w00b0 = 0;
            std::memcpy(&w1038, c.vuCode + 0x1038u, 4);
            std::memcpy(&w00b0, c.vuCode + 0x00b0u, 4);
            if (core::vu1win::helperProgram(w00b0))
                return P_NONE;
            if (w1038 == core::vu1win::kCode1038CarCe54)
                return P_CE54;
            if (w1038 == core::vu1win::kCode1038CarDa89)
                return P_DA89;
            if (w1038 == core::vu1win::kCode1038PedDd4c)
                return P_DD4C; // skinned ped pipeline: the car family's setup + lighting with a bone-blend pre-pass
            return P_NONE;
        }

        const char *kName[] = {"-", "ce54", "da89", "dd4c"};

        // light list walk (VU1 0x03d0..0x04a8): entries at data[980..]: type 1 directional = 2 qwords (colour, type | dir),
        // type 2 ambient = 1 qword, 0x80 / 0x81 / 0x82 point / spot (VU1 only), anything else ends the list
        // [sa] directional lights per batch: SA's night lighting gives vehicles 5 or more; with the old limit of 4 every such batch
        // (most cars near lamps and other cars at dusk / night) ran on the VU1, ~40% of the vehicle batches.
        // SA_NATIVE_VEHICLES_MAXDIR=4 = the old limit.
        constexpr int kMaxDirCap = 8, kMaxDir = kMaxDirCap;
        int maxDir()
        {
            static const int n = []
            {
                const int v = sa_env::intOr("SA_NATIVE_VEHICLES_MAXDIR", kMaxDirCap);
                return v < 1 ? 1 : (v > kMaxDirCap ? kMaxDirCap : v);
            }();
            // tests: while this file exists the limit is the old 4 (A/B inside one run; looked at every 64 batches)
            static const char *file = sa_env::rawValue("SA_NATIVE_VEHICLES_MAXDIR_FILE");
            static bool fileOn = false;
            static uint32_t calls = 0;
            if (file && file[0] && (++calls & 63u) == 0u)
            {
                FILE *f = std::fopen(file, "rb");
                fileOn = f != nullptr;
                if (f)
                    std::fclose(f);
            }
            return fileOn ? 4 : n;
        }

        struct Lights
        {
            float dir[kMaxDir][4]; // colour.xyz, dir.xyz as stored
            int nDir = 0;
            float amb[3] = {0, 0, 0};
            bool any = false;      // data[980].w != 0 at all
            bool unsupported = false;
            // point (0x80: 2 qwords) / spot (0x81 hard cone, 0x82 soft cone: 3 qwords) lights, ped program only
            struct PS { int type; float col[3]; float pos[3]; float rad; float dir[3]; float cone; };
            PS ps[6];
            int nPs = 0;
            char desc[48] = {};
        };

        Lights readLights(const uint8_t *vd)
        {
            Lights L;
            uint32_t t0;
            std::memcpy(&t0, vd + 980 * 16 + 12, 4);
            L.any = t0 != 0;
            int q = 980, n = 0;
            for (int k = 0; k < 12; ++k)
            {
                uint32_t t;
                std::memcpy(&t, vd + q * 16 + 12, 4);
                if (n < 10)
                    L.desc[n++] = (t == 1) ? 'D' : (t == 2) ? 'A' : (t >= 128 && t <= 130) ? 'P' : '0';
                if (t == 1)
                {
                    if (L.nDir >= maxDir()) { L.unsupported = true; break; }
                    float c[4], d[4];
                    std::memcpy(c, vd + q * 16, 16);
                    std::memcpy(d, vd + (q + 1) * 16, 16);
                    L.dir[L.nDir][0] = c[0]; L.dir[L.nDir][1] = c[1]; L.dir[L.nDir][2] = c[2];
                    L.dir[L.nDir][3] = 0;
                    // direction kept in a second array slot: pack below
                    static_cast<void>(d);
                    ++L.nDir;
                    q += 2;
                }
                else if (t == 2)
                {
                    float c[4];
                    std::memcpy(c, vd + q * 16, 16);
                    L.amb[0] += c[0]; L.amb[1] += c[1]; L.amb[2] += c[2];
                    q += 1;
                }
                else if (t >= 128 && t <= 130)
                {
                    if (L.nPs >= 6) { L.unsupported = true; break; }
                    float c0[4], c1[4], c2[4] = {0, 0, 0, 0};
                    std::memcpy(c0, vd + q * 16, 16);
                    std::memcpy(c1, vd + (q + 1) * 16, 16);
                    if (t != 128)
                        std::memcpy(c2, vd + (q + 2) * 16, 16);
                    auto &P = L.ps[L.nPs++];
                    P.type = int(t);
                    for (int i = 0; i < 3; ++i) { P.col[i] = c0[i]; P.pos[i] = c1[i]; P.dir[i] = c2[i]; }
                    P.rad = c1[3];
                    P.cone = c2[3];
                    q += (t == 128) ? 2 : 3;
                }
                else
                    break;
            }
            return L;
        }

        // diagnostics: histogram of batch signatures
        void logSignature(const ps2hle::MscalContext &c, Prog p, const char *outcome)
        {
            static std::map<std::string, uint64_t> s_hist;
            static uint64_t s_n = 0;
            uint32_t d1023[4], d969[4], d980[4], d1018[4];
            std::memcpy(d1018, c.vuData + 1018 * 16, 16);
            std::memcpy(d1023, c.vuData + 1023 * 16, 16);
            std::memcpy(d969, c.vuData + 969 * 16, 16);
            std::memcpy(d980, c.vuData + 980 * 16, 16);
            const Lights L = readLights(c.vuData);
            char key[256];
            std::snprintf(key, sizeof(key), "%s %s mode=%x y=%u prim=%x p969=%u lights=%s%s -> %s", kName[p], c.isMscnt ? "MSCNT" : "MSCAL",
                          d1023[0], d1023[1], (unsigned)((((uint64_t)d1018[0] | ((uint64_t)d1018[1] << 32)) >> 47) & 0x7FFu), d969[3], L.desc, L.unsupported ? "!" : "", outcome);
            ++s_hist[key];
            if ((++s_n % 4000) == 0)
            {
                std::fprintf(stderr, "[sa-vlog] batches=%llu\n", (unsigned long long)s_n);
                for (auto &kv : s_hist)
                    std::fprintf(stderr, "[sa-vlog]   %8llu  %s\n", (unsigned long long)kv.second, kv.first.c_str());
            }
        }

        struct NativeVertex
        {
            float pos[3];
            float uv[3];
            uint32_t col;
            uint32_t pad;
        };
        static_assert(sizeof(NativeVertex) == 32, "NativeVertex must be 32 bytes");

        struct RawVertex // three rows of four lanes, written whole by shadeBatch
        {
            float x, y, z;
            int32_t adc;
            float u, v, u2, v2;
            float nx, ny, nz;
            uint8_t col[4];
        };
        static_assert(sizeof(RawVertex) == 48, "RawVertex: three rows");

        // [sa] frame interpolation: the batch's identity, a hash of its input positions as the VU1 gets them (before
        // skinning and culling, so the same from frame to frame), passed as GSNativeDraw::meshKey of transient draws
        thread_local uint64_t t_batchKey = 0;

        inline uint32_t packCol(const uint8_t *c) { return sa_util::le32(c); } // RGBA bytes as one word (util/bytes.h)
        inline uint8_t toByte(float v) { return v <= 0.0f ? 0 : v >= 255.0f ? 255 : uint8_t(v); }

        // SA_NATIVE_VEHICLES_STRIP / `hle vehstrip 0|1|2`: the ped back-face test and the strips without a branch per triangle
        // (which triangles are culled cannot be predicted): 0 the plain loops, verify / 2 both, compared
        sa_env::CompareSwitch s_stripSwitch{"SA_NATIVE_VEHICLES_STRIP"};
        // SA_INDEXED_STRIPS / `hle vehindex 0|1|2`: the strips sent as vertices and indices (1), as whole vertices (0), checked (verify / 2)
        sa_env::CompareSwitch s_indexSwitch{"SA_INDEXED_STRIPS"};
        std::atomic<uint64_t> s_stripChecked{0}, s_stripDiffer{0};
        void countStripCheck(bool same, const char *what, uint32_t n)
        {
            const uint64_t checked = s_stripChecked.fetch_add(1) + 1;
            if (!same && s_stripDiffer.fetch_add(1) < 8)
                std::fprintf(stderr, "[sa-vstrip] %s differs, n %u\n", what, n);
            if (checked % 200000u == 0u)
                std::fprintf(stderr, "[sa-vstrip] %llu strips / back-face passes checked, %llu differ\n", (unsigned long long)checked,
                             (unsigned long long)s_stripDiffer.load());
        }

        // core::vu1win::bridgeStrip's vertex order as indices: every triangle writes the five entries of a restart (or itself first, when
        // the one before was kept) and the write position moves by 0, 1 or 5. The first restart has no strip to leave: its two
        // leading entries are skipped. out: 5 * n + 5 entries; returns the first index, count = how many
        const uint16_t *stripOrder(const RawVertex *rv, uint32_t n, uint16_t *out, uint32_t &count)
        {
            uint16_t *o = out;
            uint32_t last = 0, before = 0; // the last kept triangle's vertex; whether the triangle before was kept
            for (uint32_t i = 2; i < n; ++i)
            {
                const uint32_t kept = rv[i].adc == 0 ? 1u : 0u;
                o[0] = static_cast<uint16_t>(before ? i : last);
                o[1] = o[2] = static_cast<uint16_t>(i - 2u);
                o[3] = static_cast<uint16_t>(i - 1u);
                o[4] = static_cast<uint16_t>(i);
                o += kept * (5u - 4u * before);
                last = kept ? i : last;
                before = kept;
            }
            count = o == out ? 0u : static_cast<uint32_t>(o - out) - 2u;
            return out + 2;
        }

        // NativeVertex of each vertex (position, its own uv, 1, colour, 0), by rows of four lanes
        void packRows(const RawVertex *from, uint32_t n, NativeVertex *to)
        {
            typedef int32_t Row __attribute__((vector_size(16)));
            constexpr Row keep = {-1, 0, -1, 0}, one = {0, 0x3F800000, 0, 0};
            for (uint32_t i = 0; i < n; ++i)
            {
                Row in[3];
                std::memcpy(in, &from[i], sizeof(in));
                const Row out[2] = {__builtin_shufflevector(in[0], in[1], 0, 1, 2, 4), (__builtin_shufflevector(in[1], in[2], 1, 1, 7, 7) & keep) | one};
                std::memcpy(&to[i], out, sizeof(out));
            }
        }

        // one strip (with ADC restarts bridged by degenerate triangles) as a single VcsWorld draw; uvMode 0 = vertex uv, 1 = env uv
        bool submitStrip(const ps2hle::MscalContext &c, const std::vector<RawVertex> &rv, const float *k, uint64_t prim, bool fog, const float *clipZW,
                         const std::vector<float> *envUv, uint32_t envColor, const std::vector<uint32_t> *envCols, const float *clipRows = nullptr)
        {
            static thread_local std::vector<NativeVertex> out, quick;
            const uint32_t n = static_cast<uint32_t>(rv.size());
            auto mk = [&](uint32_t i) {
                NativeVertex v;
                v.pos[0] = rv[i].x; v.pos[1] = rv[i].y; v.pos[2] = rv[i].z;
                if (envUv) { v.uv[0] = (*envUv)[i * 2]; v.uv[1] = (*envUv)[i * 2 + 1]; }
                else { v.uv[0] = rv[i].u; v.uv[1] = rv[i].v; }
                v.uv[2] = 1.0f;
                v.col = envCols ? (*envCols)[i] : envUv ? envColor : packCol(rv[i].col);
                v.pad = 0;
                return v;
            };
            const int how = s_stripSwitch.mode(), indexed = s_indexSwitch.mode();
            const NativeVertex *vertices = nullptr;
            uint32_t count = 0, rows = 0; // rows: what is sent, the vertices and their indices
            if (how == 1 && indexed != 0)
            {
                // each vertex once and the strip's order as indices behind them, in one block (kGsIndexedStrip)
                static thread_local std::vector<uint16_t> order;
                if (order.size() < size_t(n) * 5u + 5u)
                    order.resize(size_t(n) * 5u + 5u);
                const uint16_t *const at = stripOrder(rv.data(), n, order.data(), count);
                if (count == 0u)
                    return true;
                rows = n + gsIndexRows(count, sizeof(NativeVertex));
                if (quick.size() < rows)
                    quick.resize(rows);
                NativeVertex *const to = quick.data();
                if (!envUv && !envCols)
                    packRows(rv.data(), n, to);
                else
                    for (uint32_t i = 0; i < n; ++i)
                        to[i] = mk(i);
                std::memcpy(to + n, at, count * sizeof(uint16_t));
                vertices = to;
                if (indexed == 2) // the strip the indices stand for, beside the plain loop's
                {
                    out.clear();
                    out.reserve(size_t(n) * 5u);
                    core::vu1win::bridgeStrip(out, n, [&](uint32_t i) { return rv[i].adc; }, mk);
                    bool same = count == out.size();
                    for (uint32_t j = 0; j < count && same; ++j)
                    {
                        uint16_t index;
                        std::memcpy(&index, reinterpret_cast<const uint8_t *>(to + n) + j * sizeof(uint16_t), sizeof(index));
                        same = index < n && std::memcmp(&to[index], &out[j], sizeof(NativeVertex)) == 0;
                    }
                    countStripCheck(same, "indexed strip", n);
                }
            }
            else if (how != 0)
            {
                static thread_local std::vector<uint16_t> order;
                if (order.size() < size_t(n) * 5u + 5u)
                    order.resize(size_t(n) * 5u + 5u);
                const uint16_t *const at = stripOrder(rv.data(), n, order.data(), count);
                if (quick.size() < count)
                    quick.resize(count);
                // the vertices once each, then whole ones by the order (a strip with restarts names each about three times)
                static thread_local std::vector<NativeVertex> each;
                if (each.size() < n)
                    each.resize(n);
                NativeVertex *const one = each.data();
                for (uint32_t i = 0; i < n; ++i)
                    one[i] = mk(i);
                NativeVertex *const to = quick.data();
                for (uint32_t j = 0; j < count; ++j)
                    std::memcpy(&to[j], &one[at[j]], sizeof(NativeVertex));
                vertices = to;
            }
            if (how != 1)
            {
                rows = 0;
                out.clear();
                out.reserve(size_t(n) * 5u); // the longest bridged strip: the writer below never grows it
                core::vu1win::bridgeStrip(out, n, [&](uint32_t i) { return rv[i].adc; }, mk);
                if (how == 2)
                    countStripCheck(count == out.size() && (count == 0u || std::memcmp(vertices, out.data(), count * sizeof(NativeVertex)) == 0), "strip", n);
                vertices = out.data();
                count = static_cast<uint32_t>(out.size());
            }
            if (count == 0u)
                return true;
            GSNativeDraw d;
            core::vu1win::transientStrip(d, vertices, count, t_batchKey);
            if (rows)
            {
                d.vertexCount = rows;
                d.worldResidency = kGsIndexedStrip;
            }
            float *kk = d.constants;
            core::vu1win::windowTex(kk, k);
            core::vu1win::colourFinal(kk); // colour = trunc(min(0 + 1 * c, 255)): the bytes are final
            if (fog)
                core::vu1win::fog(kk, clipZW);
            if (clipRows)
                std::memcpy(kk + 44, clipRows, 16 * sizeof(float)); // clip loops (mode&2): the GPU clips against the VU's near / far planes
            else
                kk[44 + 12 + 3] = 1.0f; // no clipping (the plain loops)
            d.constantCount = 60;
            GS *gs = ps2hle::gs();
            (void)c;
            return gs && gs->submitNative(prim, d);
        }

        void sendGifState(uint32_t q, const uint8_t *vd)
        {
            // the VU1 kicks the mesh's A+D state packet (TEX0 / TEX2 / FOGCOL ...) ahead of its vertices
            uint32_t w0;
            std::memcpy(&w0, vd + q * 16, 4);
            const uint32_t nloop = w0 & 0x7FFFu;
            if (nloop == 0 || nloop > 16)
                return;
            GS *gs = ps2hle::gs();
            if (!gs)
                return;
            gsSetCurrentGifPath(1);
            gs->processGIFPacket(vd + q * 16, (1u + nloop) * 16u);
        }

        // SA_NATIVE_PEDS_VERIFY=1: the native ped path computes its vertices but the VU1 runs as well; afterMscal() compares the two
        // (colour bytes, screen xyz in 1/16 px, ST) against the VU1's own XGKICK buffer (diagnostics, nothing is drawn natively)
        struct VerifyExpect
        {
            bool pending = false;
            uint32_t lmask = 0;
            uint32_t n = 0;
            struct V { int32_t sx, sy, sz; float s, t; uint8_t col[4]; int32_t adc; int32_t rawAdc; float det, mag; };
            std::vector<V> v;
        } s_ver;


        // SA_NATIVE_PEDS_FAKELIGHT=128,129,130 (with SA_NATIVE_PEDS_VERIFY=1): appends point / spot lights to the VU1 light list before
        // both paths run, so the native point / spot formulas are compared against the microcode without a night scene (test only)
        void injectFakeLights(uint8_t *vd, const char *spec)
        {
            const float *d976 = core::vu1win::vuRow(vd, 976);
            const float *d977 = core::vu1win::vuRow(vd, 977);
            const float *d978 = core::vu1win::vuRow(vd, 978);
            const float *d979 = core::vu1win::vuRow(vd, 979);
            const float s = d976[3];
            if (!(std::fabs(s) > 1e-6f))
                return;
            // obj = s * (d976 * p.x + d977 * p.y + d978 * p.z) + d979
            double B[3][3];
            const float *rows[3] = {d976, d977, d978};
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    B[i][j] = double(s) * rows[j][i];
            const double D = core::vu1win::det3d(B);
            if (std::fabs(D) < 1e-12)
                return;
            auto solve = [&](const double *rhs, float *out) {
                for (int c = 0; c < 3; ++c)
                {
                    double M[3][3];
                    for (int i = 0; i < 3; ++i)
                        for (int j = 0; j < 3; ++j)
                            M[i][j] = (j == c) ? rhs[i] : B[i][j];
                    out[c] = float(core::vu1win::det3d(M) / D);
                }
            };
            int q = 980;
            for (int k = 0; k < 8; ++k)
            {
                uint32_t t;
                std::memcpy(&t, vd + q * 16 + 12, 4);
                if (t == 1) q += 2;
                else if (t == 2) q += 1;
                else if (t >= 128 && t <= 130) return; // already injected (MSCNT of the same mesh)
                else break;
            }
            static uint32_t s_rot = 0;
            if (spec[0] == 'r') // "rot": one of the three types per mesh (the verify counters are bucketed by the types present)
            {
                static char buf[8];
                std::snprintf(buf, sizeof(buf), "%u", 128u + (s_rot++ % 3u));
                spec = buf;
            }
            for (const char *p = spec; *p;)
            {
                const int t = std::atoi(p);
                while (*p && *p != ',') ++p;
                if (*p == ',') ++p;
                if (t < 128 || t > 130 || q > 1000)
                    continue;
                static int s_k = 0;
                const double ph = 0.9 * (s_k++);
                const double tgt[3] = {0.5 * std::cos(ph) - d979[0] + d979[0], 0.6 * std::sin(ph), 1.0};
                const double rhsP[3] = {tgt[0] - d979[0], tgt[1] - d979[1], tgt[2] - d979[2]};
                const double dobj[3] = {-0.7 * std::cos(ph + 1.0), -0.4, -0.6};
                float pw[3], dw[3];
                solve(rhsP, pw);
                solve(dobj, dw);
                float e0[4] = {220.0f, 160.0f, 90.0f, 0.0f}, e1[4] = {pw[0], pw[1], pw[2], 4.0f / s}, e2[4] = {dw[0], dw[1], dw[2], t == 129 ? 0.25f : 0.5f};
                const uint32_t tt = uint32_t(t);
                std::memcpy(&e0[3], &tt, 4);
                std::memcpy(vd + q * 16, e0, 16);
                std::memcpy(vd + (q + 1) * 16, e1, 16);
                q += 2;
                if (t != 128)
                {
                    std::memcpy(vd + q * 16, e2, 16);
                    q += 1;
                }
            }
            std::memset(vd + q * 16, 0, 16); // terminator
        }

        enum Result { RES_NATIVE, RES_VU1, RES_DROP };
        const char *kRes[] = {"native", "vu1", "drop"};
        const char *s_why = "";

        // [sa] SEETHRU2: the car pipeline's extra passes (env map A / C, highlight B) draw in GS context 2, so they test depth
        // against ZBUF_2, which the game writes once at start-up (the frame's Z buffer, ZBP 210 Z24) and never again. When
        // ZBUF_2 comes to name another depth buffer (another ZBP or Z format) while both contexts draw into the same frame, the
        // renderer tests those passes against that other, empty buffer: every car's shine shows through walls, ceilings and
        // the player (lto19 F9s 20261129-183713 / 183951: GS-path shine "z gequal nowrite", base "z gequal" write).
        // SA_CTX2_DEPTH (default on, 0 = as before): at each car-pipeline mesh start, ZBUF_2's buffer (ZBP, format) follows
        // ZBUF_1's; its depth-write mask stays its own. `hle vehicles` / gsdraws: ctx2_fixes. `hle zbuf2 <hex>` writes ZBUF_2
        // (test), `hle ctx2 0|1` switches the fix at run time.
        std::atomic<int> s_ctx2Override{-1};
        std::atomic<uint64_t> s_zbuf2Poke{0}; // bit 63: pending
        std::atomic<uint64_t> s_ctx2Fixes{0};
        // a switch's value: the run-time one when set (0 / 1), else the environment's
        bool switchOn(const std::atomic<int> &live, bool env)
        {
            const int o = live.load(std::memory_order_relaxed);
            return o < 0 ? env : o != 0;
        }
        bool ctx2On()
        {
            static const bool env = sa_env::defaultOn("SA_CTX2_DEPTH");
            return switchOn(s_ctx2Override, env);
        }
        constexpr uint8_t kRegZbuf2 = 0x4F;
        void syncContext2Depth()
        {
            if (const uint64_t poke = s_zbuf2Poke.exchange(0, std::memory_order_relaxed))
                sa::gsreg::writeAD(kRegZbuf2, poke & ~(1ull << 63));
            if (!ctx2On())
                return;
            GS *gs = ps2hle::gs();
            if (!gs)
                return;
            constexpr uint64_t kBuffer = 0x0F0001FFull; // ZBP + PSM; bit 32 is ZMSK
            const uint64_t z1 = gs->getContextZbuf(0), z2 = gs->getContextZbuf(1);
            if ((z1 & kBuffer) == (z2 & kBuffer) || gs->getContextFrame(0).fbp != gs->getContextFrame(1).fbp)
                return;
            sa::gsreg::writeAD(kRegZbuf2, (z1 & kBuffer) | (z2 & (1ull << 32)));
            s_ctx2Fixes.fetch_add(1, std::memory_order_relaxed);
        }

        // [sa] SEETHRU2: how many batches each program sent where, and why (pathReport: `gsdraws` / `hle vehicles`, F9 state.txt).
        // A slot per (program, mesh start or continuation, result, reason text); the reason texts are literals, so the pointer is the key.
        struct PathSlot
        {
            std::atomic<const char *> why{nullptr};
            std::atomic<uint8_t> prog{0}, res{0}, cnt{0};
            std::atomic<uint64_t> batches{0}, verts{0};
        };
        constexpr int kPathSlots = 48;
        PathSlot s_path[kPathSlots];
        std::atomic<int> s_pathUsed{0};
        std::atomic<uint64_t> s_pathOverflow{0};
        std::mutex s_pathMutex; // taken only to claim a new slot
        std::atomic<int64_t> s_pathSinceNs{0};

        void countPath(Prog p, bool mscnt, Result r, const char *why, uint32_t verts)
        {
            const int used = s_pathUsed.load(std::memory_order_acquire);
            for (int i = 0; i < used; ++i)
            {
                PathSlot &s = s_path[i];
                if (s.why.load(std::memory_order_relaxed) == why && s.prog.load(std::memory_order_relaxed) == p &&
                    s.res.load(std::memory_order_relaxed) == r && s.cnt.load(std::memory_order_relaxed) == (mscnt ? 1 : 0))
                {
                    // one thread counts here at a time; a locked add waits for every store before it (6% of the render worker)
                    s.batches.store(s.batches.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
                    s.verts.store(s.verts.load(std::memory_order_relaxed) + verts, std::memory_order_relaxed);
                    return;
                }
            }
            std::lock_guard<std::mutex> lock(s_pathMutex);
            const int n = s_pathUsed.load(std::memory_order_relaxed);
            for (int i = used; i < n; ++i) // claimed by another thread meanwhile
            {
                PathSlot &s = s_path[i];
                if (s.why.load() == why && s.prog.load() == p && s.res.load() == r && s.cnt.load() == (mscnt ? 1 : 0))
                {
                    s.batches.fetch_add(1);
                    s.verts.fetch_add(verts);
                    return;
                }
            }
            if (n >= kPathSlots)
            {
                s_pathOverflow.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            PathSlot &s = s_path[n];
            s.why = why;
            s.prog = uint8_t(p);
            s.res = uint8_t(r);
            s.cnt = mscnt ? 1 : 0;
            s.batches = 1;
            s.verts = verts;
            s_pathUsed.store(n + 1, std::memory_order_release);
        }

        // one batch's vertices for the native draw: decoded, skinned (peds) and lit on the host. Two versions with the same
        // results bit for bit: shadeScalar, one vertex as written from the microcode, and shadeBatch, its rows at once.
        // SA_NATIVE_VEHICLES_SIMD=0 / `hle vehsimd 0`: the scalar one; =verify / `hle vehsimd 2`: both, compared.
        struct PointLight { int type; float col[3], pos[3], dir[3], invRad, rad, cone; };
        struct ShadeIn
        {
            const uint8_t *vd;
            uint32_t top, n;
            bool ped, lit;
            int nDir, nPs;
            const float (*ldir)[3], (*lcol)[3];
            const PointLight *pl;
            float amb[3];
            const float *scale; // data 1019
        };
        constexpr uint64_t batchKeySeed(uint32_t n) { return 1469598103934665603ull ^ (uint64_t(n) << 32); }

        inline void addPointLight(const PointLight &o, const RawVertex &v, float &r, float &g, float &b)
        {
            const float dx = o.pos[0] - v.x, dy = o.pos[1] - v.y, dz = o.pos[2] - v.z;
            const float d2 = dx * dx + dy * dy + dz * dz;
            const float invd = d2 > 0.0f ? 1.0f / std::sqrt(d2) : 0.0f;
            const float nd = std::fmax(v.nx * dx + v.ny * dy + v.nz * dz, 0.0f);
            const float att = invd - o.invRad; // vf12 * (vf04.w + Q), vf04.w = -1 / radius
            float k0 = 1.0f;
            if (o.type == 129)
            {
                const float cosd = (dx * o.dir[0] + dy * o.dir[1] + dz * o.dir[2]) * invd;
                if (o.cone - cosd < 0.0f)
                    k0 = 0.0f; // outside the cone: the VU branches past the add (MAC sign of vf20.w)
            }
            else if (o.type == 130)
            {
                const float cosd = (dx * o.dir[0] + dy * o.dir[1] + dz * o.dir[2]) * invd;
                k0 = std::fmax(o.cone * o.rad - o.rad * cosd, 0.0f);
            }
            r += std::fmax(o.col[0] * nd * att, 0.0f) * k0; // MAXx.xyz clamps each channel before the cone factor
            g += std::fmax(o.col[1] * nd * att, 0.0f) * k0;
            b += std::fmax(o.col[2] * nd * att, 0.0f) * k0;
        }

        uint64_t shadeScalar(const ShadeIn &in, RawVertex *rv, bool &skinBad)
        {
            const uint32_t n = in.n, top = in.top;
            const bool ped = in.ped;
            uint64_t batchKey = batchKeySeed(n);
        for (uint32_t i = 0; i < n; ++i)
        {
            const uint32_t a0 = ((top + 4 * i + 0) & 0x3FFu) * 16u;
            const uint32_t a1 = ((top + 4 * i + 1) & 0x3FFu) * 16u;
            const uint32_t a3 = ((top + 4 * i + (ped ? 2 : 3)) & 0x3FFu) * 16u; // ped: normal at +2, bone indices / weights at +3
            int32_t p[4], t[4], nn[4];
            std::memcpy(p, in.vd + a0, 16);
            batchKey = (batchKey ^ uint32_t(p[0])) * 1099511628211ull;
            batchKey = (batchKey ^ uint32_t(p[1])) * 1099511628211ull;
            batchKey = (batchKey ^ uint32_t(p[2])) * 1099511628211ull;
            std::memcpy(t, in.vd + a1, 16);
            std::memcpy(nn, in.vd + a3, 16);
            RawVertex &v = rv[i];
            v.x = float(p[0]) * (1.0f / 1024.0f);
            v.y = float(p[1]) * (1.0f / 1024.0f);
            v.z = float(p[2]) * (1.0f / 1024.0f);
            v.adc = p[3];
            v.u = float(t[0]) * (1.0f / 4096.0f);
            v.v = float(t[1]) * (1.0f / 4096.0f);
            v.u2 = float(t[2]) * (1.0f / 4096.0f);
            v.v2 = float(t[3]) * (1.0f / 4096.0f);
            v.nx = float(nn[0]) * 0.0078125f;
            v.ny = float(nn[1]) * 0.0078125f;
            v.nz = float(nn[2]) * 0.0078125f;
            if (ped)
            {
                // VU1 0x1e8..0x348: blend the 4 bone matrices (data[716 + idx .. 719 + idx]: columns x, y, z, translation) by the
                // weights, then pos' = T + C0 * x + C1 * y + C2 * z and n' = C0 * nx + C1 * ny + C2 * nz (no renormalisation).
                // q3 words: low bits = qword offset of the bone (VU ILW), the same word as a float = the weight.
                const uint32_t a4 = ((top + 4 * i + 3) & 0x3FFu) * 16u;
                uint32_t bw[4];
                std::memcpy(bw, in.vd + a4, 16);
                float C0[3] = {0, 0, 0}, C1[3] = {0, 0, 0}, C2[3] = {0, 0, 0}, T[3] = {0, 0, 0};
                for (int k = 0; k < 4; ++k)
                {
                    float w;
                    std::memcpy(&w, &bw[k], 4);
                    if (std::fabs(w) < 1e-30f)
                        continue; // unused slot (weight 0, index 0): its matrix may hold garbage; the VU's 0 * x = 0 (no NaN there)
                    // VU addressing: (716 + vi) & 0x3FF qwords; the index sits in the weight's low mantissa bits, the rest of the
                    // low 16 bits is mantissa noise that the 10-bit address wrap removes (idx is a multiple of 4)
                    const uint32_t base = (716u + bw[k]) & 0x3FFu;
                    const float *m0 = reinterpret_cast<const float *>(in.vd + ((base + 0) & 0x3FFu) * 16);
                    const float *m1 = reinterpret_cast<const float *>(in.vd + ((base + 1) & 0x3FFu) * 16);
                    const float *m2 = reinterpret_cast<const float *>(in.vd + ((base + 2) & 0x3FFu) * 16);
                    const float *m3 = reinterpret_cast<const float *>(in.vd + ((base + 3) & 0x3FFu) * 16);
                    for (int j = 0; j < 3; ++j)
                    {
                        C0[j] += w * m0[j]; C1[j] += w * m1[j]; C2[j] += w * m2[j]; T[j] += w * m3[j];
                    }
                }
                const float px = v.x, py = v.y, pz = v.z, qx = v.nx, qy = v.ny, qz = v.nz;
                v.x = T[0] + C0[0] * px + C1[0] * py + C2[0] * pz;
                v.y = T[1] + C0[1] * px + C1[1] * py + C2[1] * pz;
                v.z = T[2] + C0[2] * px + C1[2] * py + C2[2] * pz;
                v.nx = C0[0] * qx + C1[0] * qy + C2[0] * qz;
                v.ny = C0[1] * qx + C1[1] * qy + C2[1] * qz;
                v.nz = C0[2] * qx + C1[2] * qy + C2[2] * qz;
                if (!(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)))
                    skinBad = true;
            }
            float r = 0, g = 0, b = 0, a = 255.0f;
            if (in.lit)
            {
                for (int l = 0; l < in.nDir; ++l)
                {
                    float dot = v.nx * in.ldir[l][0] + v.ny * in.ldir[l][1] + v.nz * in.ldir[l][2];
                    if (dot < 0.0f)
                        dot = 0.0f;
                    r += in.lcol[l][0] * dot;
                    g += in.lcol[l][1] * dot;
                    b += in.lcol[l][2] * dot;
                }
                for (int l = 0; l < in.nPs; ++l)
                    addPointLight(in.pl[l], v, r, g, b);
                r += in.amb[0]; g += in.amb[1]; b += in.amb[2];
                r = std::fmin(r, 255.0f) * in.scale[0];
                g = std::fmin(g, 255.0f) * in.scale[1];
                b = std::fmin(b, 255.0f) * in.scale[2];
                a = std::fmin(a, 255.0f) * in.scale[3];
            }
            v.col[0] = toByte(r); v.col[1] = toByte(g); v.col[2] = toByte(b); v.col[3] = toByte(a);
        }
            return batchKey;
        }

        typedef float F4 __attribute__((vector_size(16)));
        typedef int32_t I4 __attribute__((vector_size(16)));
        inline F4 splat(float v) { return F4{v, v, v, v}; }
        inline F4 loadF4(const uint8_t *p)
        {
            F4 v;
            std::memcpy(&v, p, 16);
            return v;
        }
        inline F4 pickRows(I4 mask, F4 a, F4 b) { return F4((I4(a) & mask) | (I4(b) & ~mask)); }

        uint64_t shadeBatch(const ShadeIn &in, RawVertex *rv, bool &skinBad)
        {
            const uint32_t n = in.n;
            uint64_t key = batchKeySeed(n);
            // the directional lights four at a time: their object-space directions by component
            F4 lx[2] = {}, ly[2] = {}, lz[2] = {}, colour[kMaxDirCap];
            for (int l = 0; l < in.nDir; ++l)
            {
                lx[l >> 2][l & 3] = in.ldir[l][0];
                ly[l >> 2][l & 3] = in.ldir[l][1];
                lz[l >> 2][l & 3] = in.ldir[l][2];
                colour[l] = F4{in.lcol[l][0], in.lcol[l][1], in.lcol[l][2], 0.0f};
            }
            const F4 ambient = {in.amb[0], in.amb[1], in.amb[2], 0.0f}, full = splat(255.0f), zero = splat(0.0f);
            const F4 scale = {in.scale[0], in.scale[1], in.scale[2], in.scale[3]};
            const uint32_t normalAt = in.ped ? 2u : 3u; // ped: normal at +2, bone indices / weights at +3
            for (uint32_t i = 0; i < n; ++i)
            {
                const uint32_t at = in.top + 4u * i;
                I4 p, t, nn;
                std::memcpy(&p, in.vd + (at & 0x3FFu) * 16u, 16);
                std::memcpy(&t, in.vd + ((at + 1u) & 0x3FFu) * 16u, 16);
                std::memcpy(&nn, in.vd + ((at + normalAt) & 0x3FFu) * 16u, 16);
                key = (key ^ uint32_t(p[0])) * 1099511628211ull;
                key = (key ^ uint32_t(p[1])) * 1099511628211ull;
                key = (key ^ uint32_t(p[2])) * 1099511628211ull;
                RawVertex &v = rv[i];
                F4 pos = __builtin_convertvector(p, F4) * splat(1.0f / 1024.0f);
                const F4 uv = __builtin_convertvector(t, F4) * splat(1.0f / 4096.0f);
                F4 normal = __builtin_convertvector(nn, F4) * splat(0.0078125f);
                if (in.ped) // (the blend of shadeScalar)
                {
                    uint32_t bw[4];
                    std::memcpy(bw, in.vd + ((at + 3u) & 0x3FFu) * 16u, 16);
                    F4 c0 = zero, c1 = zero, c2 = zero, tr = zero;
                    for (int b = 0; b < 4; ++b)
                    {
                        float w;
                        std::memcpy(&w, &bw[b], 4);
                        if (std::fabs(w) < 1e-30f)
                            continue;
                        const uint32_t base = (716u + bw[b]) & 0x3FFu;
                        const F4 weight = splat(w);
                        c0 += weight * loadF4(in.vd + base * 16u);
                        c1 += weight * loadF4(in.vd + ((base + 1u) & 0x3FFu) * 16u);
                        c2 += weight * loadF4(in.vd + ((base + 2u) & 0x3FFu) * 16u);
                        tr += weight * loadF4(in.vd + ((base + 3u) & 0x3FFu) * 16u);
                    }
                    const F4 px = splat(pos[0]), py = splat(pos[1]), pz = splat(pos[2]);
                    const F4 qx = splat(normal[0]), qy = splat(normal[1]), qz = splat(normal[2]);
                    pos = tr + c0 * px + c1 * py + c2 * pz;
                    normal = c0 * qx + c1 * qy + c2 * qz;
                    if (!(std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2])))
                        skinBad = true;
                }
                std::memcpy(&v.x, &pos, 16);
                v.adc = p[3];
                std::memcpy(&v.u, &uv, 16);
                std::memcpy(&v.nx, &normal, 16); // (its fourth lane is the colour's place, written below)
                F4 c = {0.0f, 0.0f, 0.0f, 255.0f};
                if (in.lit)
                {
                    const F4 nx = splat(normal[0]), ny = splat(normal[1]), nz = splat(normal[2]);
                    for (int l = 0; l < in.nDir; l += 4)
                    {
                        F4 dot = nx * lx[l >> 2] + ny * ly[l >> 2] + nz * lz[l >> 2];
                        dot = pickRows(dot < zero, zero, dot);
                        const int end = in.nDir - l < 4 ? in.nDir - l : 4;
                        for (int k = 0; k < end; ++k)
                            c += colour[l + k] * splat(dot[k]);
                    }
                    if (in.nPs)
                    {
                        float r = c[0], g = c[1], b = c[2];
                        for (int l = 0; l < in.nPs; ++l)
                            addPointLight(in.pl[l], v, r, g, b);
                        c = F4{r, g, b, 255.0f};
                    }
                    c += ambient;
                    c[3] = 255.0f; // (0 * an infinite dot)
                    c = pickRows(c < full, c, full) * scale;
                }
                // toByte: 0 at or below 0, 255 at or above it, else truncated
                c = pickRows(c > zero, c, zero);
                c = pickRows(c < full, c, full);
                const I4 bytes = __builtin_convertvector(c, I4);
                for (int k = 0; k < 4; ++k)
                    v.col[k] = static_cast<uint8_t>(bytes[k]);
            }
            return key;
        }

        std::atomic<int> s_clipOverride{-1};
        sa_env::CompareSwitch s_shadeSwitch{"SA_NATIVE_VEHICLES_SIMD"}; // 0 scalar, 1 rows, 2 rows compared with scalar
        std::atomic<uint64_t> s_shadeChecked{0}, s_shadeDiffer{0};
        bool vehicleClipOn()
        {
            // off: where a car is cut, its shine differs from the VU1's by up to ~8 of 255 (the program rounds at the cut)
            static const bool env = sa_env::defaultOn("SA_NATIVE_VEHICLES_CLIP");
            return switchOn(s_clipOverride, env);
        }
        void verifyShade(const ShadeIn &in, const std::vector<RawVertex> &rv, bool skinBad, uint64_t key)
        {
            static thread_local std::vector<RawVertex> want;
            want.resize(in.n);
            bool bad = false;
            const uint64_t wantKey = shadeScalar(in, want.data(), bad);
            bool same = wantKey == key && bad == skinBad;
            if (!bad) // (a batch with broken bones goes to the VU1 whole)
                for (uint32_t i = 0; i < in.n && same; ++i)
                    same = std::memcmp(&rv[i], &want[i], sizeof(RawVertex)) == 0;
            const uint64_t checked = s_shadeChecked.fetch_add(1) + 1;
            if (!same && s_shadeDiffer.fetch_add(1) < 8)
                std::fprintf(stderr, "[sa-vshade] batch differs: %s n %u lights %d + %d\n", in.ped ? "ped" : "car", in.n, in.nDir, in.nPs);
            if (checked % 200000u == 0u)
                std::fprintf(stderr, "[sa-vshade] %llu batches checked, %llu differ\n", (unsigned long long)checked,
                             (unsigned long long)s_shadeDiffer.load());
        }

        // The ped back-face pass (handleBatch), four triangles at a time: the same products and sums in the same order
        void cullBackFaces(std::vector<RawVertex> &rv, const float *k)
        {
            static thread_local std::vector<float> rows;
            const uint32_t n = static_cast<uint32_t>(rv.size()), stride = n + 8u;
            rows.resize(size_t(stride) * 3u);
            float *const X = rows.data(), *const Y = X + stride, *const W = Y + stride;
            const F4 one = splat(1.0f);
            auto load = [](const float *p) { return loadF4(reinterpret_cast<const uint8_t *>(p)); };
            for (uint32_t i = 0; i < n; i += 4u)
            {
                const RawVertex &a = rv[i], &b = rv[std::min(i + 1u, n - 1u)], &c = rv[std::min(i + 2u, n - 1u)], &d = rv[std::min(i + 3u, n - 1u)];
                const F4 x = {a.x, b.x, c.x, d.x}, y = {a.y, b.y, c.y, d.y}, z = {a.z, b.z, c.z, d.z};
                const F4 hx = splat(k[0]) * x + splat(k[4]) * y + splat(k[8]) * z + splat(k[12]) + one;
                const F4 hy = splat(k[1]) * x + splat(k[5]) * y + splat(k[9]) * z + splat(k[13]) + one;
                const F4 hw = splat(k[3]) * x + splat(k[7]) * y + splat(k[11]) * z + splat(k[15]);
                std::memcpy(X + i, &hx, 16);
                std::memcpy(Y + i, &hy, 16);
                std::memcpy(W + i, &hw, 16);
            }
            for (uint32_t j = n; j < n + 4u; ++j) // read by the last group, never used
                X[j] = Y[j] = W[j] = 0.0f;
            const F4 zero = splat(0.0f);
            const I4 even = {0x8000, 0, 0x8000, 0}, odd = {0, 0x8000, 0, 0x8000};
            for (uint32_t i = 2; i < n; i += 4u)
            {
                const F4 a0 = load(X + i - 2), a1 = load(Y + i - 2), a2 = load(W + i - 2);
                const F4 b0 = load(X + i - 1), b1 = load(Y + i - 1), b2 = load(W + i - 1);
                const F4 c0 = load(X + i), c1 = load(Y + i), c2 = load(W + i);
                const F4 det = a0 * (b1 * c2 - b2 * c1) - a1 * (b0 * c2 - b2 * c0) + a2 * (b0 * c1 - b1 * c0); // core::vu1win::stripDet
                const I4 cull = ((det > zero) & even) | ((det < zero) & odd);
                const uint32_t end = std::min(4u, n - i);
                for (uint32_t j = 0; j < end; ++j)
                    rv[i + j].adc |= cull[j];
            }
        }

        // returns RES_*; reason text in s_why
        Result handleBatch(const ps2hle::MscalContext &c, Prog prog, bool meshNative, bool &startsNative)
        {
            // [sa] the native vehicle and ped paths are on by default; only an explicit 0 switches one off (debug)
            static const bool s_onVeh = sa_env::defaultOn("SA_NATIVE_VEHICLES");
            static const bool s_onPed = sa_env::defaultOn("SA_NATIVE_PEDS");
            const bool s_on = (prog == P_DD4C) ? (s_onPed || sa_env::nonZero("SA_NATIVE_PEDS_VERIFY")) : s_onVeh;
            const bool ped = prog == P_DD4C;
            static const bool s_verifyPed = sa_env::nonZero("SA_NATIVE_PEDS_VERIFY");
            const bool verify = ped && s_verifyPed;
            static const bool s_noEnv = sa_env::nonZero("SA_NATIVE_VEHICLES_NOENV"); // debug: ce54 env pass not drawn
            s_why = "";
            startsNative = false;
            if (!s_on)
            {
                s_why = "off";
                return RES_VU1;
            }
            // A/B in one run (tests): SA_NATIVE_VEHICLES_TOGGLE=<file>; looked at at a mesh start (MSCAL) only
            if (!c.isMscnt)
            {
                static const char *toggleV = sa_env::rawValue("SA_NATIVE_VEHICLES_TOGGLE");
                static const char *toggleP = sa_env::rawValue("SA_NATIVE_PEDS_TOGGLE");
                static bool s_offA[2] = {false, false};
                static uint32_t s_nA[2] = {0, 0};
                const int ti = ped ? 1 : 0;
                const char *toggle = ped ? toggleP : toggleV;
                bool &s_off = s_offA[ti];
                if (toggle && toggle[0] && (++s_nA[ti] & 15u) == 0u)
                {
                    FILE *f = std::fopen(toggle, "rb");
                    s_off = f != nullptr;
                    if (f)
                        std::fclose(f);
                }
                if (toggle && toggle[0] && s_off)
                {
                    s_why = "toggle";
                    return RES_VU1;
                }
            }
            else if (!meshNative && !verify)
            {
                s_why = "mesh on vu1";
                return RES_VU1;
            }

            uint32_t d1023[4], d969[4];
            std::memcpy(d1023, c.vuData + 1023 * 16, 16);
            std::memcpy(d969, c.vuData + 969 * 16, 16);
            const uint32_t mode = d1023[0];
            const uint32_t n = c.itop;
            if (n == 0)
            {
                s_why = "itop 0";
                return c.isMscnt ? RES_DROP : RES_VU1;
            }
            auto fail = [&](const char *why) { s_why = why; return c.isMscnt ? RES_DROP : RES_VU1; };
            // [sa] ped clip loops (mode&2): 0x1888 variant (mode&8, !mode&4) = the world's 0xfe8, GPU clipping; the others stay on VU1
            static const bool s_pedClip = sa_env::defaultOn("SA_NATIVE_PEDS_CLIP");
            static const bool s_pedCull = sa_env::defaultOn("SA_NATIVE_PEDS_CULL");
            const bool clipLoop = (mode & 2u) != 0;
            // [sa] car clip loops, the variant with the clipper (mode&8, !mode&4: ce54 0x1520, da89 0x13d0 - the world's 0xfe8 and the
            // peds' 0x1888): the same strip, fog always, the extra passes over the clipped triangles. The GPU clips instead, in every
            // pass. Every car close to the camera or at the picture's edge took the microcode for it (a quarter of the render
            // worker's work in a busy street). On by default (vehicleClipOn, the user 2026-12-17); SA_NATIVE_VEHICLES_CLIP=0 / `hle vehclip 0`.
            const bool carClip = clipLoop && !ped && (mode & 12u) == 8u && vehicleClipOn();
            // mode&2 && !mode&8 && !mode&4 (VU1 0x2210): no clipper, triangles that touch the guard band / near / far are dropped (ADC)
            if (clipLoop && !carClip && !(ped && s_pedClip && (mode & 4u) == 0))
                return fail("mode&2 clip loop");
            if (ped && (mode & 4u) != 0 && !clipLoop && s_pedCull)
                return fail("mode&4 triangle list");
            // ce54 extra passes, selected by data[969].w: the EE flag (bit0 env A, bit2 spec B, flag 2 / 6: env C instead of A) or the
            // loop address the VU1 setup block stored (1505 / 1507 / 1517 / 1527 / 1537 / 1557)
            bool passA = false, passB = false, passC = false;
            if (prog == P_CE54)
            {
                const int f = ce54PassFlags(d969[3]); // [sa] CARSHINE: the decode shared with sa_moddraw.cpp
                if (f < 0)
                    return fail("ce54 pass flag");
                passB = ce54Spec(f);
                passA = ce54EnvA(f);
                passC = ce54EnvC(f); // flag 2 / 6
            }
            if (n > 400)
                return fail("itop>400");
            static const char *s_fake = sa_env::rawValue("SA_NATIVE_PEDS_FAKELIGHT");
            if (verify && s_fake && s_fake[0])
            {
                uint32_t t0;
                std::memcpy(&t0, c.vuData + 980 * 16 + 12, 4);
                if (t0 != 0)
                    injectFakeLights(c.vuData, s_fake);
            }
            const Lights L = readLights(c.vuData);
            static const bool s_pedLights = sa_env::defaultOn("SA_NATIVE_PEDS_PLIGHTS");
            if (L.unsupported)
                return fail("light list"); // more directional / point lights than the native path takes
            if (L.nPs && !(ped && s_pedLights))
                return fail("point/spot light");

            const uint32_t top = c.top & 0x3FFu;
            if (((top + 4 * n) & 0x3FFu) < top && top + 4 * n > 0x400u)
                return fail("wraps vu mem");

            const float *d976 = core::vu1win::vuRow(c.vuData, 976);
            const float *d977 = core::vu1win::vuRow(c.vuData, 977);
            const float *d978 = core::vu1win::vuRow(c.vuData, 978);
            const float *d1019 = core::vu1win::vuRow(c.vuData, 1019);
            const float *d1020 = core::vu1win::vuRow(c.vuData, 1020);

            // light directions into object space: Lobj = -(row0 * s * dx + row1 * s * dy + row2 * s * dz)
            const float s = d976[3];
            float ldir[kMaxDir][3], lcol[kMaxDir][3];
            {
                int q = 980, li = 0;
                for (int k = 0; k < 12 && li < L.nDir; ++k)
                {
                    uint32_t t;
                    std::memcpy(&t, c.vuData + q * 16 + 12, 4);
                    if (t == 1)
                    {
                        float col[4], dr[4];
                        std::memcpy(col, c.vuData + q * 16, 16);
                        std::memcpy(dr, c.vuData + (q + 1) * 16, 16);
                        for (int i = 0; i < 3; ++i)
                        {
                            const float lo = (d976[i] * s) * dr[0] + (d977[i] * s) * dr[1] + (d978[i] * s) * dr[2];
                            ldir[li][i] = -lo;
                            lcol[li][i] = col[i] * d1020[2];
                        }
                        ++li;
                        q += 2;
                    }
                    else if (t == 2)
                        q += 1;
                    else
                        break;
                }
            }
            // point / spot lights (VU1 0x690 / 0x920 / 0xc38): position into object space (same rows as the directional, plus data[979]),
            // direction rotated (no negate), radius * s
            const float *d979 = core::vu1win::vuRow(c.vuData, 979);
            PointLight pl[6];
            for (int l = 0; l < L.nPs; ++l)
            {
                const auto &P = L.ps[l];
                auto &o = pl[l];
                o.type = P.type;
                for (int i = 0; i < 3; ++i)
                {
                    o.col[i] = P.col[i] * d1020[2];
                    o.pos[i] = (d976[i] * s) * P.pos[0] + (d977[i] * s) * P.pos[1] + (d978[i] * s) * P.pos[2] + d979[i];
                    o.dir[i] = (d976[i] * s) * P.dir[0] + (d977[i] * s) * P.dir[1] + (d978[i] * s) * P.dir[2];
                }
                o.rad = P.rad * s;
                o.invRad = 1.0f / o.rad;
                o.cone = P.cone;
            }
            const float amb0 = L.amb[0] * d1020[0], amb1 = L.amb[1] * d1020[0], amb2 = L.amb[2] * d1020[0];

            static thread_local std::vector<RawVertex> rv;
            rv.resize(n);
            ShadeIn in;
            in.vd = c.vuData; in.top = top; in.n = n; in.ped = ped; in.lit = L.any;
            in.nDir = L.nDir; in.ldir = ldir; in.lcol = lcol;
            in.nPs = L.nPs; in.pl = pl;
            in.amb[0] = amb0; in.amb[1] = amb1; in.amb[2] = amb2;
            in.scale = d1019;
            bool skinBad = false;
            const int shade = s_shadeSwitch.mode();
            const uint64_t batchKey = shade != 0 ? shadeBatch(in, rv.data(), skinBad) : shadeScalar(in, rv.data(), skinBad);
            if (shade == 2)
                verifyShade(in, rv, skinBad, batchKey);

            t_batchKey = batchKey;
            if (skinBad)
            {
                static int s_dbg = 0;
                if (sa_env::nonZero("SA_NATIVE_PEDS_DEBUG") && s_dbg++ < 6)
                {
                    uint32_t bw[4], pp[4], nn2[4];
                    for (uint32_t i = 0; i < n && i < 3; ++i)
                    {
                        std::memcpy(bw, c.vuData + ((top + 4 * i + 3) & 0x3FFu) * 16u, 16);
                        std::memcpy(pp, c.vuData + ((top + 4 * i + 0) & 0x3FFu) * 16u, 16);
                        std::memcpy(nn2, c.vuData + ((top + 4 * i + 2) & 0x3FFu) * 16u, 16);
                        std::fprintf(stderr, "[sa-pdbg] n=%u top=%u v%u bw=%08x %08x %08x %08x pos=%d %d %d n=%d %d %d\n", n, top, i, bw[0], bw[1], bw[2], bw[3],
                                     (int)pp[0], (int)pp[1], (int)pp[2], (int)nn2[0], (int)nn2[1], (int)nn2[2]);
                    }
                }
                return fail("bad bone data");
            }

            // GS window matrix, folded as in sa_hle_world.cpp (VU1 setup 0x00..0x138)
            float k[16];
            const core::vu1win::Setup win = core::vu1win::windowFromData(c.vuData, k);
            const float *clipZW = win.clipZW;
            const float ox = win.ox;
            const float oy = win.oy;
            const bool fog = clipLoop || (mode & 1u) != 0; // the clip loops' output routine (0x2f48) always writes the fog

            // [sa] ped back-face pass (VU1 0x1270..0x1418, strip variant; the pre-pass runs for every ped batch): for the strip triangle
            // (i-2, i-1, i) the homogeneous (x, y, w) determinant: even i culled when > 0, odd i when < 0 (as the world's 0x770); the
            // flag is ORed into vertex i's ADC word. The VU adds 1.0 to the xy translation (ADDw.xy vf05 = vf31.xy + 1)
            static thread_local std::vector<float> dbgDet, dbgMag; // verify mode only
            static thread_local std::vector<int32_t> inAdc; // the vertex's own adc word, before the cull / clip passes (diagnostics)
            if (verify)
            {
                dbgDet.assign(n, 0.0f); dbgMag.assign(n, 0.0f);
                inAdc.resize(n);
                for (uint32_t i = 0; i < n; ++i)
                    inAdc[i] = rv[i].adc;
            }
            const int stripHow = s_stripSwitch.mode();
            static thread_local std::vector<RawVertex> quickCull; // s_stripSwitch 2: the quick pass's result
            if (ped && s_pedCull && n >= 3 && !verify && stripHow != 0)
            {
                if (stripHow == 2)
                    quickCull = rv;
                cullBackFaces(stripHow == 2 ? quickCull : rv, k);
            }
            if (ped && s_pedCull && n >= 3 && (verify || stripHow != 1))
            {
                static thread_local std::vector<float> hv;
                hv.resize(n * 3);
                for (uint32_t i = 0; i < n; ++i)
                {
                    core::vu1win::homXYW(k, rv[i].x, rv[i].y, rv[i].z, &hv[i * 3]);
                    hv[i * 3 + 0] += 1.0f;
                    hv[i * 3 + 1] += 1.0f;
                }
                for (uint32_t i = 2; i < n; ++i)
                {
                    const float *a = &hv[(i - 2) * 3], *b = &hv[(i - 1) * 3], *cc = &hv[i * 3];
                    const float det = core::vu1win::stripDet(a, b, cc);
                    if ((i & 1u) == 0u ? (det > 0.0f) : (det < 0.0f))
                        rv[i].adc |= 0x8000;
                    if (!verify)
                        continue;
                    dbgDet[i] = det;
                    dbgMag[i] = std::fabs(a[0] * b[1] * cc[2]) + std::fabs(a[2] * b[0] * cc[1]) + std::fabs(a[1] * b[2] * cc[0]);
                }
                if (stripHow == 2 && !verify)
                    countStripCheck(std::memcmp(rv.data(), quickCull.data(), n * sizeof(RawVertex)) == 0, "back-face pass", n);
            }
            if (clipLoop && (mode & 8u) == 0)
            {
                // 0x2210 loop: CLIPw of (x * d1021.y, y * d1022.y, d1021.z + d1022.z * w) against w for the three vertices of each strip
                // triangle (the window matrix without the offset); any flag drops the triangle (ADC on vertex i)
                const float *c1021 = core::vu1win::vuRow(c.vuData, 1021);
                const float *c1022 = core::vu1win::vuRow(c.vuData, 1022);
                static thread_local std::vector<uint8_t> out;
                out.assign(n, 0);
                for (uint32_t i = 0; i < n; ++i)
                {
                    float X = k[0] * rv[i].x + k[4] * rv[i].y + k[8] * rv[i].z + k[12];
                    float Y = k[1] * rv[i].x + k[5] * rv[i].y + k[9] * rv[i].z + k[13];
                    const float W = k[3] * rv[i].x + k[7] * rv[i].y + k[11] * rv[i].z + k[15];
                    X -= ox * W; Y -= oy * W;
                    const float Z = c1021[2] + c1022[2] * W;
                    X *= c1021[1]; Y *= c1022[1];
                    out[i] = (std::fabs(X) > std::fabs(W) || std::fabs(Y) > std::fabs(W) || std::fabs(Z) > std::fabs(W)) ? 1 : 0; // CLIPw compares against +-|w|
                }
                for (uint32_t i = 2; i < n; ++i)
                    if (out[i] | out[i - 1] | out[i - 2])
                        rv[i].adc |= 0x8000;
            }
            float clipRows[16];
            if (clipLoop && (mode & 8u) != 0)
            {
                // C.z = d1021.z + d1022.z * w against +-w (near w = 0.1, far w = 400): the clip-test rows of the VcsWorld constants
                for (int r = 0; r < 4; ++r)
                {
                    clipRows[r * 4 + 0] = 0.0f; clipRows[r * 4 + 1] = 0.0f;
                }
                core::vu1win::clipRowsZW(clipRows, c.vuData, k);
            }

            const uint32_t stateQ = (prog == P_CE54) ? 963u : 973u;
            const uint64_t prim0 = core::vu1win::primOf(c.vuData);

            if (verify && clipLoop)
            {
                s_why = "verify (clip loop: not compared)";
                return RES_VU1;
            }
            if (verify)
            {
                // expected VU1 output (0x1440 / 0x1660 loops): ST = (u, v) / w, colour bytes, XYZ = window position * 16
                s_ver.pending = true;
                s_ver.lmask = 0;
                for (int l = 0; l < L.nPs; ++l)
                    s_ver.lmask |= 1u << (L.ps[l].type - 128);
                s_ver.n = n;
                s_ver.v.resize(n);
                for (uint32_t i = 0; i < n; ++i)
                {
                    float S[4];
                    for (int cc = 0; cc < 4; ++cc)
                        S[cc] = k[0 * 4 + cc] * rv[i].x + k[1 * 4 + cc] * rv[i].y + k[2 * 4 + cc] * rv[i].z + k[3 * 4 + cc];
                    const float q = 1.0f / S[3];
                    auto &e = s_ver.v[i];
                    e.sx = int32_t(S[0] * q * 16.0f);
                    e.sy = int32_t(S[1] * q * 16.0f);
                    e.sz = int32_t(S[2] * q * 16.0f);
                    e.s = rv[i].u * q;
                    e.t = rv[i].v * q;
                    std::memcpy(e.col, rv[i].col, 4);
                    e.adc = rv[i].adc != 0;
                    e.rawAdc = inAdc[i]; e.det = dbgDet[i]; e.mag = dbgMag[i];
                }
                uint8_t *vd = c.vuData;
                std::memset(vd + 384 * 16, 0, 4); // clear the two output tags: the buffer the VU1 fills next is the one that changes
                std::memset(vd + 552 * 16, 0, 4);
                s_why = "verify";
                return RES_VU1;
            }
            if (!ped) // the ped program kicks no state packet of its own (its GS state comes in over PATH2)
                sendGifState(stateQ, c.vuData);
            const float *const rowsOrNull = (clipLoop && (mode & 8u) != 0) ? clipRows : nullptr;
            if (!submitStrip(c, rv, k, prim0, fog, clipZW, nullptr, 0, nullptr, rowsOrNull))
                return fail("submit failed");

            if (passA || passC)
            {
                if (!s_noEnv)
                {
                    const float *d972 = core::vu1win::vuRow(c.vuData, 972);
                    const float *d973 = core::vu1win::vuRow(c.vuData, 973);
                    const float *d974 = core::vu1win::vuRow(c.vuData, 974);
                    const float *d975 = core::vu1win::vuRow(c.vuData, 975);
                    static thread_local std::vector<float> uv;
                    uv.resize(n * 2);
                    for (uint32_t i = 0; i < n; ++i)
                    {
                        const float ur = d972[0] * rv[i].nx + d973[0] * rv[i].ny + d974[0] * rv[i].nz;
                        const float vr = d972[1] * rv[i].nx + d973[1] * rv[i].ny + d974[1] * rv[i].nz;
                        if (passA)
                        {
                            uv[i * 2 + 0] = (ur - d975[0]) * (-d975[2]);
                            uv[i * 2 + 1] = (vr - d975[1]) * (-d975[3]);
                        }
                        else // pass C (0x3350): the vertex's second uv pair (slot 1 z, w) offsets the lookup
                        {
                            uv[i * 2 + 0] = ((ur - d975[0]) + rv[i].u2) * (-d975[2]);
                            uv[i * 2 + 1] = (rv[i].v2 + (vr - d975[1]) * d975[1]) * (-d975[3]);
                        }
                    }
                    // colour: min(192 * d973.w * d974.w, 255) rgb, alpha FTOI0(0.33) = 0
                    const uint8_t eb = toByte(std::fmin(192.0f * d973[3] * d974[3], 255.0f));
                    const uint8_t ec[4] = {eb, eb, eb, 0};
                    uint32_t d967[4];
                    std::memcpy(d967, c.vuData + 967 * 16, 16);
                    const uint64_t prim1 = (((uint64_t)d967[0] | ((uint64_t)d967[1] << 32)) >> 47) & 0x7FFu;
                    sendGifState(960u, c.vuData);
                    if (!submitStrip(c, rv, k, prim1, fog, clipZW, &uv, packCol(ec), nullptr, rowsOrNull))
                        return fail("submit env failed");
                }
            }
            if (passB && !s_noEnv)
            {
                // pass B (0x35a8): highlight lookup from the light direction data[971]
                const float *d968 = core::vu1win::vuRow(c.vuData, 968);
                const float *d969f = core::vu1win::vuRow(c.vuData, 969);
                const float *d970 = core::vu1win::vuRow(c.vuData, 970);
                const float *d971 = core::vu1win::vuRow(c.vuData, 971);
                const float *d973 = core::vu1win::vuRow(c.vuData, 973);
                static thread_local std::vector<float> uv;
                static thread_local std::vector<uint32_t> cols;
                uv.resize(n * 2);
                cols.resize(n);
                const uint8_t sc = toByte(std::fmin(96.0f * d973[3] * d968[3], 255.0f));
                for (uint32_t i = 0; i < n; ++i)
                {
                    const float nwx = d968[0] * rv[i].nx + d969f[0] * rv[i].ny + d970[0] * rv[i].nz;
                    const float nwy = d968[1] * rv[i].nx + d969f[1] * rv[i].ny + d970[1] * rv[i].nz;
                    const float nwz = d968[2] * rv[i].nx + d969f[2] * rv[i].ny + d970[2] * rv[i].nz;
                    const float dot = nwx * d971[0] + nwy * d971[1] + nwz * d971[2];
                    uv[i * 2 + 0] = (d971[0] + 1.0f) * 0.5f - nwx * dot;
                    uv[i * 2 + 1] = (d971[1] + 1.0f) * 0.5f - nwy * dot;
                    const float wh = k[3] * rv[i].x + k[7] * rv[i].y + k[11] * rv[i].z + k[15];
                    const float q = 1.0f / (carClip ? std::fabs(wh) : wh); // (behind the camera: the clipped edge's side of the sign)
                    const float zres = (d971[2] * 0.5f - nwz * dot) * q; // MSUBz.z: its sign flag (FMAND mask 0x20) picks the lit vertices
                    if (zres < 0.0f)
                    {
                        const uint8_t cc[4] = {sc, sc, sc, rv[i].col[3]};
                        cols[i] = packCol(cc);
                    }
                    else
                        cols[i] = 0u;
                }
                uint32_t d967[4];
                std::memcpy(d967, c.vuData + 967 * 16, 16);
                const uint64_t prim1 = (((uint64_t)d967[0] | ((uint64_t)d967[1] << 32)) >> 47) & 0x7FFu;
                sendGifState(957u, c.vuData);
                if (!submitStrip(c, rv, k, prim1, fog, clipZW, &uv, 0u, &cols, rowsOrNull))
                    return fail("submit spec failed");
            }
            startsNative = true;
            return RES_NATIVE;
        }
    }

    void afterMscal(const ps2hle::MscalContext &c)
    {
        if (!s_ver.pending || !c.vuData)
            return;
        s_ver.pending = false;
        const uint32_t top0 = c.top & 0x3FFu;
        static uint64_t s_batches = 0, s_verts = 0, s_noBuf = 0, s_colBad = 0, s_posBad = 0, s_stBad = 0, s_adcBad = 0, s_adcVuOnly = 0, s_adcNatOnly = 0, s_adcRaw = 0, s_adcDegen = 0, s_colBadMask[8] = {}, s_vertsMask[8] = {}, s_colBig[8] = {};
        static int s_maxCol = 0, s_maxPos = 0;
        static double s_maxSt = 0;
        const uint8_t *vd = c.vuData;
        const uint32_t bufs[2] = {384, 552};
        int hit = -1;
        for (int b = 0; b < 2; ++b)
        {
            uint32_t w0;
            std::memcpy(&w0, vd + bufs[b] * 16, 4);
            if (w0 != 0 && (w0 & 0x7FFFu) == s_ver.n)
                hit = b;
        }
        ++s_batches;
        if (hit < 0)
        {
            ++s_noBuf;
        }
        else
        {
            const uint8_t *base = vd + bufs[hit] * 16;
            for (uint32_t i = 0; i < s_ver.n; ++i)
            {
                float st[4];
                int32_t col[4], xyz[4];
                std::memcpy(st, base + (1 + 3 * i) * 16, 16);
                std::memcpy(col, base + (2 + 3 * i) * 16, 16);
                std::memcpy(xyz, base + (3 + 3 * i) * 16, 16);
                const auto &e = s_ver.v[i];
                ++s_verts;
                int cd = 0;
                for (int j = 0; j < 4; ++j)
                    cd = std::max(cd, std::abs(col[j] - int(e.col[j])));
                const int pd = std::max(std::abs(xyz[0] - e.sx), std::max(std::abs(xyz[1] - e.sy), std::abs(xyz[2] - e.sz) / 64));
                const double sd = std::max(std::fabs(st[0] - e.s), std::fabs(st[1] - e.t));
                s_maxCol = std::max(s_maxCol, cd);
                s_maxPos = std::max(s_maxPos, pd);
                s_maxSt = std::max(s_maxSt, sd);
                if (cd > 1)
                {
                    ++s_colBad; ++s_colBadMask[s_ver.lmask & 7u];
                    if (cd > 8) ++s_colBig[s_ver.lmask & 7u];
                    static int s_dbgC = 0;
                    if (sa_env::nonZero("SA_NATIVE_PEDS_DEBUG") && s_dbgC++ < 30)
                        std::fprintf(stderr, "[sa-pdbg] col mask=%u i=%u/%u native %d %d %d %d vu %d %d %d %d\n", s_ver.lmask, i, s_ver.n, e.col[0], e.col[1], e.col[2], e.col[3], col[0], col[1], col[2], col[3]);
                }
                ++s_vertsMask[s_ver.lmask & 7u];
                if (pd > 2) ++s_posBad;
                if (sd > 0.002) ++s_stBad;
                if ((((xyz[3] & 0x8000) != 0) ? 1 : 0) != e.adc) { if (e.mag > 0.0f && std::fabs(e.det) <= 1e-6f * e.mag) ++s_adcDegen; else { ++s_adcBad; if (e.adc) ++s_adcNatOnly; else ++s_adcVuOnly; } } // sign of a (near) zero-area triangle is rounding noise // w = F << 4 | ADC (bit 15)
                if (e.rawAdc != 0) ++s_adcRaw;
                static int s_dbgB = 0;
                if (sa_env::nonZero("SA_NATIVE_PEDS_DEBUG") && s_dbgB < 40 && s_batches > 5000) { ++s_dbgB; std::fprintf(stderr, "[sa-pdbg] w=%08x adc=%d i=%u/%u\n", (unsigned)xyz[3], e.adc, i, s_ver.n); }
                static int s_dbgA = 0;
                if (sa_env::nonZero("SA_NATIVE_PEDS_DEBUG") && s_dbgA < 24 && ((((xyz[3] & 0x8000) != 0) ? 1 : 0) != e.adc)) { ++s_dbgA; { int32_t slot0[4]; std::memcpy(slot0, vd + ((top0 + 4 * i) & 0x3FFu) * 16, 16); std::fprintf(stderr, "[sa-pdbg] adc vu w=%08x native adc=%d raw=%08x i=%u n=%u det=%g mag=%g\n", (unsigned)xyz[3], e.adc, (unsigned)e.rawAdc, i, s_ver.n, e.det, e.mag); } }
            }
        }
        if (hit >= 0 && sa_env::nonZero("SA_NATIVE_PEDS_DEBUG") && s_batches > 3000 && s_batches < 3010)
        {
            std::string a1, a2;
            for (uint32_t i = 0; i < s_ver.n; ++i)
            {
                int32_t xyz[4];
                std::memcpy(xyz, vd + bufs[hit] * 16 + (3 + 3 * i) * 16, 16);
                a1 += s_ver.v[i].adc ? '1' : '0';
                a2 += (xyz[3] & 0x8000) ? '1' : '0';
            }
            std::fprintf(stderr, "[sa-pdbg] batch %llu n=%u\n  native %s\n  vu     %s\n", (unsigned long long)s_batches, s_ver.n, a1.c_str(), a2.c_str());
        }
        if ((s_batches % 2000) == 0 && (s_colBadMask[1] + s_colBadMask[2] + s_colBadMask[4] + s_vertsMask[1] + s_vertsMask[2] + s_vertsMask[4] + s_vertsMask[3] + s_vertsMask[5] + s_vertsMask[6] + s_vertsMask[7]) != 0)
            std::fprintf(stderr, "[sa-pverify] lights (fake / real) by type mask 1=point 2=spot 4=soft spot: verts / col>1 (col>8 total %llu): none %llu/%llu, point %llu/%llu, spot %llu/%llu, soft %llu/%llu, mixed %llu/%llu\n",
                         (unsigned long long)(s_colBig[1] + s_colBig[2] + s_colBig[4]),
                         (unsigned long long)s_vertsMask[0], (unsigned long long)s_colBadMask[0], (unsigned long long)s_vertsMask[1], (unsigned long long)s_colBadMask[1], (unsigned long long)s_vertsMask[2], (unsigned long long)s_colBadMask[2],
                         (unsigned long long)s_vertsMask[4], (unsigned long long)s_colBadMask[4],
                         (unsigned long long)(s_vertsMask[3] + s_vertsMask[5] + s_vertsMask[6] + s_vertsMask[7]), (unsigned long long)(s_colBadMask[3] + s_colBadMask[5] + s_colBadMask[6] + s_colBadMask[7]));
        if ((s_batches % 2000) == 0)
            std::fprintf(stderr, "[sa-pverify] batches=%llu verts=%llu nobuf=%llu | col>1: %llu (max %d) | xy>2/16px or z>128: %llu (max %d) | st>0.002: %llu (max %.4f) | adc mismatch: %llu (vu-only %llu, native-only %llu; |det| < 1e-6 of terms, zero-area: %llu; raw adc %llu)\n",
                         (unsigned long long)s_batches, (unsigned long long)s_verts, (unsigned long long)s_noBuf, (unsigned long long)s_colBad, s_maxCol,
                         (unsigned long long)s_posBad, s_maxPos, (unsigned long long)s_stBad, s_maxSt, (unsigned long long)s_adcBad, (unsigned long long)s_adcVuOnly, (unsigned long long)s_adcNatOnly, (unsigned long long)s_adcDegen, (unsigned long long)s_adcRaw);
    }

    bool tryHandle(const ps2hle::MscalContext &c, bool &handled)
    {
        static const bool s_log = sa_env::nonZero("SA_NATIVE_VEHICLES_LOG") || sa_env::nonZero("SA_NATIVE_PEDS_LOG");
        static const char *s_skipEnv = sa_env::rawValue("SA_NATIVE_VEHICLES_SKIP"); // debug: "ce54" / "da89" / "both": drop those batches
        static const char *s_skipFile = sa_env::rawValue("SA_NATIVE_VEHICLES_SKIP_FILE"); // debug: same, read from this file (changes at run time)
        static char s_skipBuf[16] = {};
        static uint32_t s_skipN = 0;
        if (s_skipFile && s_skipFile[0] && (++s_skipN & 255u) == 0u)
        {
            std::memset(s_skipBuf, 0, sizeof(s_skipBuf));
            if (FILE *f = std::fopen(s_skipFile, "rb")) { size_t n = std::fread(s_skipBuf, 1, sizeof(s_skipBuf) - 1, f); (void)n; std::fclose(f); }
            for (char *q = s_skipBuf; *q; ++q) if (*q == '\n' || *q == '\r' || *q == ' ') *q = 0;
        }
        const char *s_skip = (s_skipFile && s_skipFile[0]) ? s_skipBuf : s_skipEnv;
        static thread_local uint64_t s_gen = ~0ull;
        static thread_local Prog s_prog = P_NONE;
        if (c.codeGeneration != s_gen)
        {
            s_gen = c.codeGeneration;
            s_prog = identify(c);
        }
        if (!c.vuData)
            return false;
        handled = false;
        if (s_skipFile && s_skipFile[0] && s_skipBuf[0] == '0' && s_skipBuf[1] == 'x') // debug: skip any program whose w1038 / w00b0 equals this hex word
        {
            const uint32_t want = (uint32_t)std::strtoul(s_skipBuf + 2, nullptr, 16);
            uint32_t w1038 = 0, w00b0 = 0;
            std::memcpy(&w1038, c.vuCode + 0x1038u, 4);
            std::memcpy(&w00b0, c.vuCode + 0x00b0u, 4);
            if (w1038 == want || w00b0 == want)
            {
                handled = true;
                return true;
            }
        }
        if (s_prog == P_NONE)
        {
            if (s_log && c.vuCode)
            {
                uint32_t w00b0 = 0;
                std::memcpy(&w00b0, c.vuCode + 0x00b0u, 4);
                if (w00b0 == 0x03e0f3f9u)
                {
                    static uint64_t s_n3 = 0, s_v3 = 0;
                    ++s_n3;
                    s_v3 += c.itop;
                    if ((s_n3 & (s_n3 - 1)) == 0 || (s_n3 % 200) == 0)
                    {
                        float q0[4], q3[4];
                        std::memcpy(q0, c.vuData + (c.top & 0x3FFu) * 16, 16);
                        std::memcpy(q3, c.vuData + ((c.top + 3) & 0x3FFu) * 16, 16);
                        std::fprintf(stderr, "[sa-vlog] prog 03e0f3f9: batches=%llu itop-sum=%llu first q0 = %.1f %.1f %.1f %.2f, q3 = %.1f %.1f %.1f %.2f\n", (unsigned long long)s_n3, (unsigned long long)s_v3,
                                     q0[0], q0[1], q0[2], q0[3], q3[0], q3[1], q3[2], q3[3]);
                    }
                }
            }
            return false;
        }
        if (s_skip && s_skip[0])
        {
            const bool both = std::strcmp(s_skip, "both") == 0;
            if (both || std::strcmp(s_skip, kName[s_prog]) == 0)
            {
                handled = true;
                return true;
            }
        }
        if (s_prog == P_CE54 && !c.isMscnt)
            syncContext2Depth(); // [sa] SEETHRU2: its extra passes test depth in context 2
        static bool s_meshNative = false; // the decision of the current mesh (its MSCAL); MSCNT batches follow it
        bool startsNative = false;
        const Result r = handleBatch(c, s_prog, s_meshNative, startsNative);
        if (!c.isMscnt)
            s_meshNative = startsNative;
        if (s_log)
        {
            char o[96];
            std::snprintf(o, sizeof(o), "%s%s%s", kRes[r], s_why[0] ? ": " : "", s_why);
            logSignature(c, s_prog, o);
        }
        countPath(s_prog, c.isMscnt, r, s_why, c.itop);
        handled = (r != RES_VU1);
        return true;
    }

    void setContext2Depth(int on) { s_ctx2Override.store(on < 0 ? -1 : (on ? 1 : 0)); }
    void setVehicleClip(int on) { s_clipOverride.store(on < 0 ? -1 : (on ? 1 : 0)); }
    void setStripMode(int mode) { s_stripSwitch.set(mode); }
    void setIndexedStrips(int mode) { s_indexSwitch.set(mode); }
    void setShadeMode(int mode) { s_shadeSwitch.set(mode); }
    void pokeZbuf2(uint64_t value) { s_zbuf2Poke.store(value | (1ull << 63)); }

    std::string pathReport(bool reset)
    {
        const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        int64_t since = s_pathSinceNs.load();
        if (since == 0)
        {
            s_pathSinceNs.compare_exchange_strong(since, now);
            since = s_pathSinceNs.load();
        }
        struct Row { uint64_t b, v; std::string text; };
        std::vector<Row> rows;
        uint64_t total[4] = {}, off[4] = {};
        const int used = s_pathUsed.load(std::memory_order_acquire);
        for (int i = 0; i < used; ++i)
        {
            PathSlot &s = s_path[i];
            const uint64_t b = reset ? s.batches.exchange(0) : s.batches.load();
            const uint64_t v = reset ? s.verts.exchange(0) : s.verts.load();
            const int p = s.prog.load() & 3;
            total[p] += b;
            if (s.res.load() != RES_NATIVE)
                off[p] += b;
            if (b == 0)
                continue;
            const char *why = s.why.load();
            char t[128];
            std::snprintf(t, sizeof(t), "%s %s %s%s%s", kName[p], s.cnt.load() ? "cnt" : "cal", kRes[s.res.load() % 3],
                          (why && why[0]) ? ": " : "", why ? why : "");
            rows.push_back({b, v, t});
        }
        std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.b > b.b; });
        const double sec = double(now - since) / 1e9;
        char head[320];
        std::snprintf(head, sizeof(head), "vehicle path: %.1f s, batches ce54 %llu (off native %llu) da89 %llu (%llu) dd4c %llu (%llu), overflow %llu, ctx2 %s fixes %llu",
                      sec, (unsigned long long)total[P_CE54], (unsigned long long)off[P_CE54], (unsigned long long)total[P_DA89],
                      (unsigned long long)off[P_DA89], (unsigned long long)total[P_DD4C], (unsigned long long)off[P_DD4C],
                      (unsigned long long)s_pathOverflow.load(), ctx2On() ? "on" : "off", (unsigned long long)s_ctx2Fixes.load());
        std::string out = head;
        if (const uint64_t checked = s_shadeChecked.load())
        {
            char line[96];
            std::snprintf(line, sizeof(line), "\n    host shading: %llu batches compared, %llu differ", (unsigned long long)checked,
                          (unsigned long long)s_shadeDiffer.load());
            out += line;
        }
        for (const Row &r : rows)
        {
            char line[200];
            std::snprintf(line, sizeof(line), "\n    %10llu batches %12llu verts  %s", (unsigned long long)r.b, (unsigned long long)r.v, r.text.c_str());
            out += line;
        }
        if (reset)
        {
            s_pathOverflow = 0;
            s_pathSinceNs = now;
        }
        return out;
    }
}
