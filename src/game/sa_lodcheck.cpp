// [sa] `lodcheck`: which buildings the frame draws (near, or through their far version) with no ground under them.
//
// Floating-house report (a player, 0.1.1, no place): can the build show a house whose ground is missing? The map's own
// placement data answers what should be under a house: every building / dummy entity with collision (the pools at $gp+0x830 and
// $gp+0x838, 64-byte elements) gives a world box and its collision triangles; for five points under a house's footprint the
// highest triangle of another, big entity (terrain, road, pavement, lawn: not a house-sized solid) a few units below the house's
// base is its ground. The ground counts as drawn when the ground entity or its far version (+0x30, up to three steps up) is in
// one of the frame's lists: the visible list, the LOD entity list (entities with far-version children), the LOD render list
// (children of such a far version, drawn near). A house counts when it is drawn the same way (its own entry or its far version's)
// and lies inside the camera's cone. Houses with no ground under them in the map (stilts, floating props) are counted apart:
// compare with the PS2's distances (SA_LOD_DIST=100 SA_VIEW_DIST=100), which have the same ones.
//
// `lodcheck [R=450] [cone=0.8] [top=12]` waits for the next frame and answers with one line of counts and, after " ;; ", the
// worst houses. Read-only: nothing is written to the game, the lists are read after ConstructRenderList has finished.
#include "game/sa_lodcheck.h"

#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_entgeom.h"
#include "game/sa_wideids.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace gtasa::lodcheck
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::foliage; // kGp
        using sa_guest::rd32;
        using sa_guest::rdf;
        constexpr uint32_t kMask = 0x1FFFFFFFu;
        constexpr uint32_t kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs;
        constexpr uint32_t kVisList = ::gtasa::wideids::kVisList, kLodList = ::gtasa::wideids::kLodList;
        constexpr uint32_t kLodRenderBase = ::gtasa::wideids::kScratchLod;
        constexpr uint32_t kLodRenderEnd = kLodRenderBase + ::gtasa::wideids::kScratchLodCapacity * ::gtasa::wideids::kScratchLodStride;
        constexpr uint32_t kPools[2] = {0x830u, 0x838u}, kStride = ::gtasa::addr::kBuildingElementSize; // buildings, dummies (CPool: +0 elements, +4 flags, +8 size)
        constexpr int kSamples = 5;

        std::atomic<int> g_want{0};
        std::mutex g_mu;
        std::string g_out;
        std::string g_args;

        struct Ent
        {
            uint32_t e = 0, lod = 0, verts = 0, tris = 0;
            uint32_t nt = 0, nb = 0, boxes = 0; // collision triangles / boxes (CColBox: 28 bytes, model-space min / max)
            int model = -1;
            int type = 0;
            float lo[3] = {}, hi[3] = {};
            bool big = false; // terrain, road, pavement, lawn: a ground candidate (not a house-sized solid)
        };

        const uint8_t *guest() { return gtasa::trainer::guestRam(); }

        // the entity's world box from its model's collision bounding box; false: no usable collision model
        bool indexEntity(uint32_t ent, Ent &o)
        {
            const int16_t id = static_cast<int16_t>(rd32(ent + 0x20) >> 16);
            if (id < 0)
                return false;
            const uint32_t mi = rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) & kMask;
            const uint32_t cm = mi ? (rd32(mi + 0x14) & kMask) : 0u;
            if (!cm || !sa_guest::inRam(cm, 0x30))
                return false;
            float m[4][3];
            sa_entgeom::entityRows(guest(), ent, m);
            sa_entgeom::cornerBox(guest(), cm, m, o.lo, o.hi);
            if (!std::isfinite(o.lo[0] + o.hi[0] + o.lo[1] + o.hi[1] + o.lo[2] + o.hi[2]) || o.hi[0] - o.lo[0] > 4000.0f || o.hi[1] - o.lo[1] > 4000.0f)
                return false;
            const uint32_t col = rd32(cm + 0x2C) & kMask;
            if (col && sa_guest::inRam(col, 0x20))
            {
                o.verts = rd32(col + 0x14) & kMask;
                o.tris = rd32(col + 0x18) & kMask;
                o.nt = rd32(col + 4) & 0xFFFFu;
                o.nb = rd32(col) >> 16;
                o.boxes = rd32(col + 0xC) & kMask;
            }
            o.e = ent;
            o.model = id;
            o.lod = rd32(ent + 0x30) & kMask;
            o.type = static_cast<int>(sa_guest::rd8(ent + 0x36) & 7);
            const float dx = o.hi[0] - o.lo[0], dy = o.hi[1] - o.lo[1], dz = o.hi[2] - o.lo[2];
            const bool houseSized = std::max(dx, dy) <= 50.0f && dz >= 2.5f;
            o.big = !houseSized;
            return true;
        }

        // ground height of triangle t of g under (px, py) when the point lies inside it (xy projection); false otherwise
        bool triZ(const Ent &g, uint32_t t, const float m[4][3], float px, float py, float &z)
        {
            float x[3], y[3], zz[3];
            sa_entgeom::colTriWorld(guest(), g.tris, g.verts, t, m, x, y, zz);
            const float d = (y[1] - y[2]) * (x[0] - x[2]) + (x[2] - x[1]) * (y[0] - y[2]);
            if (std::fabs(d) < 1e-6f)
                return false;
            const float l0 = ((y[1] - y[2]) * (px - x[2]) + (x[2] - x[1]) * (py - y[2])) / d;
            const float l1 = ((y[2] - y[0]) * (px - x[2]) + (x[0] - x[2]) * (py - y[2])) / d;
            const float l2 = 1.0f - l0 - l1;
            if (l0 < -0.001f || l1 < -0.001f || l2 < -0.001f)
                return false;
            z = l0 * zz[0] + l1 * zz[1] + l2 * zz[2];
            return true;
        }

        long long gridCell(int cx, int cy) { return (static_cast<long long>(cx) << 32) ^ static_cast<unsigned>(cy); }

        // [sa] `lodcheck near X Y [R=30]`: every building / dummy within R (xy) of X,Y, one per ";;": pool and place, model, its stream
        // IPL (+0x2E, 0 = text IPL; name and loaded flag of the IPL slot, pool at $gp+0x14B0, 52 bytes), position, RW object (+0x18),
        // model load state (CStreamingInfo +6), the frame's lists it is in (1 visible, 2 LOD entity list, 4 LOD render list), its own
        // far-version children counters (+0x34 / +0x35) and its far version (+0x30) with that one's counters. Read only.
        std::string runNear()
        {
            float X = 0, Y = 0, R = 30.0f;
            if (std::sscanf(g_args.c_str(), "near %f %f %f", &X, &Y, &R) < 2)
                return "error usage: lodcheck near X Y [R]";
            std::unordered_map<uint32_t, uint8_t> drawn;
            const int nv = std::min<int>(static_cast<int>(rd32(::gtasa::addr::kNumVisible)), static_cast<int>(::gtasa::wideids::kVisListCapacity));
            const int nl = std::min<int>(static_cast<int>(rd32(::gtasa::addr::kNumVisibleLods)), static_cast<int>(::gtasa::wideids::kLodListCapacity));
            for (int i = 0; i < nv; ++i)
                drawn[rd32(kVisList + 4u * static_cast<uint32_t>(i)) & kMask] |= 1;
            for (int i = 0; i < nl; ++i)
                drawn[rd32(kLodList + 4u * static_cast<uint32_t>(i)) & kMask] |= 2;
            const uint32_t lp = rd32(kGp + 0x8CCu);
            if (lp >= kLodRenderBase && lp <= kLodRenderEnd)
                for (uint32_t a = kLodRenderBase; a + 8u <= lp; a += 8u)
                    drawn[rd32(a) & kMask] |= 4;
            const uint32_t iplPool = rd32(kGp + 0x14B0u) & kMask, iplObjs = iplPool ? rd32(iplPool) & kMask : 0u;
            auto iplName = [&](uint32_t i) {
                std::string n;
                if (!iplObjs || !i)
                    return n;
                const uint32_t def = iplObjs + 52u * i;
                for (uint32_t k = 0; k < 16; ++k)
                {
                    const int c = sa_guest::rd8(def + 16u + k);
                    if (c <= 0)
                        break;
                    n += static_cast<char>(c);
                }
                return n + (sa_guest::rd8(def + 45u) ? "+" : "-");
            };
            auto loadState = [](int id) {
                return id >= 0 && static_cast<uint32_t>(id) < ::gtasa::wideids::kModelSlots
                           ? sa_guest::rd8(::gtasa::wideids::kStreamingInfo + 12u * static_cast<uint32_t>(id) + 6u) & 7
                           : -1;
            };
            std::string out = "ok";
            int n = 0;
            for (uint32_t pi = 0; pi < 2; ++pi)
            {
                const uint32_t pool = rd32(kGp + kPools[pi]) & kMask;
                const uint32_t objs = pool ? (rd32(pool) & kMask) : 0u, flags = pool ? (rd32(pool + 4) & kMask) : 0u;
                const uint32_t size = pool ? std::min<uint32_t>(rd32(pool + 8), 200000u) : 0u;
                if (!objs || !flags)
                    continue;
                for (uint32_t i = 0; i < size && n < 400; ++i)
                {
                    if (!sa_guest::inRam(flags + i, 1) || (guest()[flags + i] & 0x80))
                        continue;
                    const uint32_t ent = objs + kStride * i;
                    if (!sa_guest::inRam(ent, kStride))
                        continue;
                    float m[4][3];
                    sa_entgeom::entityRows(guest(), ent, m);
                    if (!(std::fabs(m[3][0] - X) <= R && std::fabs(m[3][1] - Y) <= R))
                        continue;
                    const int id = static_cast<int16_t>(rd32(ent + 0x20) >> 16);
                    const uint32_t lod = rd32(ent + 0x30) & kMask;
                    const auto d = drawn.find(ent);
                    char b[400];
                    std::snprintf(b, sizeof b, " ;; %c%u model=%d ipl=%d%s at=(%.2f %.2f %.2f) rw=%d load=%d lists=%d kids=%d/%d", pi ? 'd' : 'b', i, id,
                                  sa_guest::rd8(ent + 0x2E), iplName(static_cast<uint32_t>(sa_guest::rd8(ent + 0x2E))).c_str(), m[3][0], m[3][1], m[3][2],
                                  (rd32(ent + 0x18) & kMask) ? 1 : 0, loadState(id), d == drawn.end() ? 0 : d->second, sa_guest::rd8(ent + 0x34), sa_guest::rd8(ent + 0x35));
                    out += b;
                    if (lod && sa_guest::inRam(lod, kStride))
                    {
                        float lm[4][3];
                        sa_entgeom::entityRows(guest(), lod, lm);
                        const auto ld = drawn.find(lod);
                        std::snprintf(b, sizeof b, " lod=%x model=%d at=(%.1f %.1f) kids=%d/%d lists=%d", lod, static_cast<int16_t>(rd32(lod + 0x20) >> 16), lm[3][0], lm[3][1],
                                      sa_guest::rd8(lod + 0x34), sa_guest::rd8(lod + 0x35), ld == drawn.end() ? 0 : ld->second);
                        out += b;
                    }
                    ++n;
                }
            }
            return out;
        }

        // [sa] `lodcheck ipls PREFIX`: the IPL slots whose name starts with PREFIX ($gp+0x14B0, 52 bytes): rectangle (+0..+0xC),
        // building / dummy places (+0x22..+0x28, 16 bits), text IPL entity array (+0x2A), the flag bytes +0x2C..+0x31 (+0x2D loaded), and
        // the slot's streaming entry (kIplBase + slot: load state, raw +8 word).
        std::string runIpls()
        {
            const std::string prefix = g_args.size() > 5 ? g_args.substr(5) : std::string();
            const uint32_t pool = rd32(kGp + 0x14B0u) & kMask, objs = pool ? rd32(pool) & kMask : 0u;
            const uint32_t size = pool ? std::min<uint32_t>(rd32(pool + 8u), 2048u) : 0u;
            std::string out = "ok";
            for (uint32_t i = 1; i < size && objs; ++i)
            {
                const uint32_t def = objs + 52u * i;
                std::string n;
                for (uint32_t k = 0; k < 16; ++k)
                {
                    const int c = sa_guest::rd8(def + 16u + k);
                    if (c <= 0)
                        break;
                    n += static_cast<char>(c);
                }
                if (n.rfind(prefix, 0) != 0)
                    continue;
                const uint32_t si = ::gtasa::wideids::kStreamingInfo + 12u * (::gtasa::wideids::kIplBase + i);
                char b[400];
                std::snprintf(b, sizeof b, " ;; %u %s rect=(%.0f %.0f %.0f %.0f) b=%d..%d d=%d..%d arr=%d flags=%02x%02x%02x%02x%02x%02x stream=%d/%08x", i, n.c_str(),
                              rdf(def), rdf(def + 4u), rdf(def + 8u), rdf(def + 12u), sa_guest::rd16s(def + 0x22u), sa_guest::rd16s(def + 0x24u),
                              sa_guest::rd16s(def + 0x26u), sa_guest::rd16s(def + 0x28u), sa_guest::rd16s(def + 0x2Au), sa_guest::rd8(def + 0x2Cu),
                              sa_guest::rd8(def + 0x2Du), sa_guest::rd8(def + 0x2Eu), sa_guest::rd8(def + 0x2Fu), sa_guest::rd8(def + 0x30u), sa_guest::rd8(def + 0x31u),
                              sa_guest::rd8(si + 6u), rd32(si + 8u));
                out += b;
            }
            return out;
        }

        std::string run()
        {
            if (g_args.rfind("near", 0) == 0)
                return runNear();
            if (g_args.rfind("ipls", 0) == 0)
                return runIpls();
            float R = 350.0f, cone = 0.5f, up = 8.0f;
            int top = 12;
            auto arg = [](const char *key, float &v) {
                if (const char *p = std::strstr(g_args.c_str(), key))
                    std::sscanf(p + std::strlen(key), "%f", &v);
            };
            float topF = 12.0f;
            arg("R=", R);
            arg("cone=", cone);
            arg("up=", up);
            arg("top=", topF);
            top = static_cast<int>(topF);
            const uint32_t cam = ::gtasa::addr::kCameraMatrix;
            const float cx = rdf(cam + 0x30), cy = rdf(cam + 0x34), cz = rdf(cam + 0x38);
            const float fx = rdf(cam + 0x10), fy = rdf(cam + 0x14), fz = rdf(cam + 0x18);

            // the frame's lists: 1 visible list, 2 LOD entity list, 4 LOD render list
            std::unordered_map<uint32_t, uint8_t> drawn;
            const int nv = std::min<int>(static_cast<int>(rd32(::gtasa::addr::kNumVisible)), static_cast<int>(::gtasa::wideids::kVisListCapacity));
            const int nl = std::min<int>(static_cast<int>(rd32(::gtasa::addr::kNumVisibleLods)), static_cast<int>(::gtasa::wideids::kLodListCapacity));
            int nr = 0;
            for (int i = 0; i < nv; ++i)
                drawn[rd32(kVisList + 4u * static_cast<uint32_t>(i)) & kMask] |= 1;
            for (int i = 0; i < nl; ++i)
                drawn[rd32(kLodList + 4u * static_cast<uint32_t>(i)) & kMask] |= 2;
            const uint32_t lp = rd32(kGp + 0x8CCu);
            if (lp >= kLodRenderBase && lp <= kLodRenderEnd)
                for (uint32_t a = kLodRenderBase; a + 8u <= lp; a += 8u, ++nr)
                    drawn[rd32(a) & kMask] |= 4;

            // the placement data: the building and dummy pools (56-byte elements), entities with a collision model. A far version
            // (an entity with far-version children, +0x34) is no ground and no house: its children stand for it
            std::vector<Ent> idx;
            idx.reserve(12000);
            for (uint32_t pi = 0; pi < 2; ++pi)
            {
                const uint32_t pool = rd32(kGp + kPools[pi]) & kMask;
                const uint32_t objs = pool ? (rd32(pool) & kMask) : 0u, flags = pool ? (rd32(pool + 4) & kMask) : 0u;
                const uint32_t size = pool ? std::min<uint32_t>(rd32(pool + 8), 60000u) : 0u;
                if (!objs || !flags)
                    continue;
                for (uint32_t i = 0; i < size; ++i)
                {
                    if (guest()[flags + i] & 0x80)
                        continue;
                    const uint32_t ent = objs + kStride * i;
                    if (!sa_guest::inRam(ent, kStride) || guest()[ent + 0x34] != 0)
                        continue;
                    Ent o;
                    if (indexEntity(ent, o))
                        idx.push_back(o);
                }
            }
            std::unordered_map<long long, std::vector<int>> grid; // 50-unit cells of the ground candidates
            int nBig = 0;
            for (int i = 0; i < static_cast<int>(idx.size()); ++i)
            {
                const Ent &o = idx[static_cast<size_t>(i)];
                if (!o.big || !((o.nt && o.tris && o.verts) || (o.nb && o.boxes)))
                    continue;
                ++nBig;
                const int x0 = static_cast<int>(std::floor(o.lo[0] / 50.0f)), x1 = static_cast<int>(std::floor(o.hi[0] / 50.0f));
                const int y0 = static_cast<int>(std::floor(o.lo[1] / 50.0f)), y1 = static_cast<int>(std::floor(o.hi[1] / 50.0f));
                for (int gx = x0; gx <= x1; ++gx)
                    for (int gy = y0; gy <= y1; ++gy)
                        grid[gridCell(gx, gy)].push_back(i);
            }
            // 0 not drawn, 1 near (its own entry in the visible list or the LOD render list), 2 through a far version (up to three steps up)
            auto state = [&](uint32_t e) -> int {
                uint32_t cur = e;
                for (int steps = 0; steps < 4 && cur; ++steps)
                {
                    auto it = drawn.find(cur);
                    if (it != drawn.end())
                        return steps == 0 && (it->second & 5) ? 1 : 2;
                    cur = rd32(cur + 0x30) & kMask;
                }
                return 0;
            };

            int cnt[3][4] = {}; // [house: near, far][ground: near, far (LOD), none, no ground in the map]
            int houses = 0;
            struct Bad
            {
                int hs, gs;
                uint32_t b, g;
                int bm, gm;
                bool gRw;
                int lodState;
                float bx, by, bz, d, dz;
            };
            std::vector<Bad> bad;
            for (const Ent &b : idx)
            {
                if (b.big || (b.model >= 615 && b.model <= 906) || !(b.nt || b.nb))
                    continue;
                const float bxm = 0.5f * (b.lo[0] + b.hi[0]), bym = 0.5f * (b.lo[1] + b.hi[1]), bzm = 0.5f * (b.lo[2] + b.hi[2]);
                const float dx = bxm - cx, dy = bym - cy, dz = bzm - cz, dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (dist > R || dist < 5.0f || (dx * fx + dy * fy + dz * fz) / dist < cone)
                    continue;
                const int hs = state(b.e);
                if (!hs)
                    continue; // not drawn at all: nothing hangs in the air
                ++houses;
                float worstGround = 0;
                int gsWorst = -1, gIdx = -1;
                for (int s = 0; s < kSamples; ++s)
                {
                    static const float ox[kSamples] = {0.5f, 0.25f, 0.75f, 0.25f, 0.75f}, oy[kSamples] = {0.5f, 0.25f, 0.25f, 0.75f, 0.75f};
                    const float px = b.lo[0] + ox[s] * (b.hi[0] - b.lo[0]), py = b.lo[1] + oy[s] * (b.hi[1] - b.lo[1]);
                    auto it = grid.find(gridCell(static_cast<int>(std::floor(px / 50.0f)), static_cast<int>(std::floor(py / 50.0f))));
                    int bestG = -1;
                    float bestZ = -1e9f;
                    if (it != grid.end())
                        for (int gi : it->second)
                        {
                            const Ent &g = idx[static_cast<size_t>(gi)];
                            if (g.e == b.e || g.lo[0] > px || g.hi[0] < px || g.lo[1] > py || g.hi[1] < py || g.hi[2] < b.lo[2] - 12.0f || g.lo[2] > b.lo[2] + up)
                                continue;
                            float gm[4][3];
                            sa_entgeom::entityRows(guest(), g.e, gm);
                            if (g.tris && g.verts)
                                for (uint32_t t = 0; t < g.nt && t < 20000u; ++t)
                                {
                                    float z;
                                    if (triZ(g, t, gm, px, py, z) && z >= b.lo[2] - 12.0f && z <= b.lo[2] + up && z > bestZ)
                                        bestZ = z, bestG = gi;
                                }
                            if (g.boxes && gm[2][2] > 0.99f) // an upright entity's boxes: the top face is the ground
                                for (uint32_t k = 0; k < g.nb && k < 2000u; ++k)
                                {
                                    const uint32_t ba = g.boxes + 0x1Cu * k;
                                    const float ddx = px - gm[3][0], ddy = py - gm[3][1];
                                    const float lx = ddx * gm[0][0] + ddy * gm[0][1], ly = ddx * gm[1][0] + ddy * gm[1][1];
                                    const float z = gm[3][2] + rdf(ba + 0x14);
                                    if (lx >= rdf(ba) && lx <= rdf(ba + 0xC) && ly >= rdf(ba + 4) && ly <= rdf(ba + 0x10) && z >= b.lo[2] - 12.0f && z <= b.lo[2] + up && z > bestZ)
                                        bestZ = z, bestG = gi;
                                }
                        }
                    if (bestG < 0)
                        continue;
                    const int g = state(idx[static_cast<size_t>(bestG)].e);
                    const int sg = g == 1 ? 0 : g == 2 ? 1 : 2; // near, far version, none
                    if (sg > gsWorst)
                        gsWorst = sg, gIdx = bestG, worstGround = bestZ - b.lo[2];
                }
                const int gk = gsWorst < 0 ? 3 : gsWorst;
                ++cnt[hs - 1][gk];
                if (gk == 2 || (gk == 1 && hs == 1))
                {
                    const Ent &g = idx[static_cast<size_t>(gIdx)];
                    const uint32_t gl = rd32(g.e + 0x30) & kMask;
                    bad.push_back({hs, gk, b.e, g.e, b.model, g.model, rd32(g.e + 0x18) != 0, gl ? (rd32(gl + 0x18) ? 1 : 2) : 0, bxm, bym, bzm, dist, worstGround});
                }
            }
            std::sort(bad.begin(), bad.end(), [](const Bad &a, const Bad &b) { return a.gs != b.gs ? a.gs > b.gs : a.d < b.d; });
            char buf[1100];
            std::snprintf(buf, sizeof buf,
                          "ok cam=%.0f,%.0f,%.0f farclip=%.0f lodmult=%.2f lists=V%d/L%d/R%d placed=%zu ground=%d houses=%d near_on_near=%d near_on_lod=%d near_on_none=%d near_nosupport=%d "
                          "far_on_near=%d far_on_lod=%d far_on_none=%d far_nosupport=%d",
                          cx, cy, cz, rdf(::gtasa::addr::kFarClipPlane), rdf(::gtasa::addr::kLodDistMult), nv, nl, nr, idx.size(), nBig, houses, cnt[0][0], cnt[0][1], cnt[0][2],
                          cnt[0][3], cnt[1][0], cnt[1][1], cnt[1][2], cnt[1][3]);
            std::string out = buf;
            for (int i = 0; i < top && i < static_cast<int>(bad.size()); ++i)
            {
                const Bad &d = bad[static_cast<size_t>(i)];
                std::snprintf(buf, sizeof buf, " ;; %s house=%08x m=%d at %.0f,%.0f,%.0f d=%.0f %s ground=%08x gm=%d gload=%d glod=%d dz=%.1f", d.gs == 2 ? "NONE" : "LODGROUND", d.b,
                              d.bm, d.bx, d.by, d.bz, d.d, d.hs == 1 ? "near" : "far", d.g, d.gm, d.gRw ? 1 : 0, d.lodState, d.dz);
                out += buf;
            }
            return out;
        }
    } // namespace

    void frame()
    {
        if (!g_want.load(std::memory_order_relaxed))
            return;
        std::string s;
        if (!guest())
            s = "error no game yet";
        else
            s = run();
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_out = s;
        }
        g_want.store(0);
    }

    void install()
    {
        ps2control::addCommand("lodcheck", [](const std::string &args, ps2control::Reply reply) {
            {
                std::lock_guard<std::mutex> lk(g_mu);
                g_out.clear();
                g_args = args;
            }
            g_want.store(1);
            for (int i = 0; i < 600; ++i) // up to 30 s
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                std::lock_guard<std::mutex> lk(g_mu);
                if (!g_out.empty())
                    return reply(g_out);
            }
            g_want.store(0);
            reply("error no frame within 30 s");
        });
    }
} // namespace gtasa::lodcheck
