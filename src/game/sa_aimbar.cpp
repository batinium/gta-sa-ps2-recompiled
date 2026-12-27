// [sa] See sa_aimbar.h.
#include "game/sa_aimbar.h"
#include "util/vec3.h" // sa_util::dist3 / dist3Sq

#include "game/sa_addr.h"
#include "game/sa_camview.h"
#include "game/sa_overlaysync.h"
#include "game/sa_guest.h"

#include "game/sa_controls.h"
#include "game/sa_model_origin.h"
#include "game/sa_net.h"
#include "game/sa_trainer.h"
#include "ps2_runtime.h"
#include "game/sa_trainer_lists.h"
#include "imgui.h"
#include "game/sa_display.h"
#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/theme.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace gtasa::aimbar
{
    namespace
    {
        // ---- the game's state (SLUS_209.46 v1.03) ----
        using addr::kPlayersPed, addr::kPedPoolPtr; // game addresses: sa_addr.h
        constexpr uint32_t kPedSize = 0x810u;
        constexpr uint32_t kPedModel = 0x22u, kPedHealth = 0x580u, kPedMaxHealth = 0x584u, kPedArmour = 0x588u, kPedLockTarget = 0x75Cu;
        constexpr uint32_t kPedWeapons = 0x5E0u, kPedActiveSlot = 0x758u;
        using sa_guest::inRam, sa_guest::rd32, sa_guest::rdf, sa_guest::rd16s, sa_guest::rd8; // guest RAM readers: sa_guest.h

        struct Pool
        {
            uint32_t objs = 0, flags = 0, size = 0;
            bool ok = false;
        };
        Pool pedPool()
        {
            Pool p;
            const uint32_t pl = rd32(kPedPoolPtr);
            if (!inRam(pl, 0x14))
                return p;
            p.objs = rd32(pl);
            p.flags = rd32(pl + 4);
            p.size = rd32(pl + 8);
            p.ok = p.size > 0 && p.size < 0x10000u && inRam(p.objs, kPedSize) && inRam(p.flags, 1);
            return p;
        }
        bool inPool(const Pool &p, uint32_t ped)
        {
            if (!p.ok || ped < p.objs || (ped - p.objs) % kPedSize)
                return false;
            const uint32_t i = (ped - p.objs) / kPedSize;
            return i < p.size && !(rd8(p.flags + i) & 0x80) && inRam(ped, kPedSize);
        }
        bool pedPos(uint32_t ped, float p[3])
        {
            const uint32_t m = rd32(ped + 0x14u);
            const uint32_t a = inRam(m, 0x40) ? m + 0x30u : ped + 4u;
            for (int i = 0; i < 3; ++i)
                p[i] = rdf(a + 4u * static_cast<uint32_t>(i));
            return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
        }

        // the aim camera: the cam in use, its mode (+0x0C: 53 = aim weapon, 7 = sniper scope) and field of view (sa_camview.h)
        using camview::View, camview::readView, camview::project, camview::crosshair;

        // range of the weapon in hand (metres, close to weapon.dat), 0 = not a firearm
        float weaponRange(uint32_t player)
        {
            const int slot = rd8(player + kPedActiveSlot);
            if (slot > 12)
                return 0.0f;
            const int type = static_cast<int>(rd32(player + kPedWeapons + 0x1Cu * static_cast<uint32_t>(slot)));
            switch (type)
            {
            case 22: case 23: case 24: return 40.0f;       // pistols
            case 25: case 26: case 27: return 40.0f;       // shotguns
            case 28: case 29: case 32: return 45.0f;       // SMGs
            case 30: case 31: return 90.0f;                // assault rifles
            case 33: return 100.0f;                        // country rifle
            case 34: return 300.0f;                        // sniper
            case 37: return 6.0f;                          // flamethrower
            case 38: return 75.0f;                         // minigun
            case 35: case 36: return 55.0f;                // launchers
            default: return 0.0f;
            }
        }

        // closest distance between the ray p0 + t d (t >= 0, d unit) and the segment a..b; `t` = the ray parameter there
        float rayToSegment(const float p0[3], const float d[3], const float a[3], const float b[3], float &t)
        {
            const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const float w[3] = {p0[0] - a[0], p0[1] - a[1], p0[2] - a[2]};
            auto dot = [](const float *x, const float *y) { return x[0] * y[0] + x[1] * y[1] + x[2] * y[2]; };
            const float bb = dot(d, u), cc = dot(u, u), dd = dot(d, w), ee = dot(u, w);
            const float den = cc - bb * bb; // d is a unit vector
            // minimise |w + t d - s u|: t = bb s - dd, s from the normal equation
            float s = den > 1e-6f ? (bb * dd - ee) / -den : 0.0f;
            s = std::clamp(s, 0.0f, 1.0f);
            t = std::max(0.0f, bb * s - dd);
            float q[3] = {w[0] + t * d[0] - s * u[0], w[1] + t * d[1] - s * u[1], w[2] + t * d[2] - s * u[2]};
            return std::sqrt(dot(q, q));
        }

        // ---- the bar's state (main thread) and what `aimbar state` reports (any thread) ----
        struct Shown
        {
            uint32_t ped = 0;
            int model = -1;
            float frac = 1.0f, ghost = 1.0f, armour = 0.0f; // displayed (smoothed) health 0..1, the draining trail, armour 0..1
            float alpha = 0.0f;
            float lastSeen = -100.0f; // time the crosshair last pointed at it
            float sx = 0.5f, sy = 0.5f;
        };
        Shown g_s;
        double g_time = 0.0;
        std::mutex g_mu;
        char g_dbg[160] = "";
        std::atomic<uint32_t> g_only{0}; // `aimbar only ADDR`: a test aid, only this ped is a target (0 = any)
        struct Report
        {
            bool enabled = false, freeAim = false, visible = false, seen = false;
            PedInfo info;
            float sx = 0, sy = 0, alpha = 0, frac = 0, ghost = 0;
            int mode = 0;
        } g_rep;

        constexpr float kFade = 0.15f, kHold = 0.30f;

        bool aimingNow()
        {
            if (controls::context() != controls::Context::OnFoot || !controls::freeAimTargetHeld())
                return false;
            uint32_t pl = rd32(kPlayersPed);
            // Native MarkTarget remains visible until its expiry, even after the lock pointer is cleared.
            const bool nativeMark = (rd8(addr::kTargetMarkActive) & 1) &&
                                    rd32(addr::kTargetMarkUntil) > rd32(addr::kTimerMs);
            return inRam(pl, kPedSize) && rd32(pl + kPedLockTarget) == 0 && !nativeMark;
        }
    }

    bool describePed(uint32_t ped, PedInfo &out)
    {
        out = PedInfo{};
        if (!inPool(pedPool(), ped))
            return false;
        out.valid = true;
        out.ped = ped;
        out.model = rd16s(ped + kPedModel);
        out.health = rdf(ped + kPedHealth);
        out.maxHealth = rdf(ped + kPedMaxHealth);
        out.armour = rdf(ped + kPedArmour);
        if (!(out.maxHealth >= 1.0f && out.maxHealth < 1000.0f))
            out.maxHealth = 100.0f;
        if (!std::isfinite(out.health))
            out.health = 0.0f;
        if (!std::isfinite(out.armour))
            out.armour = 0.0f;
        net::playerCondition(ped, out.health, out.maxHealth, out.armour); // another player in multiplayer: their own health, not their copy's
        out.dead = out.health < 0.5f;
        // where the model comes from (sa_model_origin.h; a ped's .dff in an img is not looked at here)
        const modelorigin::Origin o = modelorigin::originOf(modelorigin::Kind::Ped, out.model, false);
        out.name = o.name;
        out.source = o.source;
        out.pedType = o.source == "disc" || o.source.rfind("replaced", 0) == 0 ? trainer::lists::pedType(out.model) : -1;
        float p[3], q[3];
        const uint32_t pl = rd32(kPlayersPed);
        if (pedPos(ped, p) && inRam(pl, kPedSize) && pedPos(pl, q))
            out.distance = sa_util::dist3(p, q); // util/vec3.h
        return true;
    }

    bool findTarget(PedInfo &out, float &sx, float &sy, bool interaction)
    {
        out = PedInfo{};
        const uint32_t player = rd32(kPlayersPed);
        const Pool pool = pedPool();
        if (!inRam(player, kPedSize) || !pool.ok)
            return false;
        const float armedRange = weaponRange(player);
        // Empty hands have no weapon range. Restrict interaction to nearby people.
        const float range = controls::freeAimTargetHeld() && armedRange <= 0.0f ? 15.0f : armedRange;
        const View v = interaction ? readView() : overlaysync::shownView(); // [sa] the camera of the picture on screen (SA_OVERLAY_SYNC=0: readView(), live)
        if (range <= 0.0f || !v.ok)
            return false;
        float cx, cy;
        crosshair(v, cx, cy);
        // the ray through the crosshair
        const float nx = 2.0f * cx - 1.0f, ny = 1.0f - 2.0f * cy;
        float d[3], len = 0.0f;
        for (int i = 0; i < 3; ++i)
        {
            d[i] = v.fwd[i] + nx * v.tanH * v.right[i] + ny * v.tanV * v.up[i];
            len += d[i] * d[i];
        }
        len = std::sqrt(len);
        if (!(len > 0.1f))
            return false;
        for (float &c : d)
            c /= len;
        float pp[3] = {0, 0, 0};
        const bool havePlayer = pedPos(player, pp);
        uint32_t best = 0;
        float bestT = 1e9f, nearMiss = 1e9f, nearT = 0.0f;
        int considered = 0;
        float np[3] = {0, 0, 0};
        for (uint32_t i = 0; i < pool.size; ++i)
        {
            if (rd8(pool.flags + i) & 0x80)
                continue;
            const uint32_t ped = pool.objs + i * kPedSize;
            if (ped == player || !inRam(ped, kPedSize) || (g_only.load() && ped != g_only.load()))
                continue;
            float hp = rdf(ped + kPedHealth), full = 0.0f, armour = 0.0f;
            net::playerCondition(ped, hp, full, armour);
            if (!(hp >= 0.5f))
                continue; // dead (or garbage)
            float p[3];
            if (!pedPos(ped, p))
                continue;
            if (havePlayer && std::fabs(p[0] - pp[0]) + std::fabs(p[1] - pp[1]) + std::fabs(p[2] - pp[2]) < 0.01f)
                continue; // still at the origin / on the player: not placed yet
            const float a[3] = {p[0], p[1], p[2] - 0.95f}, b[3] = {p[0], p[1], p[2] + 0.80f}; // feet .. head of a standing ped
            float t = 0.0f;
            const float dist = rayToSegment(v.pos, d, a, b, t);
            ++considered;
            if (dist < nearMiss)
                nearMiss = dist, nearT = t, std::memcpy(np, p, sizeof np);
            if (t < 0.5f || t > range + 3.0f)
                continue;
            if (dist > 0.40f + 0.012f * t) // the capsule plus a cone that grows with distance
                continue;
            if (t < bestT)
            {
                bestT = t;
                best = ped;
            }
        }
        const char *result = "ray";
        bool found = false;
        if (best)
        {
            result = "pool";
            if (describePed(best, out))
            {
                result = "distance";
                if (out.distance <= range + 2.0f)
                {
                    float h[3];
                    result = "projection";
                    if (overlaysync::shownHead(best, h) && project(v, h, sx, sy))
                        result = "ok", found = true;
                }
            }
        }
        {
            std::lock_guard<std::mutex> lock(g_mu);
            std::snprintf(g_dbg, sizeof g_dbg, "result=%s peds=%d nearmiss=%.2f at_t=%.1f range=%.0f rel=%.1f;%.1f;%.1f", result, considered, nearMiss, nearT, range, (np[0]-v.pos[0])*v.right[0]+(np[1]-v.pos[1])*v.right[1]+(np[2]-v.pos[2])*v.right[2], (np[0]-v.pos[0])*v.fwd[0]+(np[1]-v.pos[1])*v.fwd[1]+(np[2]-v.pos[2])*v.fwd[2], (np[0]-v.pos[0])*v.up[0]+(np[1]-v.pos[1])*v.up[1]+(np[2]-v.pos[2])*v.up[2]);
        }
        return found;
    }

    void install()
    {
        ps2control::addCommand("aimbar", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("only", 0) == 0) // aimbar only ADDR (hex; 0 = any ped): the target finder looks at that one ped (tests)
            {
                g_only.store(static_cast<uint32_t>(std::strtoul(args.c_str() + 4, nullptr, 16)));
                return reply("ok");
            }
            Report r;
            {
                std::lock_guard<std::mutex> lock(g_mu);
                r = g_rep;
            }
            char dbg[160];
            {
                std::lock_guard<std::mutex> lock(g_mu);
                std::memcpy(dbg, g_dbg, sizeof dbg);
            }
            char buf[900];
            std::snprintf(buf, sizeof buf,
                          "ok enabled=%d freeaim=%d mode=%d seen=%d visible=%d ped=%08x model=%d name=%s source=\"%s\" health=%.1f max=%.1f armour=%.1f "
                          "type=%d dist=%.1f frac=%.3f ghost=%.3f alpha=%.2f screen=%.3f,%.3f dbg=[%s]",
                          r.enabled, r.freeAim, r.mode, r.seen, r.visible, r.info.valid ? r.info.ped : 0u, r.info.model,
                          r.info.name.empty() ? "-" : r.info.name.c_str(), r.info.source.c_str(), r.info.health, r.info.maxHealth, r.info.armour,
                          r.info.pedType, r.info.distance, r.frac, r.ghost, r.alpha, r.sx, r.sy, dbg);
            reply(buf);
        });
    }

    void frame(bool menuOpen)
    {
        const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
        g_time += dt;
        const bool enabled = settings::value("controls.aim_health_bar") != 0;
        const bool aiming = !menuOpen && aimingNow();
        PedInfo info;
        float sx = 0.5f, sy = 0.5f;
        const bool seen = aiming && findTarget(info, sx, sy);
        Report rep;
        rep.enabled = enabled;
        rep.freeAim = aiming;
        rep.seen = seen;
        rep.mode = readView().mode;

        Shown &s = g_s;
        if (!aiming)
            s = {}; // the game can draw its own lock marker immediately
        if (enabled && seen)
        {
            if (s.ped != info.ped || s.model != info.model) // another ped: its own value, no drain from the last one
            {
                s.ped = info.ped;
                s.model = info.model;
                s.frac = s.ghost = std::clamp(info.health / info.maxHealth, 0.0f, 1.0f);
                s.armour = std::clamp(info.armour / 100.0f, 0.0f, 1.0f);
            }
            s.lastSeen = static_cast<float>(g_time);
            s.sx = sx;
            s.sy = sy;
        }
        // the held ped (the crosshair slipped off for a moment): still the same, alive and in the pool
        PedInfo cur;
        bool curOk = s.ped && describePed(s.ped, cur) && cur.model == s.model && !cur.dead;
        const bool hold = enabled && aiming && curOk && static_cast<float>(g_time) - s.lastSeen < kHold;
        if (curOk)
        {
            const float wantF = std::clamp(cur.health / cur.maxHealth, 0.0f, 1.0f);
            const float wantA = std::clamp(cur.armour / 100.0f, 0.0f, 1.0f);
            const float k = 1.0f - std::exp(-dt / 0.08f), kg = 1.0f - std::exp(-dt / 0.45f);
            s.frac += (wantF - s.frac) * k;
            s.armour += (wantA - s.armour) * k;
            s.ghost = wantF > s.ghost ? wantF : s.ghost + (wantF - s.ghost) * kg;
        }
        // keep the place of the held ped moving with it
        if (hold && !seen)
        {
            View v = overlaysync::shownView(); // [sa] the picture's camera and ped (sa_overlaysync.h)
            float h[3];
            if (v.ok && overlaysync::shownHead(s.ped, h))
            {
                float x, y;
                if (project(v, h, x, y))
                    s.sx = x, s.sy = y;
            }
        }
        const float target = (hold || (enabled && seen)) ? 1.0f : 0.0f;
        const float step = dt / kFade;
        s.alpha = target > s.alpha ? std::min(target, s.alpha + step) : std::max(target, s.alpha - step);
        if (s.alpha <= 0.0f && !hold)
            s.ped = 0;

        rep.visible = s.alpha > 0.01f && curOk;
        rep.info = curOk ? cur : info;
        rep.sx = s.sx;
        rep.sy = s.sy;
        rep.alpha = s.alpha;
        rep.frac = s.frac;
        rep.ghost = s.ghost;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            g_rep = rep;
        }
        if (!rep.visible || menuOpen)
            return;

        // ---- draw: the HUD health bar's look (black frame, red fill darker towards the bottom, white armour bar above) ----
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        float px0 = 0, py0 = 0, pw = 0, ph = 0;
        const float aspect = present::displayAspect(true);
        present::fitRect(aspect, aspect, vp->Size.x, vp->Size.y, px0, py0, pw, ph);
        if (pw < 8.0f || ph < 8.0f)
            return;
        px0 += vp->Pos.x;
        py0 += vp->Pos.y;
        const ui::theme::Metrics &m = ui::theme::metrics();
        const float w = std::round(std::max(ph * 0.16f, 12.0f * m.mm) * std::clamp(m.scale, 0.75f, 1.6f));
        const float h = std::max(5.0f, std::round(w * 0.075f));
        const float edge = std::max(1.0f, std::round(h * 0.16f));
        const float cxp = std::clamp(px0 + s.sx * pw, px0 + w * 0.5f + 4.0f, px0 + pw - w * 0.5f - 4.0f);
        const float yb = std::clamp(py0 + s.sy * ph - h * 0.5f, py0 + h * 3.0f, py0 + ph - h * 2.0f); // bottom of the health bar
        const float x0 = std::round(cxp - w * 0.5f), x1 = x0 + w;
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        const float a = s.alpha * s.alpha * (3.0f - 2.0f * s.alpha); // eased fade
        auto col = [&](int r, int g, int b, float al) { return IM_COL32(r, g, b, static_cast<int>(std::clamp(al * a, 0.0f, 1.0f) * 255.0f)); };
        // [sa] AIMSTYLE: instead of a bar a small arrow or three rotating wedges, coloured by health
        // (green full, yellow half, red low: the colours of the game's own lock-on marker), smaller for a ped farther away
        const int style = settings::value("controls.aim_bar_style");
        if (style == 2)
        {
            const float f = std::clamp(s.frac, 0.0f, 1.0f);
            const int r = static_cast<int>(255.0f * std::clamp(2.0f * (1.0f - f), 0.0f, 1.0f));
            const int g = static_cast<int>(255.0f * std::clamp(2.0f * f, 0.0f, 1.0f));
            // [sa] The native target mark has three inward pointing wedges, 120 degrees apart.
            // The picture's head anchor is shared with the other health styles.
            const float x = s.sx, y = s.sy;
            if (x < 0.0f || x > 1.0f || y < 0.0f || y > 1.0f)
                return;
            const float mx = px0 + x * pw, my = py0 + y * ph;
            const float scale = std::clamp(10.0f / (rep.info.distance + 3.0f), 0.3f, 1.2f) * ph / 448.0f;
            const float inner = 5.0f * scale, outer = 25.0f * scale;
            for (int i = 0; i < 3; ++i)
            {
                const float angle = static_cast<float>(std::fmod(g_time * 1.5, 6.283185307)) + i * 2.0943951f;
                const ImVec2 tip(mx + inner * std::cos(angle), my + inner * std::sin(angle));
                const ImVec2 left(mx + outer * std::cos(angle - 0.2617994f), my + outer * std::sin(angle - 0.2617994f));
                const ImVec2 right(mx + outer * std::cos(angle + 0.2617994f), my + outer * std::sin(angle + 0.2617994f));
                dl->AddTriangleFilled(tip, left, right, col(0, 0, 0, 1.0f));
                const ImVec2 mid((tip.x + left.x + right.x) / 3.0f, (tip.y + left.y + right.y) / 3.0f);
                auto inset = [&](ImVec2 p) { return ImVec2(mid.x + (p.x - mid.x) * 0.75f, mid.y + (p.y - mid.y) * 0.75f); };
                dl->AddTriangleFilled(inset(tip), inset(left), inset(right), col(r, g, 0, 1.0f));
            }
            return;
        }
        if (style == 1)
        {
            const float f = std::clamp(s.frac, 0.0f, 1.0f);
            const int r = static_cast<int>(255.0f * std::clamp(2.0f * (1.0f - f), 0.0f, 1.0f));
            const int g = static_cast<int>(255.0f * std::clamp(2.0f * f, 0.0f, 1.0f));
            const float sz = std::max(w * 0.14f * std::clamp(10.0f / std::max(rep.info.distance, 1.0f), 0.55f, 1.0f), 7.0f);
            const float ty = std::clamp(py0 + s.sy * ph, py0 + sz * 1.6f + edge, py0 + ph - edge * 1.5f);
            const ImVec2 p0(cxp - sz, ty - sz * 1.6f), p1(cxp + sz, ty - sz * 1.6f), p2(cxp, ty);
            dl->AddTriangleFilled(ImVec2(p0.x - edge, p0.y - edge), ImVec2(p1.x + edge, p1.y - edge), ImVec2(p2.x, p2.y + edge * 1.5f), col(0, 0, 0, 0.85f));
            dl->AddTriangleFilled(p0, p1, p2, col(r, g, 30, 1.0f));
            return;
        }
        // armour above the health bar (as the HUD shows it above), only when there is some
        if (s.armour > 0.01f)
        {
            const float ah = std::max(4.0f, std::round(h * 0.75f)), ay1 = yb - h - edge * 2.0f, ay0 = ay1 - ah;
            dl->AddRectFilled(ImVec2(x0 - edge, ay0 - edge), ImVec2(x1 + edge, ay1 + edge), col(0, 0, 0, 0.85f));
            dl->AddRectFilled(ImVec2(x0, ay0), ImVec2(x1, ay1), col(40, 40, 40, 1.0f));
            dl->AddRectFilled(ImVec2(x0, ay0), ImVec2(x0 + w * s.armour, ay1), col(221, 221, 221, 1.0f));
        }
        dl->AddRectFilled(ImVec2(x0 - edge, yb - h - edge), ImVec2(x1 + edge, yb + edge), col(0, 0, 0, 0.85f));
        dl->AddRectFilled(ImVec2(x0, yb - h), ImVec2(x1, yb), col(30, 4, 4, 1.0f));
        const float gx = x0 + w * std::clamp(s.ghost, 0.0f, 1.0f), fx = x0 + w * std::clamp(s.frac, 0.0f, 1.0f);
        if (gx > fx + 0.5f) // the part that just drained
            dl->AddRectFilled(ImVec2(fx, yb - h), ImVec2(gx, yb), col(240, 200, 120, 0.9f));
        if (fx > x0 + 0.5f)
            dl->AddRectFilledMultiColor(ImVec2(x0, yb - h), ImVec2(fx, yb), col(176, 21, 25, 1.0f), col(176, 21, 25, 1.0f), col(88, 11, 13, 1.0f),
                                        col(88, 11, 13, 1.0f));
    }
}
