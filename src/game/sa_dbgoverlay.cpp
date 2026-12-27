// [sa] See sa_dbgoverlay.h.
#include "game/sa_wideids.h" // [sa] wide ids: the model-info table's address
#include "util/str.h" // sa_util string helpers (trimChars, splitVerb)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_dbgoverlay.h"

#include "game/sa_addr.h"
#include "game/sa_camview.h"
#include "game/sa_guest.h"

#include "game/sa_aimbar.h"
#include "game/sa_cleo.h"
#include "game/sa_limits.h"
#include "game/sa_lua.h"
#include "game/sa_mods.h"
#include "game/sa_model_origin.h"
#include "game/sa_newids.h"
#include "game/sa_overlaymath.h"
#include "game/sa_overlaysync.h"
#include "game/sa_targetpick.h"
#include "core/input/tool_keys.h"
#include "game/sa_trainer.h"
#include "ps2_runtime.h"
#include "game/sa_trainer_lists.h"
#include "imgui.h"
#include "game/sa_display.h"
#include "platform/platform.h" // keyName
#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_perf.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "util/settings_rows.h"
#include "ui/prompts.h"
#include "ui/theme.h"
#include "util/strfmt.h"
#include "util/vec3.h" // sa_util::dist3

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace gtasa::dbgoverlay
{
    namespace
    {
        // ---- the game's state (SLUS_209.46 v1.03 SA_TRAINER_ADDRESSES section 7: pools, CPool layout) ----
        // game addresses: sa_addr.h (the pools: CPool *: objects +0, flags +4, size +8)
        using addr::kPlayersPed, addr::kPedPoolPtr, addr::kVehPoolPtr, addr::kBldPoolPtr, addr::kObjPoolPtr, addr::kDummyPoolPtr;
        constexpr uint32_t kPedSize = 0x810u, kVehSize = 0xA80u, kBldSize = 0x38u, kObjSize = 0x19Cu;
        constexpr uint32_t kEntMatrix = 0x14u, kEntModel = 0x22u, kEntMoveSpeed = 0x44u;
        constexpr uint32_t kPedFlags = 0x4A4u, kPedVehicle = 0x5CCu, kPedHealth = 0x580u;
        constexpr uint32_t kVehHealth = 0x4C8u, kVehDriver = 0x468u; // as sa_tuning.cpp / SA_TRAINER_ADDRESSES (driver: the seat-in task)
        using addr::kCurrArea; // CGame::currArea: the interior id (0 = outside)
        constexpr uint32_t kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs, kModelCount = ::gtasa::wideids::kModelSlots;
        constexpr uint32_t kStreamingAvailable = addr::kGp - 0x42E8u, kStreamingUsed = addr::kGp + 0xD1Cu; // CStreaming bytes

        using sa_guest::inRam, sa_guest::rd32, sa_guest::rdf, sa_guest::rd16s, sa_guest::rd8; // guest RAM readers: sa_guest.h
        using sa_str::fmt; // printf into a std::string (util/strfmt.h)

        // ---- pools ----
        struct Pool
        {
            uint32_t objs = 0, flags = 0, size = 0, item = 0;
            bool ok = false;
            bool live(uint32_t i) const { return !(rd8(flags + i) & 0x80); }
            uint32_t at(uint32_t i) const { return objs + i * item; }
            uint32_t used() const
            {
                uint32_t n = 0;
                for (uint32_t i = 0; i < size; ++i)
                    n += live(i) ? 1u : 0u;
                return n;
            }
            bool contains(uint32_t e) const
            {
                if (!ok || e < objs || (e - objs) % item)
                    return false;
                const uint32_t i = (e - objs) / item;
                return i < size && live(i) && inRam(e, item);
            }
        };
        Pool readPool(uint32_t ptrAddr, uint32_t item)
        {
            Pool p;
            p.item = item;
            const uint32_t pl = rd32(ptrAddr);
            if (!inRam(pl, 0x14))
                return p;
            p.objs = rd32(pl);
            p.flags = rd32(pl + 4);
            p.size = rd32(pl + 8);
            p.ok = p.size > 0 && p.size < 0x10000u && inRam(p.objs, item) && inRam(p.flags, p.size) && inRam(p.objs, item * p.size);
            return p;
        }

        // ---- an entity's pose and size ----
        struct Pose
        {
            float pos[3] = {0, 0, 0}, right[3] = {1, 0, 0}, fwd[3] = {0, 1, 0}, up[3] = {0, 0, 1};
            bool ok = false;
        };
        Pose poseOf(uint32_t ent)
        {
            Pose p;
            const uint32_t m = rd32(ent + kEntMatrix);
            if (inRam(m, 0x40)) // CMatrix: right +0, forward +0x10, up +0x20, position +0x30 (rows of 16 bytes)
            {
                for (uint32_t i = 0; i < 3; ++i)
                {
                    p.right[i] = rdf(m + 4u * i);
                    p.fwd[i] = rdf(m + 0x10u + 4u * i);
                    p.up[i] = rdf(m + 0x20u + 4u * i);
                    p.pos[i] = rdf(m + 0x30u + 4u * i);
                }
            }
            else
                for (uint32_t i = 0; i < 3; ++i)
                    p.pos[i] = rdf(ent + 4u + 4u * i);
            p.ok = std::isfinite(p.pos[0]) && std::isfinite(p.pos[1]) && std::isfinite(p.pos[2]) && std::isfinite(p.right[0]) &&
                   std::isfinite(p.fwd[0]) && std::isfinite(p.up[0]);
            return p;
        }
        // the model's collision bounding box (CBaseModelInfo +0x14 -> CColModel min / max); false = not usable
        bool modelBox(int model, float lo[3], float hi[3])
        {
            if (model < 0 || static_cast<uint32_t>(model) >= kModelCount)
                return false;
            const uint32_t mi = rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(model));
            if (!inRam(mi, 0x20))
                return false;
            const uint32_t col = rd32(mi + 0x14u);
            if (!inRam(col, 0x30))
                return false;
            for (uint32_t i = 0; i < 3; ++i)
            {
                lo[i] = rdf(col + 4u * i);
                hi[i] = rdf(col + 0x0Cu + 4u * i);
                if (!std::isfinite(lo[i]) || !std::isfinite(hi[i]) || hi[i] - lo[i] < 0.05f || hi[i] - lo[i] > 80.0f || std::fabs(lo[i]) > 80.0f ||
                    std::fabs(hi[i]) > 80.0f)
                    return false;
            }
            return true;
        }

        enum Kind
        {
            kPed = 0,
            kVeh = 1,
            kObj = 2
        };
        struct Ent
        {
            Kind kind = kPed;
            uint32_t addr = 0;
            int model = -1;
            Pose pose;
            float lo[3] = {-0.35f, -0.3f, -0.95f}, hi[3] = {0.35f, 0.3f, 0.85f}; // local box (peds: a standing capsule's box)
            float dist = 0.0f;                                                    // from the camera
        };
        bool makeEnt(Kind kind, uint32_t addr, Ent &e)
        {
            e = Ent{};
            e.kind = kind;
            e.addr = addr;
            e.model = rd16s(addr + kEntModel);
            e.pose = poseOf(addr);
            if (!e.pose.ok)
                return false;
            if (kind != kPed && !modelBox(e.model, e.lo, e.hi))
            {
                const float s = kind == kVeh ? 1.0f : 0.4f; // a car's size / a small object when the model has no usable box
                e.lo[0] = -s; e.hi[0] = s;
                e.lo[1] = kind == kVeh ? -2.3f : -0.4f; e.hi[1] = kind == kVeh ? 2.3f : 0.4f;
                e.lo[2] = kind == kVeh ? -0.7f : -0.4f; e.hi[2] = kind == kVeh ? 0.8f : 0.4f;
            }
            return true;
        }

        using sa_util::dist3; // util/vec3.h
        float distToPlayer(const Pose &p)
        {
            const uint32_t pl = rd32(kPlayersPed);
            if (!inRam(pl, kPedSize))
                return 0.0f;
            const Pose q = poseOf(pl);
            return q.ok ? dist3(p.pos, q.pos) : 0.0f;
        }
        uint32_t playerVehicle()
        {
            const uint32_t pl = rd32(kPlayersPed);
            if (!inRam(pl, kPedSize) || !(rd32(pl + kPedFlags) & 0x100u))
                return 0;
            const uint32_t v = rd32(pl + kPedVehicle);
            return inRam(v, kVehSize) ? v : 0u;
        }

        // ---- the camera: the cam in use, its mode and field of view (sa_camview.h, shared with sa_aimbar.cpp) ----
        using camview::View, camview::readView, camview::project, camview::crosshair;

        // ---- the ray through the crosshair against an entity's box (slab test in the entity's own axes: sa_overlaymath.h) ----
        overlaymath::BoxHit rayBox(const View &v, const float d[3], const Ent &e)
        {
            const float *ax[3] = {e.pose.right, e.pose.fwd, e.pose.up};
            return overlaymath::rayBoxHit(v.pos, d, e.pose.pos, ax, e.lo, e.hi, 0.15f + 0.01f * e.dist); // a little forgiving, more with distance
        }

        // ---- what a page shows ----
        enum Tone
        {
            kNormal = 0,
            kHeader,
            kDim,
            kWarn
        };
        struct Line
        {
            std::string text;
            Tone tone = kNormal;
        };
        struct BoxItem
        {
            float corner[8][3];
            std::string label;
            int r = 255, g = 255, b = 255; // colour
            bool strong = false;           // the target's box
        };
        struct Snapshot
        {
            Page page = Page::Off;
            std::vector<Line> lines;
            std::vector<BoxItem> boxes;
            View view{};
        };

        std::mutex g_mu;
        Page g_page = Page::Off;
        std::string g_stateText = "page=off";
        std::atomic_uint32_t g_only{0}; // `dbg only ADDR`: the target picker looks at this entity only (tests)

        const char *pageName(Page p)
        {
            static const char *n[] = {"off", "perf", "target", "info", "boxes"};
            return n[static_cast<int>(p)];
        }

        void corners(const Ent &e, float c[8][3])
        {
            // [sa] the entity where the picture on screen has it (sa_overlaysync.h; SA_OVERLAY_SYNC=0: the live read)
            float m[4][3] = {{e.pose.right[0], e.pose.right[1], e.pose.right[2]}, {e.pose.fwd[0], e.pose.fwd[1], e.pose.fwd[2]},
                             {e.pose.up[0], e.pose.up[1], e.pose.up[2]}, {e.pose.pos[0], e.pose.pos[1], e.pose.pos[2]}};
            overlaysync::shownRows(e.addr, m);
            for (int i = 0; i < 8; ++i)
            {
                const float x = (i & 1) ? e.hi[0] : e.lo[0], y = (i & 2) ? e.hi[1] : e.lo[1], z = (i & 4) ? e.hi[2] : e.lo[2];
                for (int k = 0; k < 3; ++k)
                    c[i][k] = m[3][k] + m[0][k] * x + m[1][k] * y + m[2][k] * z;
            }
        }

        std::vector<Ent> nearby(Kind kind, const View &v, float radius, size_t cap)
        {
            std::vector<Ent> out;
            const Pool pool = kind == kPed ? readPool(kPedPoolPtr, kPedSize) : kind == kVeh ? readPool(kVehPoolPtr, kVehSize) : readPool(kObjPoolPtr, kObjSize);
            if (!pool.ok)
                return out;
            const uint32_t player = rd32(kPlayersPed), myVeh = playerVehicle();
            for (uint32_t i = 0; i < pool.size; ++i)
            {
                if (!pool.live(i))
                    continue;
                const uint32_t addr = pool.at(i);
                if (addr == player || addr == myVeh || !inRam(addr, pool.item))
                    continue;
                Ent e;
                if (!makeEnt(kind, addr, e))
                    continue;
                e.dist = dist3(e.pose.pos, v.pos);
                if (e.dist <= radius)
                    out.push_back(e);
            }
            std::sort(out.begin(), out.end(), [](const Ent &a, const Ent &b) { return a.dist < b.dist; });
            if (out.size() > cap)
                out.resize(cap);
            return out;
        }

        // [sa] the Target page's pick rules (sa_targetpick.h): CJ's (or his vehicle's) depth along the ray, the picture's shape
        targetpick::Rules pickRules(const View &v, const float d[3], float cx, float cy)
        {
            static const bool fixed = sa_env::defaultOn("SA_INSPECT_PICK");
            targetpick::Rules r;
            r.fixed = fixed;
            r.cx = cx, r.cy = cy;
            const float a = present::displayAspect(true);
            r.aspect = a > 0.2f && a < 10.0f ? a : 16.0f / 9.0f;
            const uint32_t pl = rd32(kPlayersPed), veh = playerVehicle();
            if (inRam(pl, kPedSize))
                if (const Pose p = poseOf(veh ? veh : pl); p.ok)
                    r.tNear = std::max(0.0f, overlaymath::depthOn(v.pos, d, p.pos) - 0.5f);
            return r;
        }
        // the entity the player's aim locked on (0: none)
        uint32_t lockTarget()
        {
            const uint32_t pl = rd32(kPlayersPed);
            return inRam(pl, kPedSize) ? rd32(pl + addr::kPedLockTarget) : 0u;
        }

        void targetLines(Snapshot &s)
        {
            s.lines.push_back({"Target inspector", kHeader});
            if (!s.view.ok)
            {
                s.lines.push_back({"no camera (not in the game yet)", kDim});
                return;
            }
            float cx, cy;
            crosshair(s.view, cx, cy);
            const float nx = 2.0f * cx - 1.0f, ny = 1.0f - 2.0f * cy;
            float d[3], len = 0.0f;
            for (int i = 0; i < 3; ++i)
            {
                d[i] = s.view.fwd[i] + nx * s.view.tanH * s.view.right[i] + ny * s.view.tanV * s.view.up[i];
                len += d[i] * d[i];
            }
            len = std::sqrt(len);
            if (!(len > 0.1f))
                return;
            for (float &c : d)
                c /= len;
            Ent best;
            float bestT = 1e9f;
            const uint32_t only = g_only.load();
            // [sa] what is inspected: sa_targetpick.h (SA_INSPECT_PICK=0: the nearest box from the camera on, as before)
            std::vector<Ent> ents;
            std::vector<targetpick::Cand> cands;
            const targetpick::Rules rules = pickRules(s.view, d, cx, cy);
            const uint32_t lock = lockTarget();
            const char *how = "";
            for (Kind kind : {kPed, kVeh, kObj})
                for (Ent &e : nearby(kind, s.view, kind == kObj ? 90.0f : 160.0f, 200))
                {
                    if (only && e.addr != only)
                        continue;
                    targetpick::Cand c;
                    c.kind = kind;
                    c.hit = rayBox(s.view, d, e);
                    c.lock = lock && e.addr == lock;
                    c.onPicture = project(s.view, e.pose.pos, c.sx, c.sy);
                    c.depth = overlaymath::depthOn(s.view.pos, d, e.pose.pos);
                    ents.push_back(e);
                    cands.push_back(c);
                }
            if (const targetpick::Pick pk = targetpick::pickTarget(cands, rules); pk.index >= 0)
                best = ents[static_cast<size_t>(pk.index)], bestT = pk.t, how = pk.how;
            if (bestT > 1e8f)
            {
                s.lines.push_back({"nothing under the crosshair", kDim});
                s.lines.push_back({fmt<400>("camera mode %d, crosshair %.2f, %.2f", s.view.mode, cx, cy), kDim});
                // the nearest ped / vehicle to the crosshair's ray, as a bearing: sideways and up / down, in degrees (tests steer the camera with it;
                // the third-person camera often looks well down at CJ, so a ped on the horizon is far above the ray)
                float bestErr = 1e9f, bestUp = 0.0f, bestDist = 0.0f, bestAngle = 1e9f;
                const char *bestName = "";
                const float rayAz = std::atan2(nx * s.view.tanH, 1.0f), rayEl = std::atan2(ny * s.view.tanV, 1.0f);
                for (Kind kind : {kPed, kVeh})
                    for (const Ent &e : nearby(kind, s.view, 60.0f, 40))
                    {
                        if (only && e.addr != only)
                            continue;
                        const float r[3] = {e.pose.pos[0] - s.view.pos[0], e.pose.pos[1] - s.view.pos[1], e.pose.pos[2] - s.view.pos[2]};
                        const float x = r[0] * s.view.right[0] + r[1] * s.view.right[1] + r[2] * s.view.right[2];
                        const float y = r[0] * s.view.fwd[0] + r[1] * s.view.fwd[1] + r[2] * s.view.fwd[2];
                        const float z = r[0] * s.view.up[0] + r[1] * s.view.up[1] + r[2] * s.view.up[2];
                        // behind the camera too (a bearing past 90 deg): the test turns round to it
                        float ang = (std::atan2(x, y) - rayAz) * 180.0f / 3.14159265f;
                        ang = ang > 180.0f ? ang - 360.0f : ang < -180.0f ? ang + 360.0f : ang;
                        const float up = (std::atan2(z, y > 0.5f ? y : std::sqrt(x * x + y * y)) - rayEl) * 180.0f / 3.14159265f;
                        const float off = std::sqrt(ang * ang + up * up);
                        if (off < bestAngle)
                            bestAngle = off, bestErr = ang, bestUp = up, bestDist = e.dist, bestName = kind == kPed ? "ped" : "vehicle";
                    }
                if (bestErr < 1e8f)
                    s.lines.push_back({fmt<400>("nearest %s  %.1f deg right  %.1f deg up  %.0f m", bestName, bestErr, bestUp, bestDist), kDim});
                return;
            }
            const char *kindName = best.kind == kPed ? "Ped" : best.kind == kVeh ? "Vehicle" : "Object";
            auto pos = [&](const Pose &p) { return fmt<400>("pos %.1f  %.1f  %.1f", p.pos[0], p.pos[1], p.pos[2]); };
            // the model, where it comes from and the position: the same three lines for a ped, a vehicle and an object
            auto identity = [&](const std::string &name, const char *noName, int model, const std::string &source) {
                s.lines.push_back({fmt<400>("model  %s  (id %d)", name.empty() ? noName : name.c_str(), model), kNormal});
                s.lines.push_back({"source  " + source, source == "disc" ? kNormal : kWarn});
                s.lines.push_back({pos(best.pose), kNormal});
            };
            if (best.kind == kPed)
            {
                aimbar::PedInfo pi;
                if (aimbar::describePed(best.addr, pi))
                {
                    s.lines.push_back({fmt<400>("%s  %s", kindName, pi.dead ? "(dead)" : ""), kHeader});
                    identity(pi.name, "?", pi.model, pi.source);
                    s.lines.push_back({fmt<400>("distance  %.1f m", pi.distance), kNormal});
                    s.lines.push_back({fmt<400>("health  %.0f / %.0f   armour %.0f", pi.health, pi.maxHealth, pi.armour), kNormal});
                    if (pi.pedType >= 0)
                        s.lines.push_back({fmt<400>("ped type  %d", pi.pedType), kDim});
                }
            }
            else if (best.kind == kVeh)
            {
                VehicleInfo vi;
                if (describeVehicle(best.addr, vi))
                {
                    s.lines.push_back({kindName, kHeader});
                    identity(vi.name, "?", vi.model, vi.source);
                    s.lines.push_back({fmt<400>("distance  %.1f m   speed %.0f km/h", vi.distance, vi.speedKmh), kNormal});
                    s.lines.push_back({fmt<400>("health  %.0f / 1000", vi.health), kNormal});
                    aimbar::PedInfo dr;
                    if (vi.driver && aimbar::describePed(vi.driver, dr))
                        s.lines.push_back({fmt<400>("driver  %s  (id %d)", dr.name.empty() ? "?" : dr.name.c_str(), dr.model), kDim});
                }
            }
            else
            {
                ObjectInfo oi;
                if (describeObject(best.addr, oi))
                {
                    s.lines.push_back({kindName, kHeader});
                    identity(oi.name, "(name not kept)", oi.model, oi.source);
                    s.lines.push_back({fmt<400>("distance  %.1f m", oi.distance), kNormal});
                    s.lines.push_back({"health  n/a", kDim});
                }
            }
            s.lines.push_back({fmt<400>("entity  %08x", best.addr), kDim});
            if (*how)
                s.lines.push_back({std::string("picked by  ") + how, kDim});
            BoxItem b;
            corners(best, b.corner);
            b.r = 255, b.g = 214, b.b = 64;
            b.strong = true;
            s.boxes.push_back(b);
        }

        void infoLines(Snapshot &s)
        {
            const uint32_t pl = rd32(kPlayersPed);
            s.lines.push_back({"Player", kHeader});
            if (!inRam(pl, kPedSize))
                s.lines.push_back({"no player yet", kDim});
            else
            {
                const Pose p = poseOf(pl);
                const uint32_t veh = playerVehicle();
                float heading = std::atan2(-p.fwd[0], p.fwd[1]) * 180.0f / 3.14159265f; // 0 = north, counter-clockwise as the trainer's
                if (heading < 0.0f)
                    heading += 360.0f;
                const uint32_t sp = veh ? veh : pl;
                const float speed = std::sqrt(rdf(sp + kEntMoveSpeed) * rdf(sp + kEntMoveSpeed) + rdf(sp + kEntMoveSpeed + 4) * rdf(sp + kEntMoveSpeed + 4) +
                                              rdf(sp + kEntMoveSpeed + 8) * rdf(sp + kEntMoveSpeed + 8)) * 180.0f; // game units per frame -> km/h
                s.lines.push_back({fmt<400>("pos  %.1f  %.1f  %.1f", p.pos[0], p.pos[1], p.pos[2]), kNormal});
                s.lines.push_back({fmt<400>("heading  %.0f deg   speed %.0f km/h", heading, std::isfinite(speed) ? speed : 0.0f), kNormal});
                const uint32_t area = rd32(kCurrArea);
                s.lines.push_back({area == 0 ? std::string("area  outside (interior 0)") : fmt<400>("area  interior %u", area), kNormal});
                s.lines.push_back({fmt<400>("health  %.0f", rdf(pl + kPedHealth)), kNormal});
                if (veh)
                {
                    VehicleInfo vi;
                    if (describeVehicle(veh, vi))
                        s.lines.push_back({fmt<400>("vehicle  %s (id %d)  health %.0f", vi.name.empty() ? "?" : vi.name.c_str(), vi.model, vi.health), kNormal});
                }
            }
            s.lines.push_back({"Pools (used / limit)", kHeader});
            struct P { const char *n; uint32_t ptr, item; } pools[] = {{"peds", kPedPoolPtr, kPedSize}, {"vehicles", kVehPoolPtr, kVehSize}, {"objects", kObjPoolPtr, kObjSize},
                                                                       {"buildings", kBldPoolPtr, kBldSize}, {"dummies", kDummyPoolPtr, kBldSize}};
            for (const P &q : pools)
            {
                const Pool pool = readPool(q.ptr, q.item);
                if (!pool.ok)
                {
                    s.lines.push_back({fmt<400>("%s  n/a", q.n), kDim});
                    continue;
                }
                const uint32_t used = pool.used();
                s.lines.push_back({fmt<400>("%s  %u / %u", q.n, used, pool.size), used * 10u >= pool.size * 9u ? kWarn : kNormal});
            }
            s.lines.push_back({"Mods and scripts", kHeader});
            if (mods::ModDisc *md = mods::current())
            {
                const auto active = md->enabledMods();
                std::string names;
                for (size_t i = 0; i < active.size(); ++i)
                    names += (i ? ", " : "") + active[i].name;
                s.lines.push_back({fmt<400>("active mods  %zu", active.size()), kNormal});
                if (!active.empty())
                    s.lines.push_back({names, kDim});
            }
            else
                s.lines.push_back({"active mods  off", kDim});
            s.lines.push_back({fmt<400>("CLEO scripts running  %zu", cleo::runningScripts().size()), kNormal});
            s.lines.push_back({fmt<400>("Lua mod scripts running  %d", lua::runningCount()), kNormal});
            s.lines.push_back({"Memory", kHeader});
            const uint32_t used = rd32(kStreamingUsed), avail = rd32(kStreamingAvailable);
            if (avail > 0 && avail < 0x10000000u)
                s.lines.push_back({fmt<400>("models  %.1f / %.1f MB", used / 1048576.0, avail / 1048576.0), used * 10ull >= avail * 9ull ? kWarn : kNormal});
            s.lines.push_back({fmt<400>("EE RAM  %u MB   extra heap  %.1f MB", limits::guestRamTop() / (1024u * 1024u), limits::extraHeapBytes() / 1048576.0), kNormal});
        }

        void boxLines(Snapshot &s)
        {
            if (!s.view.ok)
            {
                s.lines.push_back({"Boxes", kHeader});
                s.lines.push_back({"no camera (not in the game yet)", kDim});
                return;
            }
            const std::vector<Ent> peds = nearby(kPed, s.view, 60.0f, 24), vehs = nearby(kVeh, s.view, 90.0f, 24);
            s.lines.push_back({fmt<400>("Boxes   peds %zu   vehicles %zu", peds.size(), vehs.size()), kHeader});
            for (const Ent &e : peds)
            {
                BoxItem b;
                corners(e, b.corner);
                aimbar::PedInfo pi;
                const bool ok = aimbar::describePed(e.addr, pi);
                b.label = fmt<400>("%s %d  %.0fm%s", ok && !pi.name.empty() ? pi.name.c_str() : "ped", e.model, e.dist, ok && pi.dead ? " dead" : "");
                if (ok && pi.dead)
                    b.r = 150, b.g = 150, b.b = 150;
                else
                    b.r = 90, b.g = 230, b.b = 120;
                s.boxes.push_back(b);
            }
            for (const Ent &e : vehs)
            {
                BoxItem b;
                corners(e, b.corner);
                VehicleInfo vi;
                const bool ok = describeVehicle(e.addr, vi);
                b.label = fmt<400>("%s %d  %.0fm", ok && !vi.name.empty() ? vi.name.c_str() : "veh", e.model, e.dist);
                b.r = 255, b.g = 150, b.b = 60;
                s.boxes.push_back(b);
            }
        }

        Snapshot collect(Page p)
        {
            Snapshot s;
            s.page = p;
            s.view = overlaysync::shownView(); // [sa] the camera of the picture on screen (SA_OVERLAY_SYNC=0: readView(), live)
            if (p == Page::Target)
                targetLines(s);
            else if (p == Page::Info)
                infoLines(s);
            else if (p == Page::Boxes)
                boxLines(s);
            return s;
        }

        std::string stateText(const Snapshot &s)
        {
            std::string t = std::string("page=") + pageName(s.page);
            if (s.page == Page::Perf)
                return t + " " + ps2perf::summaryLine();
            for (const Line &l : s.lines)
                t += " | " + l.text;
            if (s.page == Page::Boxes)
                t += fmt<400>(" | boxes=%zu", s.boxes.size());
            return t;
        }

        // ---- drawing ----
        void drawBoxes(const Snapshot &s, ImDrawList *dl, float px0, float py0, float pw, float ph)
        {
            const ui::theme::Metrics &m = ui::theme::metrics();
            const float lw = std::max(1.5f, m.px * 2.0f), fs = ui::theme::snap(std::max(m.small * 0.9f, 10.0f));
            static const int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
            ImFont *font = ui::theme::font();
            dl->PushClipRect(ImVec2(px0, py0), ImVec2(px0 + pw, py0 + ph), true);
            for (const BoxItem &b : s.boxes)
            {
                ImVec2 pt[8];
                bool vis[8];
                for (int i = 0; i < 8; ++i)
                {
                    float sx, sy;
                    vis[i] = project(s.view, b.corner[i], sx, sy);
                    if (vis[i])
                        pt[i] = ImVec2(px0 + sx * pw, py0 + sy * ph);
                }
                const ImU32 col = IM_COL32(b.r, b.g, b.b, b.strong ? 255 : 220), shadow = IM_COL32(0, 0, 0, 150);
                float minX = 1e9f, minY = 1e9f, maxX = -1e9f;
                bool any = false;
                for (int i = 0; i < 8; ++i)
                    if (vis[i])
                    {
                        any = true;
                        minX = std::min(minX, pt[i].x), maxX = std::max(maxX, pt[i].x), minY = std::min(minY, pt[i].y);
                    }
                for (const auto &e : edges)
                    if (vis[e[0]] && vis[e[1]])
                    {
                        dl->AddLine(pt[e[0]], pt[e[1]], shadow, lw + m.px * 2.0f);
                        dl->AddLine(pt[e[0]], pt[e[1]], col, lw);
                    }
                if (any && !b.label.empty())
                {
                    const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, b.label.c_str());
                    const float tx = std::clamp((minX + maxX) * 0.5f - ts.x * 0.5f, px0 + 2.0f, px0 + pw - ts.x - 2.0f);
                    const float ty = std::clamp(minY - ts.y - 3.0f, py0 + 2.0f, py0 + ph - ts.y - 2.0f);
                    dl->AddRectFilled(ImVec2(tx - 3.0f, ty - 1.0f), ImVec2(tx + ts.x + 3.0f, ty + ts.y + 1.0f), IM_COL32(0, 0, 0, 170), 3.0f);
                    dl->AddText(font, fs, ImVec2(tx, ty), col, b.label.c_str());
                }
            }
            dl->PopClipRect();
        }

        void drawPanel(const Snapshot &s, ImDrawList *dl)
        {
            const ui::theme::Metrics &m = ui::theme::metrics();
            const ui::theme::Palette &pal = ui::theme::palette();
            ImFont *font = ui::theme::font();
            const float margin = std::max(6.0f, m.mm * 1.5f), pad = std::max(6.0f, m.mm * 1.5f);
            const float availW = m.x1 - m.x0 - margin * 2.0f, availH = m.y1 - m.y0 - margin * 2.0f;
            if (availW < 80.0f || availH < 60.0f)
                return;
            // the footer: how to change the page on this device
            using ui::prompts::Act;
            using ui::prompts::Hint;
            std::vector<Hint> hints;
            Hint f3;
            // the live key (Ctrl+Shift+F3 on a new install); without one, the trainer menu's Tools tab
            const std::string f3Key = core::toolkeys::toolKeyLabel(core::toolkeys::Tool::DebugOverlay);
            f3.act = Act::Text, f3.label = "next page",
            f3.key = core::toolkeys::keylessScreen() ? std::string("Trainer > Tools") : f3Key.empty() ? std::string(platform::keyName(settings::value("controls.trainer_key"))) + " > Tools" : f3Key;
            hints.push_back(f3);
            Hint other;
            other.act = Act::Text, other.pad = other.touch = "Settings > Support > Reports and debug > Debug overlay page";
            hints.push_back(other);
            const std::vector<ui::prompts::Item> items = ui::prompts::items(hints);

            // one text size for the whole panel: the body size, smaller (down to 70 %) until the lines fit the screen
            float size = m.body;
            auto height = [&](float sz) {
                float h = pad * 2.0f + sz * 1.25f * static_cast<float>(s.lines.size()) + (items.empty() ? 0.0f : sz * 1.5f);
                for (size_t i = 1; i < s.lines.size(); ++i)
                    h += s.lines[i].tone == kHeader ? sz * 0.35f : 0.0f;
                return h;
            };
            while (size > m.body * 0.7f && height(size) > availH)
                size = ui::theme::snap(size * 0.92f);
            float w = 0.0f;
            for (const Line &l : s.lines)
                w = std::max(w, font->CalcTextSizeA(size, FLT_MAX, 0.0f, l.text.c_str()).x);
            w = std::min(std::max(w + pad * 2.0f, size * 12.0f), availW);
            const float x0 = m.x0 + margin, y0 = m.y0 + margin, h = std::min(height(size), availH);
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), ui::theme::withAlpha(pal.panel, 0.86f), pad * 0.6f);
            dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), pal.edge, pad * 0.6f, 0, m.px);
            float y = y0 + pad;
            dl->PushClipRect(ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), true);
            for (size_t i = 0; i < s.lines.size(); ++i)
            {
                const Line &l = s.lines[i];
                if (i > 0 && l.tone == kHeader)
                    y += size * 0.35f;
                const ImU32 col = l.tone == kHeader ? pal.accentHi : l.tone == kDim ? pal.dim : l.tone == kWarn ? pal.gold : pal.text;
                if (l.tone == kHeader)
                    ui::theme::bold(dl, size, x0 + pad, y, col, l.text.c_str());
                else
                    ui::theme::text(dl, size, x0 + pad, y, x0 + w - pad, col, l.text);
                y += size * 1.25f;
            }
            if (!items.empty())
                ui::prompts::draw(dl, x0 + pad, y + size * 0.55f, x0 + w - pad, ui::theme::snap(size * 0.85f), items, pal.dim, 1);
            dl->PopClipRect();
        }
    }

    bool describeVehicle(uint32_t addr, VehicleInfo &out)
    {
        out = VehicleInfo{};
        if (!readPool(kVehPoolPtr, kVehSize).contains(addr))
            return false;
        out.valid = true;
        out.veh = addr;
        out.model = rd16s(addr + kEntModel);
        out.health = rdf(addr + kVehHealth);
        if (!std::isfinite(out.health))
            out.health = 0.0f;
        const modelorigin::Origin o = modelorigin::originOf(modelorigin::Kind::Vehicle, out.model, true); // sa_model_origin.h
        out.name = o.name;
        out.source = o.source;
        const float sx = rdf(addr + kEntMoveSpeed), sy = rdf(addr + kEntMoveSpeed + 4), sz = rdf(addr + kEntMoveSpeed + 8);
        const float sp = std::sqrt(sx * sx + sy * sy + sz * sz) * 180.0f; // game units per frame -> km/h
        out.speedKmh = std::isfinite(sp) ? sp : 0.0f;
        const uint32_t drv = rd32(addr + kVehDriver);
        out.driver = readPool(kPedPoolPtr, kPedSize).contains(drv) ? drv : 0u;
        out.distance = distToPlayer(poseOf(addr));
        return true;
    }

    bool describeObject(uint32_t addr, ObjectInfo &out)
    {
        out = ObjectInfo{};
        if (!readPool(kObjPoolPtr, kObjSize).contains(addr))
            return false;
        out.valid = true;
        out.obj = addr;
        out.model = rd16s(addr + kEntModel);
        const modelorigin::Origin o = modelorigin::originOf(modelorigin::Kind::Object, out.model, true);
        out.name = o.name;
        out.source = o.source;
        out.distance = distToPlayer(poseOf(addr));
        return true;
    }

    Page page()
    {
        std::lock_guard<std::mutex> lock(g_mu);
        return g_page;
    }

    void setPage(Page p)
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_page = p;
        ps2perf::setOverlay(p == Page::Perf); // under the lock: frame() must not see one without the other
    }

    void cycle() { setPage(static_cast<Page>((static_cast<int>(page()) + 1) % static_cast<int>(Page::Count))); }

    void install()
    {
        ps2perf::setF3Hook([] { cycle(); });
        ps2control::addCommand("dbg", [](const std::string &args, ps2control::Reply reply) {
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            if (verb == "f3")
            {
                if (rest.empty())
                    cycle();
                else
                {
                    int n = -1;
                    for (int i = 0; i < static_cast<int>(Page::Count); ++i)
                        if (rest == pageName(static_cast<Page>(i)))
                            n = i;
                    if (n < 0 && std::isdigit(static_cast<unsigned char>(rest[0])))
                        n = std::atoi(rest.c_str());
                    if (n < 0 || n >= static_cast<int>(Page::Count))
                        return reply("error usage: dbg f3 [off|perf|target|info|boxes|0-4]");
                    setPage(static_cast<Page>(n));
                }
                return reply(std::string("ok page=") + pageName(page()));
            }
            if (verb == "only")
            {
                g_only.store(static_cast<uint32_t>(std::strtoul(rest.c_str(), nullptr, 16)));
                return reply("ok");
            }
            if (verb == "state")
            {
                std::lock_guard<std::mutex> lock(g_mu);
                return reply("ok " + g_stateText);
            }
            reply("error usage: dbg f3 [page] | dbg state | dbg only ADDR");
        });
    }

    void registerSettings()
    {
        settings::Spec s = settings::Rows{"Expert", "Debug"}.spec(
            "debug.overlay_page", "Debug overlay",
            "What the debug overlay shows.",
            settings::Type::Choice, 0, "SA_DBG_PAGE");
        s.choices = {{"Off", 0}, {"Performance", 1}, {"Target", 2}, {"Info", 3}, {"Boxes", 4}};
        s.transient = true;
        s.helpExtra = [] { return core::toolkeys::keyHint(core::toolkeys::Tool::DebugOverlay, TR_NOOP("{0} shows the next page.")); }; // the live key
        s.onChange = [](int v) {
            // [sa] applyAll() calls this once at start with the page's default (Off) after "Stats overlay" has switched the panel on: only a
            // real change of page may touch the overlay, or a saved Stats overlay = On was switched off at every start
            const Page want = static_cast<Page>(std::clamp(v, 0, static_cast<int>(Page::Count) - 1));
            if (page() != want)
                setPage(want);
        };
        s.read = [] { return static_cast<int>(page()); };
        settings::add(s);
    }

    void frame(bool menuOpen)
    {
        // the stats overlay switch (Settings > Expert) and this selector are one: follow a change made behind our back
        {
            const bool perfOn = ps2perf::overlayOn();
            std::lock_guard<std::mutex> lock(g_mu);
            if (perfOn && g_page == Page::Off)
                g_page = Page::Perf;
            else if (!perfOn && g_page == Page::Perf)
                g_page = Page::Off;
            else if (perfOn && g_page != Page::Perf)
                g_page = Page::Perf; // switched on behind our back (Settings > Expert > Stats overlay)
        }
        const Page p = page();
        if (p == Page::Off || p == Page::Perf)
        {
            Snapshot s;
            s.page = p;
            std::lock_guard<std::mutex> lock(g_mu);
            g_stateText = stateText(s);
            return;
        }
        const Snapshot s = collect(p);
        {
            std::lock_guard<std::mutex> lock(g_mu);
            g_stateText = stateText(s);
        }
        if (menuOpen)
            return;
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        float px0 = 0, py0 = 0, pw = 0, ph = 0;
        const float aspect = present::displayAspect(true);
        present::fitRect(aspect, aspect, vp->Size.x, vp->Size.y, px0, py0, pw, ph);
        if (s.view.ok && pw > 8.0f && ph > 8.0f && !s.boxes.empty())
            drawBoxes(s, dl, px0 + vp->Pos.x, py0 + vp->Pos.y, pw, ph);
        // [sa] the Target page's ray: a small cross where it goes (the same place the pick uses, in the picture rectangle, so it follows Hor+ / pillarbox)
        if (s.page == Page::Target && s.view.ok && pw > 8.0f && ph > 8.0f && !sa_env::isSet("SA_DBG_NOCROSS"))
        {
            float cx, cy;
            crosshair(s.view, cx, cy);
            const ui::theme::Metrics &m = ui::theme::metrics();
            const float x = px0 + vp->Pos.x + cx * pw, y = py0 + vp->Pos.y + cy * ph, r = std::max(6.0f, m.mm * 2.0f), w = std::max(1.5f, m.px * 1.5f);
            const bool hit = s.lines.size() > 1 && s.lines[1].text.rfind("nothing", 0) != 0 && s.lines[1].text.rfind("camera", 0) != 0;
            const ImU32 col = hit ? IM_COL32(120, 255, 120, 235) : IM_COL32(255, 255, 255, 220), sh = IM_COL32(0, 0, 0, 170);
            const ImVec2 hs[2][2] = {{ImVec2(x - r, y), ImVec2(x + r, y)}, {ImVec2(x, y - r), ImVec2(x, y + r)}};
            for (const auto &l : hs)
                dl->AddLine(l[0], l[1], sh, w + m.px * 2.0f);
            for (const auto &l : hs)
                dl->AddLine(l[0], l[1], col, w);
        }
        drawPanel(s, dl);
    }
}
