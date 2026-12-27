// [sa] Physics sanity guard: see sa_physguard.h.
//
// The game state (SLUS_209.46 v1.03, read from the EE code):
// - CPhysical: +0x14 matrix (rows right / forward / up at +0x00 / +0x10 / +0x20, position at +0x30), +0x44 move speed,
//   +0x50 turn speed (per 1/50 s step). Pools (CPool*: +0 objects, +4 flag bytes 0x80 = free, +8 size): peds $gp+0x828
//   (0x810 bytes each), vehicles $gp+0x82C (0xA80), objects $gp+0x834 (0x19C).
// - 0x24F110 (CPhysical::CheckCollision; entity in $a0) takes the entity's bounding rectangle (virtual GetBoundRect), turns it
//   into world sector numbers x = (int)floor(left / 50 + 60) ... and walks `for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++)`
//   calling ProcessCollisionSectorList(entity, x, y) (0x259720, which clamps x / y to the map). Nothing clamps the loop itself:
//   a position of +-3e36 (what a move speed that is not a number makes of the position in one step: the EE's float unit turns
//   NaN / infinity into +-max) converts to 0x7FFFFFFF, x0 = x1 = 0x7FFFFFFF, and `x++` wraps to -2^31: four billion sector
//   walks, the game thread never ends its frame while the window keeps showing the last picture. That is the stop found by
//   `sample` after rapid trainer teleports with a car that fell through the floor and flew off (game thread in 0x24F110 ->
//   0x259720, PC 0x24F3B0), and the same stop is made at will by giving the player's car a NaN speed (`physguard nan`,
//   SA_PHYS_GUARD=0).
// Guard (SA_PHYS_GUARD=0 off, =2 only logs):
// - before CheckCollision runs for an entity, its position, matrix and speeds are checked: a move / turn speed that is not
//   finite or absurd (> 1800 km/h, > 20 rad per step) is slowed down / set to rest; a position or matrix that is not finite or
//   far outside the map is put back where the entity last was sane (a flat matrix, at rest). With no sane position known the
//   call is skipped (no collision this step) instead of hanging.
// - once per game frame (the trainer's frame callback) every ped, vehicle and object is checked the same way and the last sane
//   position of each is kept; a bad one found there is moved back with CWorld::Remove / matrix / CWorld::Add on the game thread.
// - before an entity's bounding rectangle is taken (0x24BA80, SA_PHYS_BOUNDS=0 off): CPhysical::Add (0x24BB00) and RemoveAndAdd (0x24BEC0)
//   walk the sectors of that rectangle like CheckCollision and take an entry info node in each. A rectangle that is not a number took all
//   30000 nodes and never ended (Project Props 4: a bottle whose matrix is made and filed within one call, between two frame checks). An
//   entity whose position, matrix or collision sphere is absurd gets a small rectangle where it is, or was last, and one place in the
//   lists; the frame check then puts its matrix right. Buildings and dummies the same (0x231900, CEntity::Add with a rectangle): the game
//   clamps their sectors to the map, but one absurd rectangle still took a node in all 14400.
// Logged a few times, counted in `physguard`.
#include "game/sa_ramview.h"
#include "game/sa_physguard.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_trainer.h"
#include "game/sa_guest.h" // guest RAM view (inRam)
#include "game/sa_wideids.h" // the model info table
#include "core/guest/hook.h" // core::hook::replace
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace gtasa::physguard
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::physguard; // [sa] its game addresses: src/game/sa_addr.h
        using ::gtasa::addr::kFrameCounter; // CTimer::m_FrameCounter
        using ::gtasa::addr::kPedPoolPtr, ::gtasa::addr::kVehPoolPtr, ::gtasa::addr::kObjPoolPtr; // CPools::ms_p*Pool
        constexpr uint32_t kPedSize = 0x810u, kVehSize = 0xA80u, kObjSize = 0x19Cu;
        using ::gtasa::addr::kPlayersPed;
        using ::gtasa::addr::kEntModelIndex, ::gtasa::addr::eenative::kModelCol, ::gtasa::addr::eenative::kColCentre, ::gtasa::addr::eenative::kColRadius; // the model's collision sphere
        using ::gtasa::addr::kFnWorldRemove, ::gtasa::addr::kFnWorldAdd;
        constexpr uint32_t kMove = 0x44u, kTurn = 0x50u;
        // limits: only what no game state reaches (the map is +-3000; the game parks objects at z -2000 and lower): sector numbers
        // stay small. A step's move speed of 10 is 1800 km/h.
        constexpr float kMaxXY = 100000.0f, kMinZ = -100000.0f, kMaxZ = 100000.0f;
        constexpr float kMaxMove = 10.0f, kClampMove = 2.0f, kMaxTurn = 20.0f; // the game itself reaches ~5 rad per step in crashes

        gtasa::RamPtr g_ram; // game/sa_ramview.h
        PS2Runtime::RecompiledFunction g_origCheck = nullptr, g_origBounds = nullptr, g_origAddRect = nullptr;
        int g_mode = 1; // 0 off, 1 fix, 2 log only
        std::atomic<uint32_t> g_boundsFixed{0}; // rectangles replaced
        std::atomic<uint32_t> g_speedFixed{0}, g_posFixed{0}, g_skipped{0}, g_frames{0}, g_checks{0};
        std::atomic<int> g_log{16};

        // [sa] bugs3: the folded address is bounded too (a & PS2_RAM_MASK in the last 3 bytes copied past the RAM block); no RAM: 0
        uint32_t r32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a & PS2_RAM_MASK, sa_guest::inSpan(a & PS2_RAM_MASK, 4)); }
        float rf(uint32_t a) { return sa_guest::load<float>(g_ram, a & PS2_RAM_MASK, sa_guest::inSpan(a & PS2_RAM_MASK, 4)); }
        void wf(uint32_t a, float f) { sa_guest::store(g_ram, a & PS2_RAM_MASK, sa_guest::inSpan(a & PS2_RAM_MASK, 4), f); }
        using sa_guest::inRam; // [a, a + n) inside guest RAM, above the kernel area (src/game/sa_guest.h)
        bool fix() { return g_mode == 1; }

        bool logOne()
        {
            if (g_log.load() <= 0)
                return false;
            --g_log;
            return true;
        }

        bool finite3(const float *v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }
        float len3(const float *v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

        const char *kindOf(uint32_t e)
        {
            auto in = [e](uint32_t poolPtr, uint32_t stride) {
                const uint32_t pool = r32(poolPtr);
                if (!inRam(pool, 12))
                    return false;
                const uint32_t objs = r32(pool), n = r32(pool + 8);
                return e >= objs && e < objs + n * stride && (e - objs) % stride == 0;
            };
            return in(kVehPoolPtr, kVehSize) ? "vehicle" : in(kPedPoolPtr, kPedSize) ? "ped" : in(kObjPoolPtr, kObjSize) ? "object" : "entity";
        }

        // last sane position of each entity (game thread only)
        struct Good
        {
            float pos[3];
            uint32_t frame;
        };
        std::unordered_map<uint32_t, Good> g_good;
        std::unordered_set<uint32_t> g_moving; // entities with a repair job queued

        struct State
        {
            float pos[3], move[3], turn[3];
            bool posOk, rotOk, moveOk, turnOk;
            uint32_t m;
        };
        State read(uint32_t e)
        {
            State s{};
            s.m = r32(e + 0x14);
            const bool hasM = inRam(s.m, 0x40);
            const uint32_t pa = hasM ? s.m + 0x30u : e + 4u;
            for (uint32_t k = 0; k < 3; ++k)
            {
                s.pos[k] = rf(pa + 4 * k);
                s.move[k] = rf(e + kMove + 4 * k);
                s.turn[k] = rf(e + kTurn + 4 * k);
            }
            s.posOk = finite3(s.pos) && std::fabs(s.pos[0]) < kMaxXY && std::fabs(s.pos[1]) < kMaxXY && s.pos[2] > kMinZ && s.pos[2] < kMaxZ;
            s.rotOk = true;
            if (hasM)
                for (uint32_t k = 0; k < 12 && s.rotOk; ++k)
                {
                    if ((k & 3u) == 3u) // the rows are 16 bytes: the 4th word is not part of the rotation (flags)
                        continue;
                    const float v = rf(s.m + 4u * k);
                    s.rotOk = std::isfinite(v) && std::fabs(v) < 100.0f;
                }
            s.moveOk = finite3(s.move) && len3(s.move) <= kMaxMove;
            s.turnOk = finite3(s.turn) && len3(s.turn) <= kMaxTurn;
            return s;
        }

        // speeds back to sane values (in place)
        void fixSpeeds(uint32_t e, const State &s, uint32_t frame, const char *where)
        {
            if (s.moveOk && s.turnOk)
                return;
            g_speedFixed.fetch_add(1);
            if (logOne())
                std::fprintf(stderr, "[sa-physguard] frame %u (%s): %s 0x%x move speed (%g, %g, %g) turn (%g, %g, %g)%s\n", frame, where,
                             kindOf(e), e, s.move[0], s.move[1], s.move[2], s.turn[0], s.turn[1], s.turn[2],
                             !fix() ? " (log only)" : finite3(s.move) && finite3(s.turn) ? ": slowed down" : ": not a number, set to rest");
            if (!fix())
                return;
            const float ml = len3(s.move);
            for (uint32_t k = 0; k < 3; ++k)
            {
                if (!s.moveOk)
                    wf(e + kMove + 4 * k, finite3(s.move) && ml > 0.0f ? s.move[k] * (kClampMove / ml) : 0.0f);
                if (!s.turnOk)
                    wf(e + kTurn + 4 * k, 0.0f);
            }
        }

        // matrix: flat, facing where it faced (north when that is not a number), at `p`
        void writeMatrix(uint32_t e, uint32_t m, const float *p)
        {
            if (!inRam(m, 0x40))
            {
                for (uint32_t i = 0; i < 3; ++i)
                    wf(e + 4u + 4u * i, p[i]);
                return;
            }
            float fx = rf(m + 0x10), fy = rf(m + 0x14);
            float l = std::sqrt(fx * fx + fy * fy);
            if (!std::isfinite(l) || l < 0.01f)
                fx = 0.0f, fy = 1.0f, l = 1.0f;
            fx /= l, fy /= l;
            const float rows[4][3] = {{fy, -fx, 0.0f}, {fx, fy, 0.0f}, {0.0f, 0.0f, 1.0f}, {p[0], p[1], p[2]}};
            for (uint32_t r = 0; r < 4; ++r)
                for (uint32_t c = 0; c < 3; ++c)
                    wf(m + 0x10u * r + 4u * c, rows[r][c]);
        }

        // the entity back to `pos` at rest, upright: out of the world, moved, back in (game thread job)
        void postRepair(uint32_t e, const float *pos)
        {
            if (!g_moving.insert(e).second)
                return;
            const float p[3] = {pos[0], pos[1], pos[2]};
            const bool queued = trainer::postGuest([e, p](uint32_t, uint32_t, int stage) {
                trainer::GuestStep s;
                if (stage == 0)
                {
                    s.done = false;
                    s.addr = kFnWorldRemove;
                    s.a[0] = e;
                    return s;
                }
                if (stage == 1)
                {
                    writeMatrix(e, r32(e + 0x14), p);
                    for (uint32_t off = 0; off < 0x18u; off += 4u)
                        wf(e + kMove + off, 0.0f);
                    s.done = false;
                    s.addr = kFnWorldAdd;
                    s.a[0] = e;
                    return s;
                }
                g_moving.erase(e);
                return s;
            });
            if (!queued)
                g_moving.erase(e);
        }

        // ---- the bounding rectangle: never one that the sector loops cannot walk ----
        constexpr float kMaxSphere = 1000.0f; // no body that moves comes near it; the loops take (2 x 1000 / 50)^2 = 1600 steps then
        struct Sphere
        {
            float radius;
            bool ok;
        };
        Sphere collisionSphere(uint32_t e)
        {
            const uint32_t col = r32(r32(::gtasa::wideids::kModelInfoPtrs + 4u * (r32(e + kEntModelIndex) & 0xFFFFu)) + kModelCol);
            const float centre[3] = {rf(col + kColCentre), rf(col + kColCentre + 4u), rf(col + kColCentre + 8u)}, radius = std::fabs(rf(col + kColRadius));
            const bool ok = finite3(centre) && len3(centre) <= kMaxSphere && radius <= kMaxSphere; // false for a radius that is not a number
            return {ok ? radius : 5.0f, ok};
        }

        // Logs the entity; true: `out` (left, top, right, bottom) now is a rectangle of its size where it is, or was last.
        bool smallRect(uint32_t e, uint32_t out, const State &s, const Sphere &sphere, const char *where)
        {
            const uint32_t frame = r32(kFrameCounter);
            const auto it = g_good.find(e);
            const bool known = it != g_good.end() && frame - it->second.frame <= 2u;
            g_boundsFixed.fetch_add(1);
            if (logOne())
                std::fprintf(stderr, "[sa-physguard] frame %u (%s): %s 0x%x of model %u at (%g, %g, %g)%s%s: %s\n", frame, where, kindOf(e), e,
                             r32(e + kEntModelIndex) & 0xFFFFu, s.pos[0], s.pos[1], s.pos[2], s.rotOk ? "" : ", matrix not a number",
                             sphere.ok ? "" : ", collision sphere absurd", !fix() ? "log only" : "given a small rectangle");
            if (!fix())
                return false;
            const float x = s.posOk ? s.pos[0] : known ? it->second.pos[0] : 0.0f, y = s.posOk ? s.pos[1] : known ? it->second.pos[1] : 0.0f;
            wf(out, x - sphere.radius), wf(out + 4u, y + sphere.radius), wf(out + 8u, x + sphere.radius), wf(out + 12u, y - sphere.radius);
            return true;
        }

        // vehicles, peds, objects: GetBoundRect(out, entity)
        PS2_GUEST_CC void boundRectHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t out = GPR_U32(ctx, 4) & PS2_RAM_MASK, e = GPR_U32(ctx, 5);
            if (inRam(e, 0x60) && inRam(out, 16))
            {
                const State s = read(e);
                const Sphere sphere = collisionSphere(e);
                if (!(sphere.ok && s.posOk && s.rotOk) && smallRect(e, out, s, sphere, "bounds"))
                {
                    ctx->pc = GPR_U32(ctx, 31);
                    return;
                }
            }
            g_origBounds(rdram, ctx, runtime);
        }

        // buildings, dummies and what stands still: Add(entity, rectangle). The game clamps the sectors to the map, so an absurd rectangle
        // ends, but it is in all 14400 sectors and takes a node in each.
        PS2_GUEST_CC void addRectHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t e = GPR_U32(ctx, 4), rect = GPR_U32(ctx, 5) & PS2_RAM_MASK;
            if (inRam(e, 0x38) && inRam(rect, 16))
            {
                bool sane = true;
                for (uint32_t k = 0; k < 4; ++k)
                    sane = sane && std::fabs(rf(rect + 4u * k)) < kMaxXY; // false for one that is not a number
                if (!sane)
                    smallRect(e, rect, read(e), collisionSphere(e), "add");
            }
            g_origAddRect(rdram, ctx, runtime);
        }

        // ---- before CheckCollision: the entity must have a position the sector loop can use ----
        PS2_GUEST_CC void checkCollisionHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t e = GPR_U32(ctx, 4);
            g_checks.fetch_add(1, std::memory_order_relaxed);
            if (inRam(e, 0x60))
            {
                const State s = read(e);
                if (!(s.posOk && s.rotOk && s.moveOk && s.turnOk))
                {
                    const uint32_t frame = r32(kFrameCounter);
                    fixSpeeds(e, s, frame, "collision");
                    if (!(s.posOk && s.rotOk))
                    {
                        const auto it = g_good.find(e);
                        const bool known = s.posOk || (it != g_good.end() && frame - it->second.frame <= 2u); // a good place needs no other
                        if (logOne())
                            std::fprintf(stderr, "[sa-physguard] frame %u (collision): %s 0x%x position (%g, %g, %g)%s: %s\n", frame, kindOf(e), e,
                                         s.pos[0], s.pos[1], s.pos[2], s.rotOk ? "" : ", matrix not a number",
                                         !fix() ? "log only" : known ? "put back where it last was, at rest" : "no sane position known, collision skipped");
                        if (fix())
                        {
                            for (uint32_t off = 0; off < 0x18u; off += 4u)
                                wf(e + kMove + off, 0.0f);
                            if (!known)
                            {
                                g_skipped.fetch_add(1);
                                setReturnU32(ctx, 0); // "no collision": the caller goes on, the frame ends
                                ctx->pc = GPR_U32(ctx, 31);
                                return;
                            }
                            g_posFixed.fetch_add(1);
                            writeMatrix(e, s.m, s.posOk ? s.pos : it->second.pos);
                        }
                    }
                }
            }
            g_origCheck(rdram, ctx, runtime);
        }

        // ---- once per game frame: every ped, vehicle and object ----
        void checkPool(uint32_t poolPtr, uint32_t stride, uint32_t frame)
        {
            const uint32_t pool = r32(poolPtr);
            if (!inRam(pool, 12))
                return;
            const uint32_t objs = r32(pool), flags = r32(pool + 4), n = r32(pool + 8);
            if (!inRam(objs, 4) || !inRam(flags, 4) || n > 0x4000u)
                return;
            for (uint32_t i = 0; i < n; ++i)
            {
                if (g_ram[(flags + i) & PS2_RAM_MASK] & 0x80u)
                    continue;
                const uint32_t e = objs + i * stride;
                if (!inRam(e, stride))
                    continue;
                const State s = read(e);
                fixSpeeds(e, s, frame, "frame");
                if (s.posOk && s.rotOk)
                {
                    Good &g = g_good[e];
                    std::memcpy(g.pos, s.pos, sizeof s.pos);
                    g.frame = frame;
                    continue;
                }
                const auto it = g_good.find(e);
                const bool known = s.posOk || (it != g_good.end() && frame - it->second.frame <= 2u); // a good place needs no other
                if (logOne())
                    std::fprintf(stderr, "[sa-physguard] frame %u (frame): %s 0x%x position (%g, %g, %g)%s: %s\n", frame, kindOf(e), e, s.pos[0],
                                 s.pos[1], s.pos[2], s.rotOk ? "" : ", matrix not a number",
                                 !fix() ? "log only" : known ? "moved back where it last was, at rest" : "no sane position known");
                if (!fix() || !known)
                    continue;
                g_posFixed.fetch_add(1);
                for (uint32_t k = 0; k < 6; ++k)
                    wf(e + kMove + 4 * k, 0.0f);
                postRepair(e, s.posOk ? s.pos : it->second.pos);
            }
        }

        // test requests (control command), applied on the game thread after the frame's check (as a physics step would)
        std::atomic<int> g_testReq{0};
        float g_testV[3] = {};

        void frameTick()
        {
            if (!g_ram)
                return;
            const uint32_t frame = r32(kFrameCounter);
            g_frames.fetch_add(1, std::memory_order_relaxed);
            if (g_mode != 0)
            {
                if (g_good.size() > 4096)
                    g_good.clear();
                checkPool(kVehPoolPtr, kVehSize, frame);
                checkPool(kPedPoolPtr, kPedSize, frame);
                checkPool(kObjPoolPtr, kObjSize, frame);
            }
            if (const int t = g_testReq.exchange(0))
            {
                const uint32_t ped = r32(kPlayersPed);
                uint32_t target = ped;
                if (inRam(ped, kPedSize) && (r32(ped + 0x4A4u) & 0x100u) && inRam(r32(ped + 0x5CCu), kVehSize))
                    target = r32(ped + 0x5CCu);
                if (inRam(target, 0x60))
                {
                    const float nan = std::nanf("");
                    for (uint32_t k = 0; k < 3; ++k)
                        wf(target + kMove + 4 * k, t == 1 ? g_testV[k] : nan);
                    std::fprintf(stderr, "[sa-physguard] test: %s 0x%x move speed set to %s\n", kindOf(target), target,
                                 t == 1 ? "the given value" : "NaN");
                }
            }
        }

        // the whole map's sector lists, read from the control thread (diagnostics: racy, never writes)
        std::string scanText()
        {
            int loops = 0, lists = 0;
            size_t longest = 0;
            auto walk = [&](uint32_t head) {
                ++lists;
                std::unordered_set<uint32_t> seen;
                for (uint32_t n = r32(head); n && inRam(n, 8); n = r32(n + 4))
                    if (!seen.insert(n).second || seen.size() > 200000)
                    {
                        ++loops;
                        return;
                    }
                longest = std::max(longest, seen.size());
            };
            for (uint32_t i = 0; i < 120u * 120u; ++i)
                walk(kWorldSectors + i * 8u), walk(kWorldSectors + i * 8u + 4u);
            for (uint32_t i = 0; i < 256u; ++i)
                walk(kRepeatSectors + i * 12u), walk(kRepeatSectors + i * 12u + 4u), walk(kRepeatSectors + i * 12u + 8u);
            return "ok lists=" + std::to_string(lists) + " loops=" + std::to_string(loops) + " longest=" + std::to_string(longest);
        }
    }

    void install(PS2Runtime &runtime)
    {
        g_ram = runtime.memory().getRDRAM();
        if (const auto e = sa_env::optInt("SA_PHYS_GUARD"))
            g_mode = std::clamp(*e, 0, 2);
        bool hooked = false;
        if (g_mode != 0)
        {
            hooked = core::hook::replace(runtime, kFnCheckCollision, &checkCollisionHook, g_origCheck, "physguard", nullptr); // "[sa-physguard] cannot hook 0x..."
            if (sa_env::defaultOn("SA_PHYS_BOUNDS"))
                hooked = core::hook::replace(runtime, kFnBoundRect, &boundRectHook, g_origBounds, "physguard", nullptr) &&
                         core::hook::replace(runtime, kFnEntityAddRect, &addRectHook, g_origAddRect, "physguard", nullptr) && hooked;
        }
        trainer::addFrameCallback(frameTick); // also carries the test requests when the guard is off
        std::fprintf(stderr, "[sa-physguard] speed / position guard %s%s\n",
                     g_mode == 0 ? "off (SA_PHYS_GUARD=0)" : g_mode == 2 ? "logging only (SA_PHYS_GUARD=2)" : "on",
                     g_mode != 0 && !hooked ? " (collision hook failed)" : "");
        // physguard -> counters | physguard scan -> every sector list walked once (loops found) |
        // physguard kick VX VY VZ / physguard nan -> the player's vehicle (or the player) gets that move speed (tests)
        ps2control::addCommand("physguard", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("scan", 0) == 0)
                return reply(scanText());
            if (args.rfind("kick", 0) == 0)
            {
                if (std::sscanf(args.c_str() + 4, "%f %f %f", &g_testV[0], &g_testV[1], &g_testV[2]) != 3)
                    return reply("error usage: physguard kick VX VY VZ");
                g_testReq = 1;
                return reply("ok");
            }
            if (args.rfind("nan", 0) == 0)
                return g_testReq = 2, reply("ok");
            char buf[240];
            std::snprintf(buf, sizeof buf, "ok mode=%d frames=%u checks=%u speed_fixed=%u pos_fixed=%u collision_skipped=%u bounds_fixed=%u", g_mode,
                          g_frames.load(), g_checks.load(), g_speedFixed.load(), g_posFixed.load(), g_skipped.load(), g_boundsFixed.load());
            reply(buf);
        });
    }
}
