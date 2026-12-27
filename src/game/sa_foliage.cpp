// [sa] Foliage distance (SLUS_209.46 v1.03).
//
// Why trees and bushes stopped at ~300 units whatever the detail distance was (found with `foliage track`: every
// SetupEntityVisibility call of a few hundred frames, detail distance 300%, view distance 300%: nothing but LOD models
// is ever drawn beyond 300 units):
// - CRenderer::SetupEntityVisibility (0x271260) takes the distance D from the camera (TheCamera.LODDistMultiplier x the
//   model's draw distance dd is the limit, drawn while D + band - 20 < min(dd x mult, far clip + radius)). But when
//   D > 300 and dd x mult > 300 it first replaces D by D + dd x mult - 300 (the constant 300.0 is loaded at 0x271950): an
//   object that wants more than 300 units is therefore culled beyond ~300 whatever its draw distance. On the PS2
//   nothing scales the multiplier, so only the models with dd > 300 (LOD buildings, 2000) could reach it. With the
//   detail distance above 100% every tree (dd 150, firs 299) and bush (50 - 59) is cut at ~300 or at its draw distance x
//   100% for the ones that stay below it.
// - The foliage models are the vegetation IDE ranges: generic/vegepart (ids 615 - 792: trees, palms, cacti, bushes, logs)
//   and generic/procobj (800 - 906: procedural objects that the game scatters on the surfaces of plants: bushes, tall
//   grass, flowers, small trees, rocks). The draw distance of the procedural ones is 45 - 59.
//
// What this does: the call is wrapped for entities with a model id in that range. The model's draw distance is scaled
// by M = LODDistMultiplier x the setting without touching the game's code: the distance the game computes is
// divided by M (the camera position the function reads, 0x703B80, is moved towards the object for the call and
// restored after) and LODDistMultiplier is 1.0 during the call. The game then sees an object at D / M with the model's
// own draw distance: no remap (dd <= 299), the fade band (10 + dd / 15) and the model's streaming request grow with M, and
// the cut is where dd x M says. At M = 1 nothing is changed. `SA_FOLIAGE=0`: the wrapper only observes (`foliage track`).

#include "game/sa_ramview.h"
#include "game/sa_wideids.h" // [sa] wide ids: the model-info table's address
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/clock.h" // sa_clock::nowNs
#include "game/sa_foliage.h"
#include "game/sa_addr.h" // [sa] game addresses (stage 4: the named constants of this file)
#include "game/sa_guest.h" // guest RAM readers (inSpan / load / store)
#include "game/sa_entgeom.h" // [sa] entity rows / collision box / triangle in world space (shared with sa_lodcheck)
#include "core/guest/hook.h" // core::hook::replace
#include "core/guest/whole_call.h"
#include "util/atomic_util.h" // [sa] storeZero (the far scan counters)

#include "game/sa_drawdist.h"
#include "game/sa_diag.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h" // settings::Rows
#include "ps2_runtime.h"
#include "runtime/gs/gs_hw_host.h" // gsHwSetGrassFlat
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <mutex>
#include <unordered_map>
#include <thread>
#include <string>
#include <vector>

namespace gtasa::foliage
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::foliage; // [sa] its game addresses: src/game/sa_addr.h
        constexpr uint32_t kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs;
        constexpr int kMinPercent = 50, kMaxPercent = 300;
        constexpr int16_t kFoliageFirst = 615, kFoliageLast = 906; // generic/vegepart + generic/procobj
        std::atomic<int> g_pct{100};
        std::atomic<bool> g_on{true};
        bool g_envOff = false; // SA_FOLIAGE=0
        std::atomic<uint32_t> g_scaled{0};
        std::atomic<float> g_lastM{1.0f};

        gtasa::RamPtr g_ram; // game/sa_ramview.h
        PS2Runtime::RecompiledFunction g_origSetup = nullptr;

        std::mutex g_mutex;
        struct Tr
        {
            uint32_t frame, entity;
            int16_t id;
            uint8_t ret;
            float dist;
        };
        std::vector<Tr> g_track;
        std::atomic<uint64_t> g_trackEnd{0}; // 0: not tracking
        std::string g_trackFile;
        size_t g_trackRows = 0;
        // ---- Visible-model watch (SA_FOLIAGE_WATCH=1, `foliage watch`; diagnosis of issue 58) --------------------------------------
        // One log line for every entity that the previous frame drew and that now loses its model (CEntity::DeleteRwObject, with the
        // caller), and for every one that is in view and in range but not loaded any more, so that it blinks and fades in again.
        bool g_watch = false;
        struct Drawn
        {
            uint64_t frame = 0; // last frame in a render list
            float dist = 0.0f;
            uint8_t alpha = 0, lost = 0;
        };
        std::unordered_map<uint32_t, Drawn> g_drawn; // game thread
        std::atomic<uint32_t> g_watchDel{0}, g_watchGone{0}, g_watchGoneTree{0}, g_watchBlink{0};
        constexpr uint64_t kWatchBlinkFrames = 60u;
        PS2Runtime::RecompiledFunction g_origDeleteRw = nullptr;
        bool g_inFarScan = false; // [sa] the far scan's own SetupEntityVisibility calls (game thread; `foliage track` marks them ret | 0x80)

        // guest RAM through this file's RDRAM pointer: KSEG-folded address, [a, a + 4) inside PS2_RAM_SIZE (sa_guest.h)
        uint32_t rd32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a & sa_guest::kKsegMask, sa_guest::inSpan(a & sa_guest::kKsegMask, 4)); }
        float rdf(uint32_t a) { return sa_guest::asFloat(rd32(a)); }

        void wrf(uint32_t a, float f) { sa_guest::store(g_ram, a & sa_guest::kKsegMask, sa_guest::inSpan(a & sa_guest::kKsegMask, 4), f); }

        // The vegetation ids hold the far LOD tree groups too (draw distance 600): those keep the game's own handling (the
        // 300 remap is what lets a LOD model with a big draw distance reach far)
        bool foliageModel(int16_t id)
        {
            const uint32_t mi = rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) & 0x1FFFFFFFu;
            return mi && rdf(mi + 0x18) <= 300.0f;
        }

        // ---- Detailed buildings (0.1.3) ----
        // The 300 remap above holds for every model, not only vegetation: a building with a draw distance of 299 switched to its
        // low-detail version at 300 units whatever the detail distance was, and one of 150 stopped gaining at 200%. Buildings and
        // dummies (entity type, low 3 bits of +0x36: 1 and 5) with a draw distance of at most 300 that ask for more than 300 units
        // take the same way round as the trees, with LODDistMultiplier alone as M. Low-detail models (draw distance above 300) and
        // everything at 100% keep the game's own handling. SA_DETAIL_FAR=0 / `foliage detail off`: the game's limit.
        std::atomic<bool> g_detailOn{true};
        std::atomic<uint32_t> g_detailScaled{0}, g_farEarly{0};
        bool detailOn() { return g_detailOn.load(std::memory_order_relaxed); }

        // Small bushes, potted palms and cacti have draw distances of 22 - 50 units, tall grass and scrub 59: beyond 100% they are all
        // gone at the same distance as the latter (draw distance + 20, the end of the game's fade; so is the ground grass, kGrassEnd).
        // SA_FOLIAGE_EVEN=0 / `foliage even off`: each its own distance.
        constexpr float kEvenReach = 59.0f, kGameFade = 20.0f;
        std::atomic<bool> g_evenOn{true};
        float evenReach(float m, float dd)
        {
            if (!g_evenOn.load(std::memory_order_relaxed) || m <= 1.0f || dd <= 0.0f || dd >= kEvenReach)
                return m;
            return m * (1.0f + ((kEvenReach + kGameFade) / (dd + kGameFade) - 1.0f) * std::min(1.0f, 2.0f * (m - 1.0f)));
        }

        // how many times its own draw distance `ent` may be away; 0: the game's own handling
        float reachFactor(uint32_t ent, int16_t id, float lodMult)
        {
            if (id >= kFoliageFirst && id <= kFoliageLast && foliageModel(id))
                return evenReach(lodMult * (static_cast<float>(g_pct.load(std::memory_order_relaxed)) / 100.0f),
                                 rdf((rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) & 0x1FFFFFFFu) + 0x18u));
            if (!detailOn() || id < 0)
                return 0.0f;
            const uint32_t type = sa_guest::rd8(ent + 0x36u) & 7u;
            if (type != 1u && type != 5u)
                return 0.0f;
            const uint32_t mi = rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) & 0x1FFFFFFFu;
            const float dd = mi ? rdf(mi + 0x18) : 0.0f;
            return dd > 0.0f && dd <= 300.0f && dd * lodMult > 300.0f ? lodMult : 0.0f;
        }

        // where the game measures D to: the entity's LOD object when it has one, else the entity (0x271878 - 0x271918)
        bool entityPos(uint32_t ent, float out[3])
        {
            const uint32_t lod = rd32(ent + 0x30) & 0x1FFFFFFFu;
            const uint32_t e = lod ? lod : ent;
            if (!e || e + 0x40 > PS2_RAM_SIZE)
                return false;
            const uint32_t m = rd32(e + 0x14) & 0x1FFFFFFFu;
            const uint32_t p = m ? m + 0x30 : e + 4;
            for (int i = 0; i < 3; ++i)
                out[i] = rdf(p + 4u * i);
            return true;
        }


        // ---- The game's own fade at the end of the draw distance (0.1.3) ----
        // SetupEntityVisibility fades a model without a low-detail version (trees, street objects) over the last 10 + dd / 15 units
        // (20 for dd <= 150): it sets bit 7 of +0x1D, puts the entity into the render list itself (0x271130, or 0x273CF0 for one of
        // several near versions of a low-detail model) with the distance in $f12 and returns 0. CVisibilityPlugins::RenderEntity
        // (0x2922B0) then works out the opacity: (20 + limit - $f12) / band, limit = min(dd x multiplier, far clip + radius).
        // With the distance divided by M during the call (setupHook) the list got D / M, which at drawing time, with the real
        // multiplier, is far inside the limit: full opacity, so trees came and went at once as soon as the detail distance was not
        // 100%. Now the lists get the real distance, and for such an entity $f12 is replaced by the distance at which the game's
        // formula gives the opacity that D / M has. SA_FOLIAGE_FADE=0 / `foliage fade off`: as before.
        // Driving fast (issue #58, traced by aquasock in public pull request #63): the speed FOV drops the camera's
        // LODDistMultiplier (0x6FE620) to about 0.8 - 0.86, while SetupEntityVisibility saw 1.0. A fade worked out with one
        // multiplier and drawn with the other sat at opacity 0 until the distance switched, then popped to 1 in one frame.
        // That is why the replacement distance below is worked out at drawing time, with the multiplier the draw itself uses.
        std::atomic<bool> g_fadeOn{true};
        std::atomic<uint32_t> g_faded{0};
        float g_setupScale = 0.0f; // M while the game's SetupEntityVisibility runs on a divided distance (game thread), else 0
        PS2Runtime::RecompiledFunction g_origRenderEntity = nullptr, g_origAddVisible = nullptr, g_origAddLodScratch = nullptr;

        void watchLine(const char *what, uint32_t ent, const Drawn &d, uint32_t arg);
        uint32_t watchedModel(uint32_t ent)
        {
            return rd32(kModelInfoPtrs + 4u * sa_guest::rd16(ent + 0x22u)) & 0x1FFFFFFFu;
        }
        void watchDrawn(uint32_t ent, float dist)
        {
            if (!g_watch || !ent)
                return;
            const uint32_t mi = watchedModel(ent);
            const Drawn now{gtasa::drawdist::frameCount(), dist, static_cast<uint8_t>(mi ? sa_guest::rd8(mi + 0xCu) : 0), 0};
            Drawn &was = g_drawn[ent];
            // what the player sees as a blink: it stood there solid a moment ago and now begins to fade in again
            if (was.frame && was.alpha == 255u && now.alpha < 128u && was.frame + kWatchBlinkFrames >= now.frame && (sa_guest::rd8(ent + 0x36u) & 7u) != 3u)
            {
                g_watchBlink.fetch_add(1, std::memory_order_relaxed);
                watchLine("blink", ent, was, 0);
            }
            was = now;
        }
        void watchLine(const char *what, uint32_t ent, const Drawn &d, uint32_t arg)
        {
            const uint32_t mi = watchedModel(ent), id = sa_guest::rd16(ent + 0x22u);
            std::fprintf(stderr, "[sa-watch] %s frame %llu (drawn %llu) entity %08x type %u model %u refs %d alpha %u -> %u dist %.1f of %.0f x %.2f far %.0f arg %08x\n",
                         what, static_cast<unsigned long long>(gtasa::drawdist::frameCount()), static_cast<unsigned long long>(d.frame), ent,
                         static_cast<uint32_t>(sa_guest::rd8(ent + 0x36u)) & 7u, id, mi ? static_cast<int16_t>(sa_guest::rd16(mi + 8u)) : 0, d.alpha,
                         static_cast<uint32_t>(mi ? sa_guest::rd8(mi + 0xCu) : 0), d.dist, mi ? rdf(mi + 0x18u) : 0.0f, rdf(kLodDistMult), rdf(kFarClip), arg);
        }
        // SetupEntityVisibility's answer: 1 and 0 with a model = drawn (or in a list), 2 = out of view / range, 3 = wanted, not loaded
        void watchSetup(uint32_t ent, uint32_t ret, float dist)
        {
            if (ret == 1u)
                return watchDrawn(ent, dist);
            if (ret != 3u)
                return;
            const auto it = g_drawn.find(ent);
            const uint64_t now = gtasa::drawdist::frameCount();
            if (it == g_drawn.end() || it->second.lost || it->second.frame + 1u < now)
                return;
            it->second.lost = 1;
            g_watchGone.fetch_add(1, std::memory_order_relaxed);
            const uint32_t id = sa_guest::rd16(ent + 0x22u);
            if (id >= static_cast<uint32_t>(kFoliageFirst) && id <= static_cast<uint32_t>(kFoliageLast))
                g_watchGoneTree.fetch_add(1, std::memory_order_relaxed);
            watchLine("gone", ent, it->second, sa_guest::rd32(ent + 0x1Cu));
        }
        PS2_GUEST_CC void deleteRwHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ent = GPR_U32(ctx, 4) & 0x1FFFFFFFu;
            const auto it = g_drawn.find(ent);
            if (it != g_drawn.end() && it->second.frame + 1u >= gtasa::drawdist::frameCount() && sa_guest::rd32(ent + 0x18u))
            {
                g_watchDel.fetch_add(1, std::memory_order_relaxed);
                watchLine("model taken", ent, it->second, GPR_U32(ctx, 31));
            }
            g_origDeleteRw(rdram, ctx, runtime);
        }

        // (entity, $f12 distance): the two lists an entity enters from inside SetupEntityVisibility
        // the distance an entity is added with is scaled, and the entity is noted as drawn
        void scaleAndWatch(R5900Context *ctx)
        {
            if (g_setupScale > 0.0f)
                ctx->f[12] *= g_setupScale;
            watchDrawn(GPR_U32(ctx, 4) & 0x1FFFFFFFu, ctx->f[12]);
        }
        PS2_GUEST_CC void addVisibleHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            scaleAndWatch(ctx);
            g_origAddVisible(rdram, ctx, runtime);
        }
        PS2_GUEST_CC void addLodScratchHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            scaleAndWatch(ctx);
            g_origAddLodScratch(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void renderEntityHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ent = GPR_U32(ctx, 4) & 0x1FFFFFFFu;
            if (g_on.load(std::memory_order_relaxed) && g_fadeOn.load(std::memory_order_relaxed) && ent && ent + 0x40u <= PS2_RAM_SIZE &&
                (sa_guest::rd8(ent + 0x1Du) & 0x81u) == 0x80u)
            {
                const int16_t id = static_cast<int16_t>(sa_guest::rd16(ent + 0x22u));
                const float lodMult = rdf(kLodDistMult);
                const float m = id >= 0 ? reachFactor(ent, id, lodMult) : 0.0f;
                if (m > 0.0f && std::fabs(m - 1.0f) > 1e-3f)
                {
                    const uint32_t mi = rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) & 0x1FFFFFFFu;
                    const uint32_t col = rd32(mi + 0x14u) & 0x1FFFFFFFu;
                    const float dd = rdf(mi + 0x18u), farLimit = rdf(kFarClip) + (col ? rdf(col + 0x24u) : 0.0f);
                    const bool lod = rd32(ent + 0x30u) != 0u;
                    const auto band = [&](float limit) { // 0x292330 - 0x29239C
                        const float r = std::min(dd, limit);
                        return !lod && r > 150.0f ? 10.0f + r / 15.0f : 20.0f;
                    };
                    const float limitThen = std::min(dd, farLimit), limitNow = std::min(dd * lodMult, farLimit);
                    const float opacity = std::clamp((20.0f + limitThen - ctx->f[12] / m) / band(limitThen), 0.0f, 1.0f);
                    if (opacity < 1.0f)
                        g_faded.fetch_add(1, std::memory_order_relaxed);
                    ctx->f[12] = 20.0f + limitNow - opacity * band(limitNow);
                }
            }
            g_origRenderEntity(rdram, ctx, runtime);
        }

        // ---- Plants (CPlantMgr: ground grass, plant models; plants.dat) -------------------------------------------------
        // CPlantMgr::Update (0x4890B0, every frame) keeps "location triangles" (CPlantLocTri, 0x54 bytes, a static pool of 256 at
        // 0x8406D0, free list head at 0x66C428 = $gp + 0x1338, next at +0x4C): the ground triangles of the colliding entities
        // near the camera that carry plants. The VU1 plant program scatters the blades of each triangle
        // and fades them with the distance (see "Ground grass that follows" below), so both have to reach further. How the game picks them (all found in the ELF, checked
        // with SA_FNTRACE counts and a dump of the pool):
        // - entities come from the entity cache (radius 340 around the camera, 0x489AF0);
        // - for each one, the sections of its collision model that touch a sphere of radius 80 around the camera (0x48A350:
        //   lui 0x42A0 -> $f12 -> 0x12C4C0 / 0x11F400) have their triangles tested, one eighth of them per frame (index & 7);
        // - 0x48A7D0 ADDS a triangle only when one of seven samples (3 vertices, 3 edge midpoints, the centroid) lies in the RING
        //   between the float at 0x667F44 (4225 = 65^2) and 80^2 (the immediate lui 0x45C8): triangles entirely inside 65 are never
        //   added while the game runs, they enter through the ring as the camera moves (the manager's warm-up, 0x489040, runs
        //   0x4890B0 eight times with the float at 0, which adds everything within 80);
        // - 0x48A5A0 REMOVES a triangle (one eighth of the list per frame) when none of its samples is inside 80 (lui 0x45C8).
        // Scaling by k: the sphere radius is replaced when 0x12C4C0 is called from 0x48A4F8; 0x48A7D0 is replaced for k > 1 by a loop
        // that finds the triangles with a sample in the ring (65 k, 80 k) and lets the game's own function add them, one triangle at a
        // time, with the camera moved so that the triangle's centroid is 72 away (inside the game's ring); 0x48A5A0 runs one triangle at
        // a time too, with the camera moved onto the first vertex of the ones that are still inside 80 k. The pool does not grow: a
        // frame with fewer than kReserveLow free triangles uses k = 1 until it has kReserveHigh again (far triangles must not take the
        // slots of the near ones). Cost: one more list walk per frame and the per-triangle tests of the sphere.
        constexpr float kPlantAddR = 65.0f, kPlantStaleR = 80.0f, kPlantSphereR = 80.0f;
        constexpr float kPlantMaxK = 3.5f; // 80 x 3.5 = 280: inside the entity cache (340)
        constexpr int kReserveLow = 32, kReserveHigh = 64;
        constexpr uint32_t kExtraBase = 0x00090000u, kExtraMax = 768u; // 64 KB below the scratch: more location triangles (guest RAM nothing uses)
        constexpr uint32_t kPlantScratch = 0x000BF000u; // unused guest RAM (the runtime's malloc heap, dropped for SA): the camera vector of a call
        std::atomic<bool> g_plantsOn{true};
        bool g_plantsEnvOff = false; // SA_PLANTS=0
        std::atomic<bool> g_grassShown{true}; // graphics.grass / SA_GRASS / `plants show|hide`: the ground grass is drawn at all
        std::atomic<float> g_plantK{1.0f}; // the factor in force this frame (1 = the game's own radii)
        std::atomic<bool> g_plantRoomy{true};
        std::atomic<int> g_plantFree{256};
        std::atomic<int> g_plantTotal{256};
        uint32_t g_extraWanted = 0;
        std::atomic<uint32_t> g_plantProtected{0}, g_plantSphere{0}, g_plantStaleCalls{0}, g_plantSphereCalls{0}, g_plantAddCalls{0}, g_plantAdds{0}, g_plantTested{0}, g_plantHits{0}, g_plantFallback{0};
        PS2Runtime::RecompiledFunction g_origPlantUpdate = nullptr, g_origPlantStale = nullptr, g_origPlantAdd = nullptr, g_origSphere = nullptr, g_origPlantQueue = nullptr;
        std::atomic<float> g_thinExp{2.5f}, g_thinNew{2.5f}; // the old way's, the gentle grass's; SA_PLANT_THIN sets both
        std::atomic<uint32_t> g_plantThinned{0}, g_plantPlantsIn{0}, g_plantPlantsOut{0};

        // ---- Ground grass that follows the draw distance and comes in gently (0.1.3) ------------------------------------------
        // The VU1 plant program does know the distance: every plant's opacity is (far^2 - d^2) / (far^2 - close^2), and far is 60 units,
        // close 30 (CGrassRenderer's squares at 0x667F48 / 0x667F4C, in the setup packet). So however far the triangles reached, the
        // blades beyond 60 units were drawn fully transparent. With the new way (k > 1):
        // - far = kGrassEnd x k, close = kGrassFull x k, inside the radius where triangles are kept (80 k); both numbers and k travel in guest RAM;
        // - a triangle's plants are queued in lots of 8, each lot where the game would put those 8 plants (SeedJump) and with its own distance at
        //   which it leaves: 64 / q^(1/e) for a share q that the lots spread evenly over 0 - 1, so (64 / d)^e of them are left at d, and it
        //   fades over the last 53 percent: everything is there up to 30 units, as in the game. A triangle no longer gains 8 plants at once;
        // - a triangle is taken up anywhere inside 80 k, not only in the ring: the collision of fast-passing ground is often loaded later
        //   than its ring. It fades in over kGrassBirth seconds from when the drawing first sees it;
        // - a pool that runs full makes k shrink slowly instead of dropping everything beyond 80 at once.
        // SA_PLANTS_FADE=0 / `plants fade off`: as before. At k = 1 (Original) nothing of this runs.
        // Do not compare the two right after a teleport: the old way takes triangles up in its ring (195 - 240 units at 300 percent) only,
        // so the ground stays bare for 200 units around the place, also while walking. The game itself grows its wheat there.
        constexpr float kGrassEnd = 78.0f, kGrassFull = 40.0f, kGrassThinFrom = 64.0f, kGrassLotFade = 0.53f, kGrassBirth = 1.0f;
        constexpr float kGameGrassEnd = 60.0f, kGameGrassFull = 30.0f;
        constexpr uint32_t kGrassKScratch = kPlantScratch + 0x30u; // float: k while the new way is on, else 0 (the game thread writes, the drawing reads)
        std::atomic<bool> g_grassFade{true};
        bool grassFadeNow() { return g_grassFade.load(std::memory_order_relaxed) && g_plantsOn.load(std::memory_order_relaxed); }
        std::atomic<uint32_t> g_lateAdds{0}, g_lateObjects{0};

        int plantFreeCount()
        {
            int n = 0;
            uint32_t p = rd32(kPlantFreeHead) & 0x1FFFFFFFu;
            while (p && n < 1000)
            {
                ++n;
                p = rd32(p + 0x4C) & 0x1FFFFFFFu;
            }
            return n;
        }

        float plantFactor()
        {
            if (!g_plantsOn.load(std::memory_order_relaxed))
                return 1.0f;
            const float m = rdf(kLodDistMult) * (static_cast<float>(g_pct.load(std::memory_order_relaxed)) / 100.0f);
            return std::clamp(m, 1.0f, kPlantMaxK);
        }


        void wr32(uint32_t a, uint32_t v) { sa_guest::store(g_ram, a & sa_guest::kKsegMask, sa_guest::inSpan(a & sa_guest::kKsegMask, 4), v); }

        // The pool of location triangles is 256 static entries. For k > 1 up to kExtraMax more are pushed on the free list
        // (zeroed 0x54-byte records in unused guest RAM; the list code only follows the next (+0x4C) / previous (+0x50) pointers
        // and the surface byte +0x46 is 0xFF after a removal). Counted every frame: if the manager was re-initialised (new game,
        // load) the lists are back to 256 entries and the extras are pushed again.
        void plantGrowPool(uint32_t want)
        {
            int total = 0;
            auto count = [](uint32_t head) {
                int n = 0;
                uint32_t p = rd32(head) & 0x1FFFFFFFu;
                while (p && n < 4000)
                {
                    ++n;
                    p = rd32(p + 0x4C) & 0x1FFFFFFFu;
                }
                return n;
            };
            total = count(kPlantFreeHead);
            for (uint32_t i = 0; i < 4; ++i)
                total += count(kPlantListHeads + 4u * i);
            g_plantTotal.store(total, std::memory_order_relaxed);
            want = std::min(want, kExtraMax);
            if (static_cast<uint32_t>(total) >= kPlantPoolCount + want || want == 0)
                return;
            // re-push the extras that are missing: only done when none is in a list (a fresh manager), or the count is short
            // because an entry is mid-move (never at the start of Update): both are answered by rebuilding the missing ones
            const uint32_t have = static_cast<uint32_t>(total) > kPlantPoolCount ? static_cast<uint32_t>(total) - kPlantPoolCount : 0u;
            if (have)
                return; // some extras are in use; do not touch them (the count is only short by a request that shrank)
            for (uint32_t i = 0; i < want; ++i)
            {
                const uint32_t a = kExtraBase + i * kPlantTriSize;
                std::memset(g_ram + a, 0, kPlantTriSize);
                g_ram[a + 0x46] = 0xFF;
                const uint32_t head = rd32(kPlantFreeHead);
                wr32(a + 0x4C, head);
                wr32(a + 0x50, 0);
                if (head)
                    wr32((head & 0x1FFFFFFFu) + 0x50, a);
                wr32(kPlantFreeHead, a);
            }
            g_extraWanted = want;
        }


        // ---- Ground grass over pavement (SA_GRASS_PAVEMENT_FIX=0 / `plants fix off`: the game's own) --------------------------
        // The VU1 plant program scatters a location triangle's plants (clumps about a metre wide, billboards) over the whole
        // triangle, root anywhere inside it. Where a lawn triangle borders pavement / road / kerb collision that lies flush with
        // it (the map's lawn strip beside the bridge rail at 2101,-1683 shares its edge with the pavement triangle; no overlap),
        // the clumps rooted near the border lean over the pavement and their lower parts cut through it as translucent patches with
        // straight edges. The scatter is inside the VU1 program, so single plants cannot be tested; the queued descriptor (V1, V2,
        // V3 at +0, +0xC, +0x18, plant count u16 at +0x26, a temporary the caller builds on its stack) is cut instead: the ground
        // triangle minus every non-plant collision triangle that lies within [-kFixBelow, +kFixAbove] of it vertically, grown by
        // kFixMargin horizontally (a convex region per triangle: the other triangle's footprint clipped by the two height
        // half-planes, edges moved out; only hard surfaces count: tarmac, pavement, fucked concrete), is rebuilt as convex pieces, fan-triangulated, and each piece is queued on its own. A
        // triangle's plants come in units of 8 (the caller's count is 8 or 16): all units stay while at least half of the triangle is
        // left, they are spread over the pieces by area (whole shares, the rest by a lottery with a fixed number per triangle: no
        // flicker), and the count falls in proportion below that. The pavement is usually in a building the plant
        // manager does not cache (it caches entities with plant surfaces), so the other triangles come from the cache AND from an
        // index of the buildings / dummies pools (rebuilt in slices). Result cached per location triangle (key: its vertices),
        // analysed once, refreshed every kFixRefresh frames, with a time budget per frame (not yet analysed: not drawn that frame).
        constexpr float kFixBelow = 0.08f, kFixAbove = 0.5f, kFixMargin = 1.0f, kFixMinOverlap = 0.05f; // margin: a plant is a clump about a metre wide, rooted beside the overlap it still leans over it
        constexpr int kFixMaxCand = 128, kFixMaxPieces = 24, kPolyMax = 32;
        constexpr uint64_t kFixRefresh = 900;
        constexpr double kFixBudgetUs = 1500.0;
        std::atomic<bool> g_grassFix{true};
        bool g_grassFixEnvOff = false;
        std::atomic<uint32_t> g_fixAnalysed{0}, g_fixDropped{0}, g_fixSplit{0}, g_fixClear{0}, g_fixSkipped{0}, g_fixCand{0}, g_fixQueued{0}, g_fixPieceQueued{0}, g_fixPlantsIn{0}, g_fixPlantsOut{0}; // (32 bit: wraps after hours)
        std::atomic<uint64_t> g_fixAnalyseUs{0}, g_fixQueueUs{0};

        struct Poly
        {
            int n = 0;
            float x[kPolyMax], y[kPolyMax];
        };
        struct Plane
        {
            float z0 = 0, zx = 0, zy = 0;
            bool ok = false;
        };
        struct FixPiece
        {
            float v[3][3];
            float frac;
        };
        struct Fix
        {
            uint64_t frame = 0, lastUse = 0;
            uint8_t state = 0; // 0: nothing overlaps, 1: all of it, 2: pieces
            float kept = 1.0f; // share of the triangle's area the pieces cover
            float u0 = 0.0f;   // fixed random number in [0, 1) of the triangle
            std::vector<FixPiece> pieces;
        };
        std::unordered_map<uint64_t, Fix> g_fix; // game thread only
        std::atomic<bool> g_fixClearReq{false};
        std::atomic<size_t> g_fixCached{0};
        uint64_t g_fixBudgetFrame = ~0ull;
        double g_fixBudgetUsed = 0.0;

        Poly clipHalf(const Poly &p, float a, float b, float c) // keeps a x + b y + c >= 0
        {
            Poly o;
            for (int i = 0; i < p.n; ++i)
            {
                const int j = (i + 1) % p.n;
                const float fi = a * p.x[i] + b * p.y[i] + c, fj = a * p.x[j] + b * p.y[j] + c;
                if (fi >= 0.0f && o.n < kPolyMax)
                {
                    o.x[o.n] = p.x[i];
                    o.y[o.n] = p.y[i];
                    ++o.n;
                }
                if ((fi >= 0.0f) != (fj >= 0.0f) && o.n < kPolyMax)
                {
                    const float t = fi / (fi - fj);
                    o.x[o.n] = p.x[i] + t * (p.x[j] - p.x[i]);
                    o.y[o.n] = p.y[i] + t * (p.y[j] - p.y[i]);
                    ++o.n;
                }
            }
            return o;
        }
        float polyArea(const Poly &p)
        {
            float a = 0;
            for (int i = 0; i < p.n; ++i)
            {
                const int j = (i + 1) % p.n;
                a += p.x[i] * p.y[j] - p.x[j] * p.y[i];
            }
            return 0.5f * a;
        }
        void polyCcw(Poly &p)
        {
            if (polyArea(p) < 0.0f)
                for (int i = 0, j = p.n - 1; i < j; ++i, --j)
                {
                    std::swap(p.x[i], p.x[j]);
                    std::swap(p.y[i], p.y[j]);
                }
        }
        Plane planeOf(const float x[3], const float y[3], const float z[3])
        {
            Plane pl;
            const float ux = x[1] - x[0], uy = y[1] - y[0], uz = z[1] - z[0], vx = x[2] - x[0], vy = y[2] - y[0], vz = z[2] - z[0];
            const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (!(len > 1e-6f) || std::fabs(nz) < 0.05f * len)
                return pl;
            pl.zx = -nx / nz;
            pl.zy = -ny / nz;
            pl.z0 = z[0] - pl.zx * x[0] - pl.zy * y[0];
            pl.ok = true;
            return pl;
        }

        struct OtherTri
        {
            float x[3], y[3], z[3];
            uint8_t surf;
            uint32_t ent;
        };
        std::atomic<int> g_fixLog{0}; // `plants fix log N`: the next N analyses with an overlap are written to the run log

        // Every static entity that has collision (the buildings and dummies pools: roads, pavements, kerbs, floors are buildings; the
        // plant manager's own cache holds only entities that have plant surfaces): world box + address, rebuilt in slices
        // (kFixIndexSlice slots a frame) every kFixIndexEvery frames. Pool = CPool at $gp + 0x830 / 0x838: +0 elements (kBuildingElementSize = 56 bytes), +4 flag bytes (bit 7 free), +8 size.
        struct WEnt
        {
            uint32_t ent;
            float lo[3], hi[3];
        };
        constexpr uint32_t kIndexPools[2] = {0x830u, 0x838u};
        // The element step of the index. The pools' real element size is ::gtasa::addr::kBuildingElementSize (56); this index has always
        // used 64, which reads only every 8th entity right (the others are garbage that fails the collision test): ~260 of ~2000 entities.
        // The pavement fix was tuned and looked at with that index; with all 2000 entities the lawn also loses a 1-2 m band of grass beside
        // every kerb. So 64 stays the default until that is decided; SA_FOLIAGE_INDEX_STRIDE56=1 /
        // `plants index64 off` use the real size.
        std::atomic<uint32_t> g_indexStride{64u};
        std::atomic<uint64_t> g_wIndexUs{0};
        constexpr uint32_t kFixIndexSlice = 1500, kFixIndexEvery = 120;
        std::vector<WEnt> g_wIdx, g_wBuild;
        int g_wPool = 2; // 2: not building
        uint32_t g_wCursor = 0;
        uint64_t g_wLast = 0;
        std::atomic<uint32_t> g_wCount{0};

        // surface ids of hard ground: tarmac (1 - 3), pavement (4, 5), fucked concrete (7)
        bool fixPaved(uint8_t surf) { return (surf >= 1 && surf <= 5) || surf == 7; }

        // the collision of model `id` (its CBaseModelInfo +0x14: the CColModel, returned in cm; that +0x2C: the CCollisionData,
        // returned); 0 when the id is negative or a link is missing
        uint32_t modelCol(int16_t id, uint32_t &cm)
        {
            const uint32_t mi = id >= 0 ? (rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) & 0x1FFFFFFFu) : 0u;
            cm = mi ? (rd32(mi + 0x14) & 0x1FFFFFFFu) : 0u;
            return cm ? (rd32(cm + 0x2C) & 0x1FFFFFFFu) : 0u;
        }

        bool entityCol(uint32_t ent, uint32_t &cm, uint32_t &col, uint32_t &verts, uint32_t &tris, uint32_t &nt)
        {
            const int16_t id = static_cast<int16_t>(rd32(ent + 0x20) >> 16);
            if (id < 0)
                return false;
            col = modelCol(id, cm);
            if (!col)
                return false;
            verts = rd32(col + 0x14) & 0x1FFFFFFFu;
            tris = rd32(col + 0x18) & 0x1FFFFFFFu;
            nt = rd32(col + 4) & 0xFFFFu; // CCollisionData: triangle count u16 at +4 (the same number as the plant cache entry's +8)
            return verts && tris && nt;
        }

        // the entity's world box from its model's bounding box (8 corners)
        bool entityBox(uint32_t ent, uint32_t cm, float lo[3], float hi[3], float m[4][3])
        {
            if (!sa_entgeom::entityRows(g_ram, ent, m))
                return false;
            sa_entgeom::cornerBox(g_ram, cm, m, lo, hi);
            return std::isfinite(lo[0] + hi[0] + lo[1] + hi[1] + lo[2] + hi[2]);
        }

        void fixIndexStep(uint64_t frame)
        {
            if (g_wPool >= 2)
            {
                if (frame - g_wLast < kFixIndexEvery && !g_wIdx.empty())
                    return;
                g_wBuild.clear();
                g_wPool = 0;
                g_wCursor = 0;
            }
            const uint32_t stride = g_indexStride.load(std::memory_order_relaxed);
            const uint32_t pool = rd32(kGp + kIndexPools[g_wPool]) & 0x1FFFFFFFu;
            const uint32_t objs = rd32(pool) & 0x1FFFFFFFu, flags = rd32(pool + 4) & 0x1FFFFFFFu, size = std::min<uint32_t>(rd32(pool + 8), 60000u);
            uint32_t end = std::min(size, g_wCursor + kFixIndexSlice);
            if (pool && objs && flags)
                for (uint32_t i = g_wCursor; i < end; ++i)
                {
                    if (g_ram[flags + i] & 0x80)
                        continue;
                    const uint32_t ent = objs + stride * i;
                    uint32_t cm, col, verts, tris, nt;
                    WEnt w;
                    float m[4][3];
                    if (ent + stride > PS2_RAM_SIZE || !entityCol(ent, cm, col, verts, tris, nt) || !entityBox(ent, cm, w.lo, w.hi, m))
                        continue;
                    w.ent = ent;
                    g_wBuild.push_back(w);
                }
            else
                end = size;
            g_wCursor = end;
            if (g_wCursor >= size)
            {
                g_wCursor = 0;
                if (++g_wPool >= 2)
                {
                    g_wIdx.swap(g_wBuild);
                    g_wLast = frame;
                    g_wCount.store(static_cast<uint32_t>(g_wIdx.size()), std::memory_order_relaxed);
                }
            }
        }

        // the collision triangles of an entity that grow nothing (surface without plant properties, no location triangle) whose box meets lo..hi
        void fixScanEntity(uint32_t ent, uint32_t arr, const float lo[3], const float hi[3], OtherTri *out, int &n, int maxOut)
        {
            uint32_t cm, col, verts, tris, nt;
            float m[4][3];
            if (!entityCol(ent, cm, col, verts, tris, nt) || !sa_entgeom::entityRows(g_ram, ent, m))
                return;
            for (uint32_t t = 0; t < nt && t < 30000 && n < maxOut; ++t)
            {
                if (arr && rd32(arr + 4u * t))
                    continue; // has a location triangle: it grows plants
                const uint32_t tp = tris + 8u * t;
                if (tp + 8 > PS2_RAM_SIZE)
                    break;
                const uint8_t surf = g_ram[tp + 6];
                if (!fixPaved(surf))
                    continue; // only hard ground: layers of default-surface collision lie under half the map's grass (river banks, lots)
                OtherTri o;
                o.surf = surf;
                o.ent = ent;
                bool ok = true;
                float tl[3] = {1e9f, 1e9f, 1e9f}, th[3] = {-1e9f, -1e9f, -1e9f};
                for (int v = 0; v < 3 && ok; ++v)
                {
                    uint16_t vi = 0;
                    std::memcpy(&vi, g_ram + tp + 2u * static_cast<uint32_t>(v), 2);
                    const uint32_t va = verts + 6u * vi;
                    int16_t q[3];
                    if (va + 6 > PS2_RAM_SIZE)
                    {
                        ok = false;
                        break;
                    }
                    std::memcpy(q, g_ram + va, 6);
                    const float px = q[0] * (1.0f / 128.0f), py = q[1] * (1.0f / 128.0f), pz = q[2] * (1.0f / 128.0f);
                    float w[3];
                    for (int a = 0; a < 3; ++a)
                        w[a] = px * m[0][a] + py * m[1][a] + pz * m[2][a] + m[3][a];
                    o.x[v] = w[0];
                    o.y[v] = w[1];
                    o.z[v] = w[2];
                    for (int a = 0; a < 3; ++a)
                    {
                        tl[a] = std::min(tl[a], w[a]);
                        th[a] = std::max(th[a], w[a]);
                    }
                }
                if (!ok || th[0] < lo[0] || tl[0] > hi[0] || th[1] < lo[1] || tl[1] > hi[1] || th[2] < lo[2] || tl[2] > hi[2])
                    continue;
                out[n++] = o;
            }
        }

        // the non-plant collision triangles near the ground triangle (x, y, z): the plant manager's cached entities and the static entity index
        int fixGather(const float x[3], const float y[3], const float z[3], OtherTri *out, int maxOut)
        {
            const float lo[3] = {std::min({x[0], x[1], x[2]}) - kFixMargin, std::min({y[0], y[1], y[2]}) - kFixMargin, std::min({z[0], z[1], z[2]}) - kFixBelow - 0.05f};
            const float hi[3] = {std::max({x[0], x[1], x[2]}) + kFixMargin, std::max({y[0], y[1], y[2]}) + kFixMargin, std::max({z[0], z[1], z[2]}) + kFixAbove + 0.05f};
            int n = 0;
            uint32_t e = rd32(kPlantEntCache) & 0x1FFFFFFFu;
            for (int guard = 0; e && guard < 4000 && n < maxOut; ++guard, e = rd32(e + 0x0C) & 0x1FFFFFFFu)
            {
                const uint32_t ent = rd32(e) & 0x1FFFFFFFu, arr = rd32(e + 4) & 0x1FFFFFFFu;
                if (!ent || !arr || ((rd32(ent + 0x34) >> 16) & 7u) == 2u)
                    continue;
                uint32_t cm, col, verts, tris, nt;
                float bl[3], bh[3], m[4][3];
                if (!entityCol(ent, cm, col, verts, tris, nt) || !entityBox(ent, cm, bl, bh, m))
                    continue;
                if (bh[0] < lo[0] || bl[0] > hi[0] || bh[1] < lo[1] || bl[1] > hi[1] || bh[2] < lo[2] || bl[2] > hi[2])
                    continue;
                fixScanEntity(ent, arr, lo, hi, out, n, maxOut);
            }
            for (const WEnt &w : g_wIdx)
            {
                if (n >= maxOut)
                    break;
                if (w.hi[0] < lo[0] || w.lo[0] > hi[0] || w.hi[1] < lo[1] || w.lo[1] > hi[1] || w.hi[2] < lo[2] || w.lo[2] > hi[2])
                    continue;
                fixScanEntity(w.ent, 0, lo, hi, out, n, maxOut);
            }
            return n;
        }

        void fixAnalyse(const float P[3][3], uint64_t key, Fix &fx)
        {
            fx.pieces.clear();
            fx.state = 0;
            const float ox = (P[0][0] + P[1][0] + P[2][0]) / 3.0f, oy = (P[0][1] + P[1][1] + P[2][1]) / 3.0f, oz = (P[0][2] + P[1][2] + P[2][2]) / 3.0f;
            float wx[3], wy[3], wz[3], lx[3], ly[3], lz[3];
            for (int i = 0; i < 3; ++i)
            {
                wx[i] = P[i][0];
                wy[i] = P[i][1];
                wz[i] = P[i][2];
                lx[i] = wx[i] - ox;
                ly[i] = wy[i] - oy;
                lz[i] = wz[i] - oz;
            }
            const Plane pl = planeOf(lx, ly, lz);
            Poly base;
            for (int i = 0; i < 3; ++i)
            {
                base.x[i] = lx[i];
                base.y[i] = ly[i];
            }
            base.n = 3;
            polyCcw(base);
            const float areaL = polyArea(base);
            if (!pl.ok || !(areaL > 1e-3f))
                return;
            static OtherTri cand[kFixMaxCand];
            const int nc = fixGather(wx, wy, wz, cand, kFixMaxCand);
            g_fixCand.fetch_add(static_cast<uint32_t>(nc), std::memory_order_relaxed);
            std::vector<Poly> pieces;
            pieces.push_back(base);
            bool touched = false;
            for (int ci = 0; ci < nc && !pieces.empty(); ++ci)
            {
                const OtherTri &o = cand[ci];
                float tx[3], ty[3], tz[3];
                for (int i = 0; i < 3; ++i)
                {
                    tx[i] = o.x[i] - ox;
                    ty[i] = o.y[i] - oy;
                    tz[i] = o.z[i] - oz;
                }
                const Plane pt = planeOf(tx, ty, tz);
                if (!pt.ok)
                    continue;
                // the part of the other triangle's footprint whose height is within [-below, +above] of the ground triangle
                const float d0 = pt.z0 - pl.z0, dx = pt.zx - pl.zx, dy = pt.zy - pl.zy;
                Poly r;
                for (int i = 0; i < 3; ++i)
                {
                    r.x[i] = tx[i];
                    r.y[i] = ty[i];
                }
                r.n = 3;
                polyCcw(r);
                r = clipHalf(r, dx, dy, d0 + kFixBelow);
                if (r.n >= 3)
                    r = clipHalf(r, -dx, -dy, kFixAbove - d0);
                if (r.n < 3 || polyArea(r) < 1e-3f)
                    continue;
                {
                    // the ground triangle must reach into the region grown by the margin by a real area (a triangle that only meets it in a point does nothing)
                    Poly in = base;
                    for (int e = 0; e < r.n && in.n >= 3; ++e)
                    {
                        const int f = (e + 1) % r.n;
                        const float a = -(r.y[f] - r.y[e]), b = r.x[f] - r.x[e];
                        in = clipHalf(in, a, b, (r.y[f] - r.y[e]) * r.x[e] - (r.x[f] - r.x[e]) * r.y[e] + kFixMargin * std::sqrt(a * a + b * b));
                    }
                    if (in.n < 3 || polyArea(in) < kFixMinOverlap)
                        continue;
                }
                std::vector<Poly> next;
                for (const Poly &q : pieces)
                {
                    Poly rem = q;
                    for (int e = 0; e < r.n && rem.n >= 3; ++e)
                    {
                        const int f = (e + 1) % r.n;
                        const float a = -(r.y[f] - r.y[e]), b = r.x[f] - r.x[e];
                        const float c = (r.y[f] - r.y[e]) * r.x[e] - (r.x[f] - r.x[e]) * r.y[e] + kFixMargin * std::sqrt(a * a + b * b); // edge moved outwards by the margin
                        const Poly out = clipHalf(rem, -a, -b, -c);
                        if (out.n >= 3 && polyArea(out) > 1e-3f && next.size() < 4u * kFixMaxPieces)
                            next.push_back(out);
                        rem = clipHalf(rem, a, b, c);
                    }
                }
                float before = 0, after = 0;
                for (const Poly &q : pieces)
                    before += polyArea(q);
                for (const Poly &q : next)
                    after += polyArea(q);
                if (after < before - 1e-2f) // this triangle really cuts something off
                {
                    touched = true;
                    if (g_fixLog.load(std::memory_order_relaxed) > 0)
                        std::fprintf(stderr, "[grassfix] L %.2f %.2f %.2f / %.2f %.2f %.2f / %.2f %.2f %.2f cut by ent %08x surf %u tri %.2f %.2f %.2f / %.2f %.2f %.2f / %.2f %.2f %.2f dz0 %.3f region %.2f m2 removed %.2f m2\n",
                                     P[0][0], P[0][1], P[0][2], P[1][0], P[1][1], P[1][2], P[2][0], P[2][1], P[2][2], o.ent, o.surf, o.x[0], o.y[0], o.z[0], o.x[1], o.y[1], o.z[1], o.x[2], o.y[2], o.z[2], d0, polyArea(r), before - after);
                }
                pieces.swap(next);
            }
            if (!touched)
                return; // nothing overlaps: the triangle is queued as it is
            if (g_fixLog.load(std::memory_order_relaxed) > 0)
                g_fixLog.fetch_sub(1, std::memory_order_relaxed);
            float total = 0;
            for (const Poly &q : pieces)
                total += polyArea(q);
            if (pieces.empty() || total < 0.02f * areaL)
            {
                fx.state = 1;
                return;
            }
            for (const Poly &q : pieces)
                for (int i = 1; i + 1 < q.n; ++i)
                {
                    FixPiece pc;
                    const int idx[3] = {0, i, i + 1};
                    Poly tri;
                    tri.n = 3;
                    for (int k = 0; k < 3; ++k)
                    {
                        tri.x[k] = q.x[idx[k]];
                        tri.y[k] = q.y[idx[k]];
                        pc.v[k][0] = tri.x[k] + ox;
                        pc.v[k][1] = tri.y[k] + oy;
                        pc.v[k][2] = pl.z0 + pl.zx * tri.x[k] + pl.zy * tri.y[k] + oz;
                    }
                    pc.frac = std::fabs(polyArea(tri)) / areaL;
                    if (pc.frac > 1e-4f)
                        fx.pieces.push_back(pc);
                }
            {
                uint64_t h = key * 0xBF58476D1CE4E5B9ull;
                h ^= h >> 29;
                h *= 0x94D049BB133111EBull;
                h ^= h >> 32;
                fx.u0 = static_cast<float>(h & 0xFFFFFFu) / 16777216.0f;
            }
            std::sort(fx.pieces.begin(), fx.pieces.end(), [](const FixPiece &a, const FixPiece &b) { return a.frac > b.frac; });
            fx.kept = 0.0f;
            for (const FixPiece &pc : fx.pieces)
                fx.kept += pc.frac;
            if (fx.pieces.size() > static_cast<size_t>(kFixMaxPieces))
                fx.pieces.resize(kFixMaxPieces);
            fx.state = fx.pieces.empty() ? 1 : 2;
        }

        // 0: queue as the game does, 1: nothing, 2: the pieces of *out, 3: not analysed yet (nothing this frame)
        int fixLookup(const float P[3][3], const Fix **out)
        {
            uint64_t key = 1469598103934665603ull;
            for (int i = 0; i < 3; ++i)
                for (int k = 0; k < 3; ++k)
                {
                    uint32_t b;
                    std::memcpy(&b, &P[i][k], 4);
                    key = (key ^ b) * 1099511628211ull;
                }
            const uint64_t frame = gtasa::drawdist::frameCount();
            if (g_fixClearReq.exchange(false))
                g_fix.clear();
            if (g_fixBudgetFrame != frame)
            {
                g_fixBudgetFrame = frame;
                g_fixBudgetUsed = 0.0;
                const auto t0 = std::chrono::steady_clock::now();
                fixIndexStep(frame);
                g_wIndexUs.fetch_add(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count()), std::memory_order_relaxed);
                if ((frame & 255u) == 0 && g_fix.size() > 512)
                    for (auto i2 = g_fix.begin(); i2 != g_fix.end();)
                        i2 = (frame - i2->second.lastUse > 600) ? g_fix.erase(i2) : std::next(i2);
            }
            auto it = g_fix.find(key);
            if (it != g_fix.end() && frame - it->second.frame < kFixRefresh)
            {
                it->second.lastUse = frame;
                *out = &it->second;
                return it->second.state == 0 ? 0 : (it->second.state == 1 ? 1 : 2);
            }
            if (g_wLast == 0)
                return 0; // the entity index is not built yet (the first frames after a start / load): the game's own, analysed later
            if (g_fixBudgetUsed >= kFixBudgetUs)
            {
                if (it != g_fix.end())
                {
                    *out = &it->second;
                    return it->second.state == 0 ? 0 : (it->second.state == 1 ? 1 : 2);
                }
                g_fixSkipped.fetch_add(1, std::memory_order_relaxed);
                return 3; // not analysed yet: not drawn this frame (it is analysed within a few frames)
            }
            const auto t0 = std::chrono::steady_clock::now();
            Fix &fx = g_fix[key];
            fx.frame = frame;
            fx.lastUse = frame;
            fixAnalyse(P, key, fx);
            const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
            g_fixBudgetUsed += us;
            g_fixAnalyseUs.fetch_add(static_cast<uint64_t>(us), std::memory_order_relaxed);
            g_fixAnalysed.fetch_add(1, std::memory_order_relaxed);
            (fx.state == 0 ? g_fixClear : (fx.state == 1 ? g_fixDropped : g_fixSplit)).fetch_add(1, std::memory_order_relaxed);
            g_fixCached.store(g_fix.size(), std::memory_order_relaxed);
            *out = &fx;
            return fx.state == 0 ? 0 : (fx.state == 1 ? 1 : 2);
        }

        bool callOriginal(PS2Runtime::RecompiledFunction fn, uint32_t entry, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

        // how many lots of 8 of a triangle's `cnt` plants each piece gets (give[], zeroed by the caller); the number of pieces
        size_t fixShare(const Fix &fx, uint16_t cnt, uint32_t *give)
        {
            // A triangle's plants come in units of 8 (the caller's count is 8 or 16). The units are spread over the pieces by their
            // area (whole shares first, the rest by a lottery); the count is kept as it was while at least half of the triangle is left (the same plants on
            // less ground) and falls in proportion below that; the fractional unit is decided by the triangle's fixed random number.
            const float units = static_cast<float>(cnt) / 8.0f * std::min(1.0f, 2.0f * fx.kept);
            uint32_t total = static_cast<uint32_t>(units + fx.u0);
            const size_t np = std::min<size_t>(fx.pieces.size(), kFixMaxPieces);
            uint32_t used = 0;
            for (size_t i = 0; i < np; ++i)
            {
                const float ideal = static_cast<float>(total) * fx.pieces[i].frac / std::max(fx.kept, 1e-6f);
                give[i] = static_cast<uint32_t>(ideal);
                used += give[i];
            }
            for (uint32_t k = 0; used < total && np && k < 64; ++k, ++used) // the rest by a lottery weighted by area (the triangle's fixed number, stepped by the golden ratio)
            {
                const float r = std::fmod(fx.u0 * 7.31f + 0.618034f * static_cast<float>(k + 1), 1.0f) * fx.kept;
                float acc = 0.0f;
                size_t pick = np - 1;
                for (size_t i = 0; i < np; ++i)
                {
                    acc += fx.pieces[i].frac;
                    if (r < acc)
                    {
                        pick = i;
                        break;
                    }
                }
                ++give[pick];
            }
            return np;
        }

        // ---- The drawing's side of the gentle grass. All of it belongs to the thread that draws (guest RAM through g_ram) --------
        int plantNodeIndex(uint32_t p);
        constexpr uint32_t kGrassRecords = kPlantPoolCount + kExtraMax, kPopLots = 24u;
        struct GrassRecord
        {
            uint32_t key[3] = {}; // its first corner and its random number: another triangle took the record when they change
            double born = 0.0;    // drawing clock when the drawing first saw it (or when its pavement cut was ready)
            uint64_t bornFrame = 0;
            struct
            {
                uint64_t frame = 0; // last drawn frame in view
                uint32_t lots = 0;
                float opacity[kPopLots] = {}; // per lot of 8 plants (`plants pop`)
            } seen[3];
        };
        GrassRecord g_grass[kGrassRecords];
        double g_grassClock = 0.0; // seconds of drawing, a pause counts as one frame
        uint64_t g_grassFrame = 0;

        // `plants pop`: plants whose opacity changes by more than kPopStep from one frame to the next while their triangle stays in view
        constexpr float kPopStep = 0.05f;
        std::atomic<bool> g_popOn{false};
        std::atomic<uint64_t> g_popIn{0}, g_popOut{0}, g_popDist{0}, g_popFrames{0}, g_popDrawn{0}, g_popSeen{0}, g_popFarthest{0}, g_popNear{0};
        std::atomic<double> g_popSince{0.0};
        std::string popReport(const std::string &how)
        {
            const double secs = std::max(1e-3, (sa_clock::nowMsF() - g_popSince.load()) / 1000.0);
            const uint64_t in = g_popIn.load(), out = g_popOut.load(), frames = std::max<uint64_t>(1, g_popFrames.load());
            char b[400];
            std::snprintf(b, sizeof(b), "ok secs=%.1f frames=%llu in_per_s=%.1f out_per_s=%.1f at=%.1f drawn=%.0f visible=%.0f farthest=%.1f late=%u late_objects=%u near=%.0f", secs,
                          static_cast<unsigned long long>(frames), static_cast<double>(in) / secs, static_cast<double>(out) / secs,
                          static_cast<double>(g_popDist.load()) / static_cast<double>(std::max<uint64_t>(1, in + out)), static_cast<double>(g_popDrawn.load()) / static_cast<double>(frames),
                          static_cast<double>(g_popSeen.load()) / static_cast<double>(frames), static_cast<double>(g_popFarthest.load()), g_lateAdds.load(), g_lateObjects.load(),
                          static_cast<double>(g_popNear.load()) / static_cast<double>(frames));
            if (how != "pop")
            {
                for (auto *c : {&g_popIn, &g_popOut, &g_popDist, &g_popFrames, &g_popDrawn, &g_popSeen, &g_popFarthest, &g_popNear})
                    c->store(0);
                g_lateAdds.store(0);
                g_lateObjects.store(0);
                g_popSince.store(sa_clock::nowMsF());
                g_popOn.store(how == "pop reset");
            }
            return b;
        }
        void popStep(float was, float now, float dist)
        {
            if (std::fabs(now - was) <= kPopStep)
                return;
            (now > was ? g_popIn : g_popOut).fetch_add(8, std::memory_order_relaxed);
            g_popDist.fetch_add(static_cast<uint64_t>(dist * 8.0f), std::memory_order_relaxed);
        }
        // the opacity the VU1 program gives a plant at `d`
        float grassOpacity(float d)
        {
            const float f2 = rdf(kPlantFar2), c2 = rdf(kPlantClose2);
            return std::clamp((f2 - d * d) / std::max(1.0f, f2 - c2), 0.0f, 1.0f);
        }
        void popNote(GrassRecord *r, uint32_t slot, const float *opacity, uint32_t lots, float dist)
        {
            lots = std::min(lots, kPopLots);
            uint32_t seen = 0;
            for (uint32_t i = 0; i < lots; ++i)
                seen += opacity[i] > 0.02f ? 8u : 0u;
            g_popDrawn.fetch_add(8u * lots, std::memory_order_relaxed);
            g_popSeen.fetch_add(seen, std::memory_order_relaxed);
            if (seen && static_cast<uint64_t>(dist) > g_popFarthest.load(std::memory_order_relaxed))
                g_popFarthest.store(static_cast<uint64_t>(dist), std::memory_order_relaxed);
            if (!r || slot > 2u)
                return;
            auto &s = r->seen[slot];
            const bool compare = s.frame + 1u == g_grassFrame || (s.frame != g_grassFrame && r->bornFrame == g_grassFrame);
            for (uint32_t i = 0; i < kPopLots; ++i)
            {
                const float now = i < lots ? opacity[i] : 0.0f, was = s.frame + 1u == g_grassFrame && i < s.lots ? s.opacity[i] : 0.0f;
                if (compare && (i < lots || i < s.lots))
                    popStep(was, now, dist);
                s.opacity[i] = now;
            }
            s.lots = lots;
            s.frame = g_grassFrame;
        }

        // once a drawn frame, before the plants: which records hold another triangle than in the last one
        void grassSeen() // the clock stops during a hitch, so that no plant jumps in opacity
        {
            static auto last = std::chrono::steady_clock::now();
            static uint8_t live[kGrassRecords];
            const auto now = std::chrono::steady_clock::now();
            g_grassClock += std::min(0.03, std::chrono::duration<double>(now - last).count());
            last = now;
            const bool pop = g_popOn.load(std::memory_order_relaxed);
            const uint64_t before = g_grassFrame++;
            std::memset(live, 0, sizeof(live));
            const float cx = rdf(kCamMatrix + 0x30u), cy = rdf(kCamMatrix + 0x34u);
            const auto gone = [&](const GrassRecord &r) {
                for (const auto &s : r.seen)
                    for (uint32_t i = 0; pop && s.frame == before && before && i < s.lots; ++i)
                        popStep(s.opacity[i], 0.0f, std::hypot(sa_guest::asFloat(r.key[0]) - cx, sa_guest::asFloat(r.key[1]) - cy));
            };
            for (uint32_t li = 0; li < 4; ++li)
            {
                uint32_t p = rd32(kPlantListHeads + 4u * li) & 0x1FFFFFFFu;
                for (uint32_t n = 0; p && n < kGrassRecords; ++n, p = rd32(p + 0x4C) & 0x1FFFFFFFu)
                {
                    const int i = plantNodeIndex(p);
                    if (i < 0)
                        break;
                    live[i] = 1;
                    GrassRecord &r = g_grass[i];
                    const uint32_t key[3] = {rd32(p), rd32(p + 4), rd32(p + 0x34)};
                    if (std::memcmp(key, r.key, sizeof(key)) == 0)
                        continue;
                    gone(r);
                    r = GrassRecord{};
                    std::memcpy(r.key, key, sizeof(key));
                    r.born = g_grassClock;
                    r.bornFrame = g_grassFrame;
                }
            }
            for (uint32_t i = 0; i < kGrassRecords; ++i)
                if (!live[i] && (g_grass[i].key[0] | g_grass[i].key[1] | g_grass[i].key[2]))
                {
                    gone(g_grass[i]);
                    g_grass[i] = GrassRecord{};
                }
            if (pop)
                g_popFrames.fetch_add(1, std::memory_order_relaxed);
        }
        // the record of the triangle CPlantMgr::Render is queueing (it keeps it in $s3)
        GrassRecord *grassRecord(R5900Context *ctx, uint32_t d0)
        {
            const uint32_t p = GPR_U32(ctx, 19) & 0x1FFFFFFFu;
            const int i = GPR_U32(ctx, 31) == kPlantQueueRetAddr ? plantNodeIndex(p) : -1;
            return i >= 0 && rd32(p) == rd32(d0) && rd32(p + 4) == rd32(d0 + 4) ? &g_grass[i] : nullptr;
        }
        float centreDistance(uint32_t d0)
        {
            const float gx = (rdf(d0) + rdf(d0 + 0x0C) + rdf(d0 + 0x18)) / 3.0f, gy = (rdf(d0 + 4) + rdf(d0 + 0x10) + rdf(d0 + 0x1C)) / 3.0f;
            return std::hypot(rdf(kCamMatrix + 0x30u) - gx, rdf(kCamMatrix + 0x34u) - gy);
        }
        // the distance on the ground from (px, py) to the triangle P (0 on it)
        float groundDistance(const float P[3][3], float px, float py)
        {
            float best = 1e18f;
            int side = 0;
            for (int i = 0; i < 3; ++i)
            {
                const float *a = P[i], *b = P[(i + 1) % 3];
                const float ex = b[0] - a[0], ey = b[1] - a[1], x = px - a[0], y = py - a[1];
                const float t = std::clamp((x * ex + y * ey) / std::max(1e-6f, ex * ex + ey * ey), 0.0f, 1.0f);
                best = std::min(best, (x - t * ex) * (x - t * ex) + (y - t * ey) * (y - t * ey));
                side += ex * y - ey * x >= 0.0f ? 1 : -1;
            }
            return side == 3 || side == -3 ? 0.0f : std::sqrt(best);
        }

        // `plants pop` near=: plants a frame on the triangles that come within 30 units of the camera
        void popNear(uint32_t d0, uint32_t plants)
        {
            float P[3][3];
            for (uint32_t v = 0; v < 3; ++v)
                for (uint32_t c = 0; c < 3; ++c)
                    P[v][c] = rdf(d0 + 12u * v + 4u * c);
            if (groundDistance(P, rdf(kCamMatrix + 0x30u), rdf(kCamMatrix + 0x34u)) < 30.0f)
                g_popNear.fetch_add(plants, std::memory_order_relaxed);
        }
        void popNoteOld(R5900Context *ctx, uint32_t d0, uint32_t plants)
        {
            float o[kPopLots];
            const float d = centreDistance(d0);
            popNear(d0, plants);
            std::fill(std::begin(o), std::end(o), std::min(1.0f, grassOpacity(d) * static_cast<float>(g_ram[d0 + 0x3B]) / 128.0f));
            popNote(grassRecord(ctx, d0), GPR_U32(ctx, 16), o, plants / 8u, d);
        }

        // The seed with which the plant program scatters the plants 8 n .. 8 n + 7 of a triangle that has the seed `seed` where it would
        // put them if it drew the triangle in one go. The seed starts VU1's random register, a 23-bit shift register, and the program
        // takes a fixed number of steps: 98 from the first 8 plants of a batch to the second, 4582 from a batch of 16 to the next
        // (96 for each 8, 274 for drawing each plant, the rest between them). The register is linear, so a jump is a table look-up.
        constexpr uint32_t kRandomBits = (1u << 23) - 1u;
        struct SeedJump
        {
            uint32_t t[3][256];
            explicit SeedJump(uint32_t steps)
            {
                uint32_t column[23];
                for (uint32_t b = 0; b < 23; ++b)
                {
                    uint32_t v = 1u << b;
                    for (uint32_t n = 0; n < steps; ++n)
                        v = ((v << 1) ^ ((v >> 4) & 1u) ^ ((v >> 22) & 1u)) & kRandomBits; // RNEXT
                    column[b] = v;
                }
                for (uint32_t part = 0; part < 3; ++part)
                    for (uint32_t i = 0; i < 256; ++i)
                    {
                        t[part][i] = 0;
                        for (uint32_t b = 0; b < 8 && 8 * part + b < 23; ++b)
                            t[part][i] ^= (i >> b) & 1u ? column[8 * part + b] : 0u;
                    }
            }
            uint32_t operator()(uint32_t v) const { return t[0][v & 0xFFu] ^ t[1][(v >> 8) & 0xFFu] ^ t[2][(v >> 16) & 0x7Fu]; }
        };

        // Lots that wait for the game's descriptor buffer. They are written straight into it; only the one that fills it goes through
        // the game's own function (which sends the buffer off). If an EE checkpoint cuts that call short, the rest goes out with the
        // next triangle, so no lot is missing for a frame.
        struct Lot
        {
            uint8_t bytes[kPlantTriSize];
        };
        std::vector<Lot> g_lots;
        size_t g_lotAt = 0;
        uint32_t g_lotSet = 0;

        void grassQueue(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t d0, uint32_t set, uint32_t ra)
        {
            if (g_lotAt < g_lots.size() && g_lotSet != set)
                g_lotAt = g_lots.size();
            if (g_lotAt >= g_lots.size())
            {
                g_lots.clear();
                g_lotAt = 0;
            }
            g_lotSet = set;
            const float k = rdf(kGrassKScratch), end = kGrassEnd * k;
            float P[3][3];
            bool sane = true;
            for (int v = 0; v < 3; ++v)
                for (int c = 0; c < 3; ++c)
                {
                    P[v][c] = rdf(d0 + 12u * static_cast<uint32_t>(v) + 4u * static_cast<uint32_t>(c));
                    sane = sane && std::isfinite(P[v][c]) && std::fabs(P[v][c]) < 20000.0f;
                }
            uint16_t cnt = 0;
            std::memcpy(&cnt, g_ram + d0 + 0x26, 2);
            if (sane && cnt)
            {
                GrassRecord *r = grassRecord(ctx, d0);
                const float d = groundDistance(P, rdf(kCamMatrix + 0x30u), rdf(kCamMatrix + 0x34u));
                const bool fix = g_grassFix.load(std::memory_order_relaxed);
                const Fix *fx = nullptr;
                const auto t0 = std::chrono::steady_clock::now();
                const int act = fix ? fixLookup(P, &fx) : 0; // also beyond the end: the cut is ready when the grass begins to show
                if (act == 3 && r)
                    r->born = g_grassClock;
                float opacity[kPopLots];
                uint32_t noted = 0;
                if (act != 1 && act != 3 && d < end)
                {
                    Lot lot;
                    std::memcpy(lot.bytes, g_ram + d0, sizeof(lot.bytes));
                    float seed;
                    std::memcpy(&seed, lot.bytes + 0x40, 4);
                    const float u = std::fmod(std::fabs(seed) * 997.0f, 1.0f), far = grassOpacity(centreDistance(d0));
                    const float birth = r ? std::clamp(static_cast<float>((g_grassClock - r->born) / kGrassBirth), 0.0f, 1.0f) : 1.0f;
                    const float alpha = static_cast<float>(lot.bytes[0x3B]) * birth * birth * (3.0f - 2.0f * birth);
                    uint32_t give[kFixMaxPieces] = {}, i = 0;
                    const size_t np = act == 2 ? fixShare(*fx, cnt, give) : 1u;
                    if (act != 2)
                        give[0] = (cnt + 7u) / 8u;
                    const uint16_t eight = 8;
                    std::memcpy(lot.bytes + 0x26, &eight, 2);
                    for (size_t pi = 0; pi < np; ++pi)
                    {
                        if (act == 2)
                            std::memcpy(lot.bytes, fx->pieces[pi].v, 36);
                        static const SeedJump toSecond(98), toNextBatch(4582);
                        uint32_t batch = 0;
                        std::memcpy(&batch, g_ram + d0 + 0x40, 4);
                        batch &= kRandomBits;
                        for (uint32_t n = 0; n < give[pi]; ++n, ++i)
                        {
                            if (n && !(n & 1u))
                                batch = toNextBatch(batch);
                            const float q = std::max(1e-3f, std::fmod(u + 0.618034f * static_cast<float>(i), 1.0f));
                            const float last = kGrassThinFrom * std::pow(q, -1.0f / g_thinNew.load(std::memory_order_relaxed));
                            const float a = alpha * std::clamp((last - d) / (kGrassLotFade * last), 0.0f, 1.0f);
                            if (noted < kPopLots)
                                opacity[noted++] = std::min(1.0f, a / 128.0f * far);
                            if (a * far < 2.0f) // under 2 percent: not worth its vertices
                                continue;
                            lot.bytes[0x3B] = static_cast<uint8_t>(a);
                            const uint32_t at = 0x3F800000u | (n & 1u ? toSecond(batch) : batch);
                            std::memcpy(lot.bytes + 0x40, &at, 4);
                            g_lots.push_back(lot);
                        }
                    }
                    g_plantPlantsIn.fetch_add(cnt, std::memory_order_relaxed);
                }
                if (g_popOn.load(std::memory_order_relaxed) && noted)
                    popNear(d0, cnt);
                if (g_popOn.load(std::memory_order_relaxed))
                    popNote(r, GPR_U32(ctx, 16), opacity, noted, centreDistance(d0));
                g_fixQueueUs.fetch_add(static_cast<uint64_t>(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count()), std::memory_order_relaxed);
            }
            while (g_lotAt < g_lots.size())
            {
                const Lot &lot = g_lots[g_lotAt++];
                g_plantPlantsOut.fetch_add(8, std::memory_order_relaxed);
                const uint32_t have = rd32(kPlantBuffer);
                if (rd32(kPlantBuffer + kPlantBufferSet) == set && have + 1u < kPlantBufferMax)
                {
                    std::memcpy(g_ram + kPlantBuffer + 4u + have * kPlantTriSize, lot.bytes, sizeof(lot.bytes));
                    wr32(kPlantBuffer, have + 1u);
                    continue;
                }
                std::memcpy(g_ram + d0, lot.bytes, sizeof(lot.bytes));
                SET_GPR_U32(ctx, 4, d0);
                SET_GPR_U32(ctx, 5, set);
                SET_GPR_U32(ctx, 31, ra);
                if (!callOriginal(g_origPlantQueue, kFnPlantQueue, rdram, ctx, runtime))
                    return; // cut short by a checkpoint: the scheduler resumes the call, the rest follows with the next triangle
            }
            SET_GPR_U32(ctx, 31, ra);
            ctx->pc = ra;
        }

        // Plants of the triangles beyond the game's 80: the VU1 program scatters `count` plants over the triangle, so a triangle
        // three times as far, covering nine times the ground, would cost nine times the vertices for blades a pixel high. The
        // count in the queued descriptor is cut by (80 / d) ^ e (e = 2.5 by default; 2 = the same number of plants per ring; SA_PLANT_THIN), rounded up to the program's
        // multiple of 8, and a triangle that would keep fewer than 4 plants is not queued at all. The seed is untouched, so the first plants of a triangle stay when its count grows.
        PS2_GUEST_CC void plantQueueHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t d0 = GPR_U32(ctx, 4) & 0x1FFFFFFFu;
            if (!d0 || d0 + 0x54 > PS2_RAM_SIZE)
                return g_origPlantQueue(rdram, ctx, runtime);
            const uint32_t ra = GPR_U32(ctx, 31), a1 = GPR_U32(ctx, 5);
            if (rdf(kGrassKScratch) > 0.0f)
                return grassQueue(rdram, ctx, runtime, d0, a1, ra);
            if (!g_plantsEnvOff) // any triangle beyond 80 is one of ours (also while the setting is lowered and they are being removed)
            {
                const float cx = rdf(kCamMatrix + 0x30u), cy = rdf(kCamMatrix + 0x34u); // the camera position
                float dmin = 1e9f;
                float gx = 0, gy = 0;
                for (uint32_t o : {0x00u, 0x0Cu, 0x18u})
                {
                    const float x = rdf(d0 + o), y = rdf(d0 + o + 4);
                    gx += x / 3.0f;
                    gy += y / 3.0f;
                    dmin = std::min(dmin, std::hypot(cx - x, cy - y));
                }
                dmin = std::min(dmin, std::hypot(cx - gx, cy - gy));
                if (dmin > kPlantStaleR)
                {
                    uint16_t n = 0;
                    std::memcpy(&n, g_ram + d0 + 0x26, 2);
                    const float f = std::pow(kPlantStaleR / dmin, g_thinExp.load(std::memory_order_relaxed));
                    const float want = static_cast<float>(n) * f;
                    uint32_t m = want < 4.0f ? 0u : std::min<uint32_t>(n, (static_cast<uint32_t>(std::ceil(want)) + 7u) & ~7u);
                    if (m != n)
                    {
                        const uint16_t mm = static_cast<uint16_t>(m);
                        std::memcpy(g_ram + d0 + 0x26, &mm, 2);
                        g_plantThinned.fetch_add(1, std::memory_order_relaxed);
                    }
                    g_plantPlantsIn.fetch_add(n, std::memory_order_relaxed);
                    g_plantPlantsOut.fetch_add(m, std::memory_order_relaxed);
                    if (g_popOn.load(std::memory_order_relaxed))
                        popNoteOld(ctx, d0, m);
                    if (m == 0)
                    {
                        ctx->pc = ra; // nothing to draw for this triangle: the call returns at once
                        return;
                    }
                }
                else if (g_popOn.load(std::memory_order_relaxed))
                {
                    uint16_t n = 0;
                    std::memcpy(&n, g_ram + d0 + 0x26, 2);
                    popNoteOld(ctx, d0, n);
                }
            }
            if (g_grassFix.load(std::memory_order_relaxed))
            {
                float P[3][3];
                for (int v = 0; v < 3; ++v)
                    for (int k = 0; k < 3; ++k)
                        P[v][k] = rdf(d0 + 12u * static_cast<uint32_t>(v) + 4u * static_cast<uint32_t>(k));
                bool sane = true;
                for (int v = 0; v < 3; ++v)
                    for (int k = 0; k < 3; ++k)
                        sane = sane && std::isfinite(P[v][k]) && std::fabs(P[v][k]) < 20000.0f;
                if (sane)
                {
                    const auto t0 = std::chrono::steady_clock::now();
                    const Fix *fx = nullptr;
                    const int act = fixLookup(P, &fx);
                    uint16_t cnt = 0;
                    std::memcpy(&cnt, g_ram + d0 + 0x26, 2);
                    g_fixPlantsIn.fetch_add(cnt, std::memory_order_relaxed);
                    if (act == 1 || act == 3)
                    {
                        ctx->pc = ra;
                        return;
                    }
                    if (act == 2)
                    {
                        uint8_t saved[0x24];
                        std::memcpy(saved, g_ram + d0, sizeof(saved));
                        g_fixQueued.fetch_add(1, std::memory_order_relaxed);
                        uint32_t give[kFixMaxPieces] = {};
                        const size_t np = fixShare(*fx, cnt, give);
                        for (size_t pi = 0; pi < np; ++pi)
                        {
                            const FixPiece &pc = fx->pieces[pi];
                            const uint32_t mi = give[pi] * 8u;
                            if (!mi)
                                continue;
                            for (int v = 0; v < 3; ++v)
                                for (int k = 0; k < 3; ++k)
                                    wrf(d0 + 12u * static_cast<uint32_t>(v) + 4u * static_cast<uint32_t>(k), pc.v[v][k]);
                            const uint16_t mm = static_cast<uint16_t>(std::min<uint32_t>(mi, 0xFFF8u));
                            std::memcpy(g_ram + d0 + 0x26, &mm, 2);
                            g_fixPieceQueued.fetch_add(1, std::memory_order_relaxed);
                            g_fixPlantsOut.fetch_add(mm, std::memory_order_relaxed);
                            SET_GPR_U32(ctx, 4, d0);
                            SET_GPR_U32(ctx, 5, a1);
                            if (!callOriginal(g_origPlantQueue, kFnPlantQueue, rdram, ctx, runtime))
                                return; // cut short by a checkpoint: the scheduler resumes the call
                        }
                        std::memcpy(g_ram + d0, saved, sizeof(saved));
                        std::memcpy(g_ram + d0 + 0x26, &cnt, 2);
                        SET_GPR_U32(ctx, 4, d0);
                        SET_GPR_U32(ctx, 31, ra);
                        ctx->pc = ra;
                        g_fixQueueUs.fetch_add(static_cast<uint64_t>(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count()), std::memory_order_relaxed);
                        return;
                    }
                    g_fixPlantsOut.fetch_add(cnt, std::memory_order_relaxed);
                    g_fixQueueUs.fetch_add(static_cast<uint64_t>(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count()), std::memory_order_relaxed);
                }
            }
            g_origPlantQueue(rdram, ctx, runtime);
        }

        // ---- Plant list check (SA_PLANT_CHECK=1, diagnostics, default off) -----------------------------------------------
        // Walks the free list and the 4 render lists (next +0x4C, previous +0x50): every node must be a pool record, be in one
        // list only, and its previous pointer must match. The first fault is logged with where it was seen and the last calls.
        std::atomic<bool> g_plantCheck{false};
        std::atomic<uint32_t> g_plantCheckRuns{0}, g_plantCheckFails{0}, g_plantRelBad{0};
        struct PlantOp
        {
            uint64_t frame;
            const char *where;
            uint32_t a, b;
        };
        PlantOp g_plantOps[64];
        uint32_t g_plantOpN = 0;
        void plantOp(const char *where, uint32_t a, uint32_t b)
        {
            g_plantOps[g_plantOpN++ & 63u] = {gtasa::drawdist::frameCount(), where, a, b};
        }
        int plantNodeIndex(uint32_t p)
        {
            if (p >= kPlantPoolBase && p < kPlantPoolBase + kPlantPoolCount * kPlantTriSize && (p - kPlantPoolBase) % kPlantTriSize == 0)
                return static_cast<int>((p - kPlantPoolBase) / kPlantTriSize);
            if (p >= kExtraBase && p < kExtraBase + kExtraMax * kPlantTriSize && (p - kExtraBase) % kPlantTriSize == 0)
                return static_cast<int>(kPlantPoolCount + (p - kExtraBase) / kPlantTriSize);
            return -1;
        }
        // the render list a location triangle belongs in, as 0x48B520 computes it (-1: the plant table has no entry: it reads address 0)
        int plantListOf(uint32_t p)
        {
            const uint8_t fl = g_ram[p + 0x48], surf = g_ram[p + 0x46];
            if ((fl & 2u) && !(fl & 1u))
                return 3;
            const uint32_t e = surf < kPlantSurfCount ? (rd32(kPlantSurfTab + 4u * surf) & 0x1FFFFFFFu) : 0u;
            uint16_t idx = 0;
            std::memcpy(&idx, g_ram + e, 2);
            return e ? static_cast<int>(idx) : -1 - static_cast<int>(idx);
        }
        // which list holds p: 0..3, 4 = free, -1 = none (walks all, capped)
        int plantWhere(uint32_t p)
        {
            for (int li = 0; li < 5; ++li)
            {
                uint32_t q = rd32(li < 4 ? kPlantListHeads + 4u * li : kPlantFreeHead) & 0x1FFFFFFFu;
                for (int n = 0; q && n < 2048; ++n, q = rd32(q + 0x4C) & 0x1FFFFFFFu)
                    if (q == p)
                        return li;
            }
            return -1;
        }
        std::string plantListsFault()
        {
            static uint8_t seen[kPlantPoolCount + kExtraMax];
            std::memset(seen, 0, sizeof(seen));
            char b[256];
            for (int li = 0; li < 5; ++li)
            {
                uint32_t prev = 0, p = rd32(li < 4 ? kPlantListHeads + 4u * li : kPlantFreeHead) & 0x1FFFFFFFu;
                for (int n = 0; p; ++n, prev = p, p = rd32(p + 0x4C) & 0x1FFFFFFFu)
                {
                    const int i = plantNodeIndex(p);
                    if (i < 0)
                        return std::snprintf(b, sizeof(b), "list %d: node %08x (#%d, after %08x) is not a pool record", li, p, n, prev), b;
                    if (seen[i])
                        return std::snprintf(b, sizeof(b), "list %d: node %08x (#%d, after %08x) seen before in list %d (cycle / two lists); surf %02x flags %02x", li, p, n, prev, seen[i] - 1, g_ram[p + 0x46], g_ram[p + 0x48]), b;
                    seen[i] = static_cast<uint8_t>(li + 1);
                    if ((rd32(p + 0x50) & 0x1FFFFFFFu) != prev)
                        return std::snprintf(b, sizeof(b), "list %d: node %08x (#%d) previous %08x, walked from %08x", li, p, n, rd32(p + 0x50), prev), b;
                    if (li < 4 && plantListOf(p) != li)
                        return std::snprintf(b, sizeof(b), "list %d: node %08x (#%d) belongs in list %d (surf %02x flags %02x)", li, p, n, plantListOf(p), g_ram[p + 0x46], g_ram[p + 0x48]), b;
                }
            }
            return {};
        }
        void plantCheck(const char *where, uint32_t a)
        {
            if (!g_plantCheck.load(std::memory_order_relaxed))
                return;
            g_plantCheckRuns.fetch_add(1, std::memory_order_relaxed);
            plantOp(where, a, 0);
            const std::string f = plantListsFault();
            if (f.empty() || g_plantCheckFails.fetch_add(1) >= 3)
                return;
            std::fprintf(stderr, "[sa-plants] LIST FAULT at %s %08x (frame %llu, k %.2f): %s; last calls:", where, a,
                         static_cast<unsigned long long>(gtasa::drawdist::frameCount()), g_plantK.load(), f.c_str());
            for (uint32_t i = g_plantOpN > 64 ? g_plantOpN - 64 : 0; i < g_plantOpN; ++i)
            {
                const PlantOp &o = g_plantOps[i & 63u];
                std::fprintf(stderr, " %llu:%s:%08x:%08x", static_cast<unsigned long long>(o.frame), o.where, o.a, o.b);
            }
            std::fprintf(stderr, "\n");
        }
        PS2Runtime::RecompiledFunction g_origPlantRelease = nullptr, g_origPlantRender = nullptr;
        // 0x48B520 (one location triangle back to the free list): checked against the list it is unlinked from
        PS2_GUEST_CC void plantReleaseHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_plantCheck.load(std::memory_order_relaxed))
            {
                const uint32_t p = GPR_U32(ctx, 4) & 0x1FFFFFFFu, ra = GPR_U32(ctx, 31);
                plantOp("rel", p, ra);
                const int want = plantNodeIndex(p) >= 0 ? plantListOf(p) : -9, at = plantWhere(p);
                if (want != at && g_plantRelBad.fetch_add(1) < 20)
                    std::fprintf(stderr, "[sa-plants] RELEASE of %08x from ra %08x: unlinked from list %d, it is in %d (4 = free, -1 none); surf %02x flags %02x prev %08x next %08x\n",
                                 p, ra, want, at, plantNodeIndex(p) >= 0 ? g_ram[p + 0x46] : 0, plantNodeIndex(p) >= 0 ? g_ram[p + 0x48] : 0, rd32(p + 0x50), rd32(p + 0x4C));
            }
            g_origPlantRelease(rdram, ctx, runtime);
        }
        // ---- Plant list guard (SA_PLANT_GUARD=0: off; TOPCAM 2026-11-29) ---------------------------------------------------
        // The 11-29 freeze (crash-20261129-184018: no frame for 8 s, pc 0x4894D0 = the render's walk of these lists by +0x4C,
        // re-dispatched at the loop head by the EE checkpoints) is a render list that never ends: a cycle. Before the render
        // walks them, the lists are checked (plantListsFault); on a fault they are rebuilt from who owns each record: a record
        // a cached entity's triangle array points at is in use and goes to the list 0x48B520 would unlink it from, every other
        // record of the pool goes to the free list (+0x46 = 0xFF, counts 0). A second array slot pointing at the same record,
        // or one whose list is not 0 - 3, is cleared. One walk of at most 1024 records a frame.
        std::atomic<bool> g_plantGuard{true};
        std::atomic<uint32_t> g_plantGuardFixes{0};
        void plantRebuildLists(const char *why)
        {
            constexpr uint32_t kAll = kPlantPoolCount + kExtraMax;
            static uint8_t state[kAll]; // 0 unknown, 1 seen in a list, 2 owned (in use)
            std::memset(state, 0, sizeof(state));
            for (int li = 0; li < 5; ++li)
            {
                uint32_t p = rd32(li < 4 ? kPlantListHeads + 4u * li : kPlantFreeHead) & 0x1FFFFFFFu;
                for (int n = 0; p && n < 2048; ++n, p = rd32(p + 0x4C) & 0x1FFFFFFFu)
                {
                    const int i = plantNodeIndex(p);
                    if (i < 0)
                        break;
                    state[i] = 1;
                }
            }
            for (uint32_t i = 0; i < kPlantPoolCount; ++i)
                state[i] = std::max<uint8_t>(state[i], 1); // the static pool is always the manager's
            uint32_t cleared = 0;
            uint32_t e = rd32(kPlantEntCache) & 0x1FFFFFFFu;
            for (int g = 0; e && g < 4000; ++g, e = rd32(e + 0x0C) & 0x1FFFFFFFu)
            {
                const uint32_t arr = rd32(e + 4) & 0x1FFFFFFFu;
                uint16_t cnt = 0;
                std::memcpy(&cnt, g_ram + e + 8, 2);
                for (uint32_t t = 0; arr && t < cnt && arr + 4u * t + 4u <= PS2_RAM_SIZE; ++t)
                {
                    const uint32_t r = rd32(arr + 4u * t) & 0x1FFFFFFFu;
                    if (!r)
                        continue;
                    const int i = plantNodeIndex(r);
                    const int li = i >= 0 ? plantListOf(r) : -1;
                    if (i < 0 || state[i] == 2 || li < 0 || li > 3)
                    {
                        wr32(arr + 4u * t, 0); // not a record, owned twice, or no list: the slot forgets it
                        ++cleared;
                        continue;
                    }
                    state[i] = 2;
                }
            }
            uint32_t heads[5] = {0, 0, 0, 0, 0}, counts[5] = {0, 0, 0, 0, 0};
            for (uint32_t i = kAll; i-- > 0;)
            {
                if (!state[i])
                    continue;
                const uint32_t p = i < kPlantPoolCount ? kPlantPoolBase + i * kPlantTriSize : kExtraBase + (i - kPlantPoolCount) * kPlantTriSize;
                int li = 4;
                if (state[i] == 2)
                    li = plantListOf(p);
                else
                {
                    g_ram[p + 0x40] = g_ram[p + 0x41] = g_ram[p + 0x42] = g_ram[p + 0x43] = g_ram[p + 0x44] = g_ram[p + 0x45] = 0;
                    g_ram[p + 0x46] = 0xFF;
                    g_ram[p + 0x48] = 0; // no plants, no objects (0x48B520 leaves it so)
                }
                wr32(p + 0x4C, heads[li]);
                wr32(p + 0x50, 0);
                if (heads[li])
                    wr32(heads[li] + 0x50, p);
                heads[li] = p;
                ++counts[li];
            }
            for (int li = 0; li < 4; ++li)
                wr32(kPlantListHeads + 4u * li, heads[li]);
            wr32(kPlantFreeHead, heads[4]);
            if (g_plantGuardFixes.fetch_add(1) < 10)
                std::fprintf(stderr, "[sa-plants] guard: lists rebuilt (%s): in use %u,%u,%u,%u, free %u, array slots cleared %u (SA_PLANT_GUARD=0: off)\n",
                             why, counts[0], counts[1], counts[2], counts[3], counts[4], cleared);
        }
        PS2_GUEST_CC void plantRenderHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            plantCheck("render", 0);
            if (!g_grassShown.load(std::memory_order_relaxed)) // the lists are only read by the drawing, the manager goes on as usual
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            if (g_plantGuard.load(std::memory_order_relaxed))
            {
                const std::string f = plantListsFault();
                if (!f.empty())
                    plantRebuildLists(f.c_str());
            }
            if (rdf(kGrassKScratch) > 0.0f || g_popOn.load(std::memory_order_relaxed))
                grassSeen();
            g_lots.clear();
            g_lotAt = 0;
            g_origPlantRender(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void plantUpdateHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            plantCheck("update-in", 0);
            if (plantFactor() > 1.001f)
                plantGrowPool(kExtraMax);
            const int freeN = plantFreeCount();
            g_plantFree.store(freeN, std::memory_order_relaxed);
            bool roomy = g_plantRoomy.load(std::memory_order_relaxed);
            roomy = roomy ? freeN >= kReserveLow : freeN >= kReserveHigh;
            g_plantRoomy.store(roomy, std::memory_order_relaxed);
            float k = roomy ? plantFactor() : 1.0f;
            const bool fade = grassFadeNow() && plantFactor() > 1.001f;
            static float cap = kPlantMaxK; // what the pool has room for
            if (fade)
            {
                if (freeN < kReserveLow)
                    cap = std::max(1.0f, std::min(cap, g_plantK.load(std::memory_order_relaxed)) * 0.98f);
                else if (freeN > 2 * kReserveHigh)
                    cap = std::min(kPlantMaxK, cap + 0.004f);
                k = std::min(plantFactor(), cap);
            }
            if (!g_plantsEnvOff)
            {
                const float end = fade ? k * kGrassEnd : kGameGrassEnd, full = fade ? k * kGrassFull : kGameGrassFull;
                wrf(kPlantFar2, end * end);
                wrf(kPlantClose2, full * full);
                wrf(kGrassKScratch, fade ? k : 0.0f);
            }
            g_plantK.store(k, std::memory_order_relaxed);
            g_origPlantUpdate(rdram, ctx, runtime);
            plantCheck("update-out", 0);
        }

        PS2_GUEST_CC void plantSphereHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_plantSphereCalls.fetch_add(1, std::memory_order_relaxed);
            if (GPR_U32(ctx, 31) == kSphereRetAddr && ctx->f[12] == kPlantSphereR)
            {
                g_plantSphere.fetch_add(1, std::memory_order_relaxed);
                const float k = g_plantK.load(std::memory_order_relaxed);
                if (k > 1.001f)
                    ctx->f[12] = kPlantSphereR * k;
            }
            g_origSphere(rdram, ctx, runtime);
        }



        // One call of an original that a hook makes more than once: a recompiled function takes its start from ctx->pc, and a
        // call that a checkpoint cut short (g_checkpointUnwind, pc inside the body) must be left to the scheduler (false)
        bool callOriginal(PS2Runtime::RecompiledFunction fn, uint32_t entry, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            ctx->pc = entry;
            fn(rdram, ctx, runtime);
            if (g_checkpointUnwind || (ctx->pc != entry && ctx->pc != ra))
                return false;
            return true;
        }

        // collision triangles (their address) the game was asked to add and did not: they grow nothing. Game thread only
        struct Refused
        {
            uint32_t tri, frame;
        };
        constexpr uint32_t kRefused = 16384u, kRefusedFrames = 1200u;
        Refused g_refused[kRefused];

        // 0x48A7D0 for k > 1 (see the comment above): (list, camera, slice, first triangle, last triangle)
        PS2_GUEST_CC void plantAddHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float k = g_plantK.load(std::memory_order_relaxed);
            if (k <= 1.001f)
                return g_origPlantAdd(rdram, ctx, runtime);
            g_plantAddCalls.fetch_add(1, std::memory_order_relaxed);
            const uint32_t a0 = GPR_U32(ctx, 4), a1 = GPR_U32(ctx, 5) & 0x1FFFFFFFu, a2 = GPR_U32(ctx, 6), ra = GPR_U32(ctx, 31);
            const int32_t first = static_cast<int32_t>(GPR_U32(ctx, 7)), last = static_cast<int32_t>(GPR_U32(ctx, 8));
            const uint32_t ent = rd32(a0) & 0x1FFFFFFFu, arr = rd32((a0 & 0x1FFFFFFFu) + 4u) & 0x1FFFFFFFu;
            const int16_t id = ent && (((rd32(ent + 0x34) >> 16) & 7u) != 2u) ? static_cast<int16_t>(rd32(ent + 0x20) >> 16) : int16_t(-1); // 0x232B50: other entity types (peds) have their own lookup
            uint32_t cm = 0; // 0x232B50 returns modelinfo->0x14, the collision's holder
            const uint32_t col = modelCol(id, cm);
            const uint32_t mat = ent ? (rd32(ent + 0x14) & 0x1FFFFFFFu) : 0u;
            const uint32_t verts = col ? (rd32(col + 0x14) & 0x1FFFFFFFu) : 0u, tris = col ? (rd32(col + 0x18) & 0x1FFFFFFFu) : 0u;
            if (!arr || !col || !mat || !verts || !tris || mat + 0x40 > PS2_RAM_SIZE)
            {
                g_plantFallback.fetch_add(1, std::memory_order_relaxed);
                return g_origPlantAdd(rdram, ctx, runtime); // the game's own handling when something is missing
            }
            const bool warm = rdf(kPlantAddR2) <= 0.0f; // the manager's warm-up passes (the float is 0): everything inside 80
            const float cx = rdf(a1), cy = rdf(a1 + 4);
            float m[4][3];
            sa_entgeom::matrixRows(g_ram, mat, m);
            const float rin = kPlantAddR * k, rout = kPlantStaleR * k;
            const bool anywhere = grassFadeNow();
            const uint32_t now = static_cast<uint32_t>(gtasa::drawdist::frameCount());
            for (int32_t t = first; t <= last; ++t)
            {
                if ((static_cast<uint32_t>(t) & 7u) != (a2 & 7u))
                    continue;
                if (rd32(arr + 4u * static_cast<uint32_t>(t)))
                    continue; // already has a location triangle
                const uint32_t tp = tris + 8u * static_cast<uint32_t>(t);
                if (tp + 8 > PS2_RAM_SIZE)
                    continue;
                Refused &no = g_refused[(tp >> 3) % kRefused];
                if (anywhere && no.tri == tp && now - no.frame < kRefusedFrames)
                    continue; // asked not long ago: it grows nothing
                g_plantTested.fetch_add(1, std::memory_order_relaxed);
                float w[3][2];
                for (int v = 0; v < 3; ++v)
                {
                    uint32_t vi = 0;
                    std::memcpy(&vi, g_ram + tp + 2u * static_cast<uint32_t>(v), 2);
                    const uint32_t va = verts + 6u * (vi & 0xFFFFu);
                    int16_t q[3];
                    if (va + 6 > PS2_RAM_SIZE)
                        return g_origPlantAdd(rdram, ctx, runtime);
                    std::memcpy(q, g_ram + va, 6);
                    const float x = q[0] * (1.0f / 128.0f), y = q[1] * (1.0f / 128.0f), z = q[2] * (1.0f / 128.0f);
                    w[v][0] = x * m[0][0] + y * m[1][0] + z * m[2][0] + m[3][0];
                    w[v][1] = x * m[0][1] + y * m[1][1] + z * m[2][1] + m[3][1];
                }
                const float gx = (w[0][0] + w[1][0] + w[2][0]) / 3.0f, gy = (w[0][1] + w[1][1] + w[2][1]) / 3.0f;
                const float sx[7] = {w[0][0], w[1][0], w[2][0], 0.5f * (w[0][0] + w[1][0]), 0.5f * (w[1][0] + w[2][0]),
                                     0.5f * (w[2][0] + w[0][0]), gx};
                const float sy[7] = {w[0][1], w[1][1], w[2][1], 0.5f * (w[0][1] + w[1][1]), 0.5f * (w[1][1] + w[2][1]),
                                     0.5f * (w[2][1] + w[0][1]), gy};
                bool hit = false, late = anywhere && !warm;
                for (int i = 0; i < 7 && (!hit || late); ++i)
                {
                    const float d = std::hypot(cx - sx[i], cy - sy[i]);
                    hit = hit || (warm || anywhere ? d < rout : (d > rin && d < rout));
                    late = late && d < rin;
                }
                if (!hit)
                    continue;
                g_plantHits.fetch_add(1, std::memory_order_relaxed);
                // the game's own add for this triangle, the camera moved so that the centroid is 72 away (inside its ring 65 - 80)
                float ux = cx - gx, uy = cy - gy;
                const float ul = std::hypot(ux, uy);
                if (ul > 1e-3f)
                {
                    ux /= ul;
                    uy /= ul;
                }
                else
                {
                    ux = 1.0f;
                    uy = 0.0f;
                }
                wrf(kPlantScratch, gx + ux * 72.0f);
                wrf(kPlantScratch + 4, gy + uy * 72.0f);
                SET_GPR_U32(ctx, 4, a0);
                SET_GPR_U32(ctx, 5, kPlantScratch);
                SET_GPR_U32(ctx, 6, a2);
                SET_GPR_U32(ctx, 7, static_cast<uint32_t>(t));
                SET_GPR_U32(ctx, 8, static_cast<uint32_t>(t));
                const bool room = rd32(kPlantFreeHead) != 0u;
                if (!callOriginal(g_origPlantAdd, kFnPlantAdd, rdram, ctx, runtime))
                    return; // cut short by a checkpoint: the scheduler resumes the call
                plantCheck("add", static_cast<uint32_t>(t));
                if (const uint32_t made = rd32(arr + 4u * static_cast<uint32_t>(t)) & 0x1FFFFFFFu; made)
                {
                    g_plantAdds.fetch_add(1, std::memory_order_relaxed);
                    if (late)
                    {
                        g_lateAdds.fetch_add(1, std::memory_order_relaxed);
                        if (g_ram[made + 0x48] & 4u) // it made small objects too (0x5116D0)
                            g_lateObjects.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                else if (room)
                    no = {tp, now};
            }
            SET_GPR_U32(ctx, 31, ra);
            ctx->pc = ra;
        }

        PS2_GUEST_CC void plantStaleHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float k = g_plantK.load(std::memory_order_relaxed);
            g_plantStaleCalls.fetch_add(1, std::memory_order_relaxed);
            if (k <= 1.001f)
                return g_origPlantStale(rdram, ctx, runtime);
            const uint32_t a0 = GPR_U32(ctx, 4), a1 = GPR_U32(ctx, 5) & 0x1FFFFFFFu, a2 = GPR_U32(ctx, 6), ra = GPR_U32(ctx, 31);
            const int32_t first = static_cast<int32_t>(GPR_U32(ctx, 7)), last = static_cast<int32_t>(GPR_U32(ctx, 8));
            const uint32_t arr = rd32((a0 & 0x1FFFFFFFu) + 4u) & 0x1FFFFFFFu;
            const float cx = rdf(a1), cy = rdf(a1 + 4);
            const float lim = kPlantStaleR * k, lim2 = lim * lim;
            for (int32_t i = first; i <= last; ++i)
            {
                const uint32_t tri = arr ? (rd32(arr + 4u * static_cast<uint32_t>(i)) & 0x1FFFFFFFu) : 0u;
                bool keep = false;
                float vx = 0, vy = 0;
                if (tri && tri + 0x2C <= PS2_RAM_SIZE)
                {
                    static constexpr uint32_t off[4] = {0x00, 0x0C, 0x18, 0x24}; // 3 vertices and the centre (x at +0, y at +4)
                    for (uint32_t o : off)
                    {
                        const float dx = cx - rdf(tri + o), dy = cy - rdf(tri + o + 4);
                        if (dx * dx + dy * dy < lim2)
                        {
                            keep = true;
                            break;
                        }
                    }
                    vx = rdf(tri);
                    vy = rdf(tri + 4);
                }
                // the game's own test for this triangle, with the camera on its first vertex when it is still inside 80 k
                wrf(kPlantScratch, keep ? vx : cx);
                wrf(kPlantScratch + 4, keep ? vy : cy);
                if (keep)
                    g_plantProtected.fetch_add(1, std::memory_order_relaxed);
                SET_GPR_U32(ctx, 4, a0);
                SET_GPR_U32(ctx, 5, kPlantScratch);
                SET_GPR_U32(ctx, 6, a2);
                SET_GPR_U32(ctx, 7, static_cast<uint32_t>(i));
                SET_GPR_U32(ctx, 8, static_cast<uint32_t>(i));
                if (!callOriginal(g_origPlantStale, kFnPlantStale, rdram, ctx, runtime))
                    return;
                plantCheck("stale", static_cast<uint32_t>(i));
            }
            SET_GPR_U32(ctx, 31, ra);
            ctx->pc = ra;
        }

        // hookcut: the entity's own functions make or end its model instance (0x18, 0x1C of its table); a texture that ends with it reaches the
        // flush, which runs the handlers it waits for in place (waitInHook, sa_timing.cpp). Cut, the camera would be put back too early.
        core::hook::WholeSite g_setupSite{"entity in view"};
        PS2_GUEST_CC void setupHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ent = GPR_U32(ctx, 4) & 0x1FFFFFFFu, distPtr = GPR_U32(ctx, 5);
            const int16_t id = ent ? static_cast<int16_t>(rd32(ent + 0x20) >> 16) : int16_t(-1);
            float saved[3];
            bool scaled = false;
            float lodMult = 0.0f;
            float m = 0.0f;
            if (g_on.load(std::memory_order_relaxed) && ent)
            {
                lodMult = rdf(kLodDistMult);
                m = reachFactor(ent, id, lodMult);
                float p[3];
                if (m > 0.0f && std::fabs(m - 1.0f) > 1e-3f && lodMult > 0.0f && entityPos(ent, p))
                {
                    for (int i = 0; i < 3; ++i)
                        saved[i] = rdf(kCameraPos + 4u * i);
                    const float dx = saved[0] - p[0], dy = saved[1] - p[1], dz = saved[2] - p[2];
                    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                    // beyond the far clip (x m: the scan only reaches that far) the game would cull it anyway
                    if (d < rdf(kFarClip) + 100.0f)
                    {
                        const float k = 1.0f / m; // the object at D / m from the camera
                        for (int i = 0; i < 3; ++i)
                            wrf(kCameraPos + 4u * i, p[i] + (saved[i] - p[i]) * k);
                        wrf(kLodDistMult, 1.0f);
                        scaled = true;
                        if (id >= kFoliageFirst && id <= kFoliageLast)
                            g_lastM.store(m, std::memory_order_relaxed);
                        else
                            g_detailScaled.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
            g_setupScale = scaled && g_fadeOn.load(std::memory_order_relaxed) ? m : 0.0f;
            const bool whole = core::hook::callWhole(g_setupSite, g_origSetup, rdram, ctx, runtime);
            g_setupScale = 0.0f;
            if (scaled)
            {
                for (int i = 0; i < 3; ++i)
                    wrf(kCameraPos + 4u * i, saved[i]);
                wrf(kLodDistMult, lodMult);
                g_scaled.fetch_add(1, std::memory_order_relaxed);
                // *distPtr is D / m now: the callers and the sorted lists get the real distance back
                const float dk = rdf(distPtr);
                if (dk > 0.0f && m > 0.0f)
                    wrf(distPtr, dk * m);
            }
            if (!whole)
                return;
            if (g_watch && ent)
                watchSetup(ent, GPR_U32(ctx, 2), rdf(distPtr));
            if (const uint64_t te = g_trackEnd.load(std::memory_order_relaxed); te)
            {
                const uint64_t fr = gtasa::drawdist::frameCount();
                std::lock_guard<std::mutex> lk(g_mutex);
                if (fr > te)
                {
                    if (FILE *f = std::fopen(g_trackFile.c_str(), "w"))
                    {
                        for (const Tr &t : g_track)
                            std::fprintf(f, "%u %08x %d %u %.2f\n", t.frame, t.entity, t.id, t.ret, t.dist);
                        std::fclose(f);
                    }
                    g_trackRows = g_track.size();
                    g_track.clear();
                    g_trackEnd.store(0);
                }
                else
                    g_track.push_back({static_cast<uint32_t>(fr), ent, id,
                                       static_cast<uint8_t>(GPR_U32(ctx, 2) | (g_inFarScan ? 0x80u : 0u)), rdf(distPtr)});
            }
        }

        // ---- Far scan (FOLIAGE_REPORT 2026-11-29) ---------------------------------------------------------------------------
        // Why the trees still stopped at 300 - 410 units with the wrapper above: CRenderer::ScanWorld (0x270A00) hands
        // ScanSectorList_Sub (0x2725E0) only the world sectors (50 units) inside the view frustum cut at 300 units (lui 0x4396 at
        // 0x270C48: the far corners x 300 / far plane); only the LOD sectors (200 units) are scanned up to the far clip. An entity
        // that is not a LOD is never even tested beyond 300 units plus the sectors the cut touches. On the PS2 that matches the 300
        // remap of SetupEntityVisibility (nothing that is not a LOD is drawn beyond 300 anyway); with the wrapper the vegetation
        // could reach dd x M, but the scan never offered it.
        // What this does: after the game's ScanWorld, the world sectors from 300 to R = min(300 x M, far clip) inside the view's
        // horizontal wedge are walked here, their building and dummy lists only (peds, vehicles and objects of the repeat sectors
        // keep the game's scan and offscreen flags). Every entity with a foliage model that the game did not scan this frame gets
        // the scan code and the treatment of ScanSectorList_Sub for a far sector: SetupEntityVisibility (the wrapper, so scaled);
        // visible -> AddEntityToRenderList; stream me -> CStreaming::RequestModel(id, 0) when the entity is on screen and the game's
        // request gates are open. The transparent list keeps kAlphaReserve entries free for what is added after the scan (the LOD
        // lists), and at most kFarMax entities are added a frame. SA_FOLIAGE_SCAN=0 / `foliage scan off`: the game's 300 scan only.
        constexpr float kSectorSize = 50.0f, kSectorHalfDiag = 35.36f, kGameScan = 300.0f;
        constexpr int kSectorsPerSide = 120;
        constexpr uint32_t kFarDistScratch = kPlantScratch + 0x20u; // the out distance of the calls (guest RAM nothing uses)
        constexpr int kAlphaReserve = 150, kFarMax = 1200;
        std::atomic<bool> g_scanOn{true};
        bool g_scanEnvOff = false; // SA_FOLIAGE_SCAN=0
        PS2Runtime::RecompiledFunction g_origScanWorld = nullptr, g_origAddToList = nullptr, g_origRequest = nullptr, g_origOnScreen = nullptr;
        std::atomic<uint32_t> g_farFrames{0}, g_farSectors{0}, g_farTested{0}, g_farVisible{0}, g_farRequests{0}, g_farCut{0}, g_farAlphaStop{0};
        std::atomic<float> g_farR{0.0f};
        std::atomic<int> g_farLastVisible{0}, g_farMaxVisible{0}, g_farLastTested{0};
        std::atomic<uint64_t> g_farNs{0}, g_farMaxNs{0};
        std::atomic<uint32_t> g_farScanCut{0}; // frames whose ScanWorld was cut short (no far pass then)
        std::atomic<uint64_t> g_scanWorldNs{0}, g_scanWorldMaxNs{0}; // host time of the game's scans run with checkpoints deferred
        std::atomic<uint32_t> g_scanWorldCalls{0};
        // [sa] TREEFLICK diagnostics of scanworld_cut: cuts while the far pass was wanted, cuts with the unwind flag set, last pc / ra
        std::atomic<uint32_t> g_cutWanted{0}, g_cutUnwind{0}, g_cutLastPc{0}, g_cutLastRa{0};
        // [sa] TREEFLICK: the far trees still blinked out for one frame while the camera moved (lod / view 200, ~3% of the frames
        // with defer on): the game's scan came back with pc inside CStreaming::RequestModel (0x2C169C), not cut by a checkpoint.
        // RequestModel calls itself for a model's TXD; that inner call is generated as a goto, so its `jr $ra` leaves the C
        // function at the outer call's return address and the scheduler finished the scan from its own loop, past this hook: no
        // far pass that frame (and the far pass's own RequestModel calls ended the pass the same way). Now the hook runs the call
        // on to its return address itself (core::hook::finishGuestCall, still with checkpoints deferred). SA_FOLIAGE_FINISH=0 /
        // `foliage scan finish off`: the old stop. Counters: finish= (calls finished here) finish_fail= (left to the scheduler).
        std::atomic<bool> g_farFinish{true};
        std::atomic<uint32_t> g_finishOk{0}, g_finishFail{0};
        bool finishCall(uint32_t ra, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_checkpointUnwind || ctx->pc == ra || !g_farFinish.load(std::memory_order_relaxed))
                return !g_checkpointUnwind && ctx->pc == ra;
            const bool ok = core::hook::finishGuestCall(ra, rdram, ctx, runtime);
            (ok ? g_finishOk : g_finishFail).fetch_add(1, std::memory_order_relaxed);
            return ok;
        }
        // [sa] WHEELFLICKER: the far pass runs with EE checkpoints deferred (core::hook::CheckpointDefer), so a guest call it makes
        // is never cut short. Before, a checkpoint inside one of its calls ended the pass for that frame: every tree it had not
        // reached yet was missing from that one frame (the far trees blinking). SA_FOLIAGE_DEFER=0: the old cut-and-stop.
        std::atomic<bool> g_farDefer{true};
        // `foliage scan log FILE FRAMES`: per far pass of the next FRAMES frames one line: frame, cut, stop, tested, added,
        // stream requests, us, then the entities it added (written when the frames are done)
        struct FarLogFrame
        {
            uint64_t frame = 0;
            uint8_t cut = 0, stop = 0;
            int tested = 0, added = 0, requests = 0;
            uint32_t us = 0;
            std::vector<uint32_t> ents;
        };
        std::mutex g_farLogMutex;
        std::atomic<uint64_t> g_farLogEnd{0}; // 0: not logging
        std::string g_farLogFile;
        std::vector<FarLogFrame> g_farLog;
        FarLogFrame g_farLogCur; // the pass being run (EE thread)
        bool g_farLogging = false;

        // the end of one far pass: its line in the log; the file once the frames are done (EE thread)
        void farLogFinish()
        {
            if (!g_farLogging)
                return;
            g_farLogging = false;
            std::lock_guard<std::mutex> lk(g_farLogMutex);
            g_farLog.push_back(std::move(g_farLogCur));
            g_farLogCur = FarLogFrame{};
            if (gtasa::drawdist::frameCount() < g_farLogEnd.load(std::memory_order_relaxed))
                return;
            if (FILE *f = std::fopen(g_farLogFile.c_str(), "w"))
            {
                for (const FarLogFrame &l : g_farLog)
                {
                    std::fprintf(f, "%llu %u %u %d %d %d %u", static_cast<unsigned long long>(l.frame), l.cut, l.stop, l.tested,
                                 l.added, l.requests, l.us);
                    for (uint32_t e : l.ents)
                        std::fprintf(f, " %x", e);
                    std::fprintf(f, "\n");
                }
                std::fclose(f);
            }
            g_farLog.clear();
            g_farLogEnd.store(0);
        }
        struct FarLogScope // farLogFinish on every way out of the pass
        {
            ~FarLogScope() { farLogFinish(); }
        };

        // the entity flag byte +0x1E (bit 1: offscreen), through this file's RAM pointer
        void setOffscreen(uint32_t ent, bool on)
        {
            const uint32_t a = ent + 0x1Eu;
            const uint8_t v = sa_guest::load<uint8_t>(g_ram, a, sa_guest::inSpan(a, 1));
            sa_guest::store(g_ram, a, sa_guest::inSpan(a, 1), static_cast<uint8_t>(on ? (v | 2u) : (v & ~2u)));
        }

        // entries in the sorted transparent list (used links from the head +0x10 to the tail, as drawdist counts them)
        int alphaUsed()
        {
            int n = 0;
            uint32_t l = rd32(kAlphaEntityList + 0x10u) & 0x1FFFFFFFu;
            while (l && l != kAlphaEntityList + 0x14u && n < 100000)
            {
                ++n;
                l = rd32(l + 0x10u) & 0x1FFFFFFFu;
            }
            return n;
        }

        // one call of a guest function from the far scan; it returns to `ra` (ScanWorld's own return address). false: an EE
        // checkpoint cut it short; the hook must return at once and let the scheduler resume it (it then returns to `ra`)
        bool farCall(PS2Runtime::RecompiledFunction fn, uint32_t entry, uint32_t ra, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            SET_GPR_U32(ctx, 31, ra);
            ctx->pc = entry;
            fn(rdram, ctx, runtime);
            if (!finishCall(ra, rdram, ctx, runtime)) // [sa] TREEFLICK: a self-call's early return finished here
            {
                g_farCut.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            return true;
        }

        // the far pass reaches 300 x this: the trees' factor, or the buildings' when that is larger
        float farFactor()
        {
            const float lodMult = rdf(kLodDistMult);
            const float trees = lodMult * (static_cast<float>(g_pct.load(std::memory_order_relaxed)) / 100.0f);
            return detailOn() ? std::max(trees, lodMult) : trees;
        }

        void farPass(uint32_t ra, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

        // ScanWorld scans the world sectors first and the LOD sectors (ScanBigBuildingList) after them. A low-detail model with one
        // near version is left out when that version was drawn earlier in the same scan (counter +0x35), so a far pass after
        // ScanWorld would come one frame late: both versions for a frame, then none for a frame. The pass runs before the first LOD
        // sector instead. Only with checkpoints deferred (a pass that is cut here could not be resumed); else after ScanWorld.
        bool g_farPending = false; // game thread
        PS2Runtime::RecompiledFunction g_origBigList = nullptr;
        PS2_GUEST_CC void bigListHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_farPending)
            {
                g_farPending = false;
                const uint32_t a0 = GPR_U32(ctx, 4), a1 = GPR_U32(ctx, 5), ra = GPR_U32(ctx, 31), pc = ctx->pc;
                farPass(ra, rdram, ctx, runtime);
                SET_GPR_S32(ctx, 4, static_cast<int32_t>(a0));
                SET_GPR_S32(ctx, 5, static_cast<int32_t>(a1));
                SET_GPR_U32(ctx, 31, ra);
                ctx->pc = pc;
                g_farEarly.fetch_add(1, std::memory_order_relaxed);
            }
            g_origBigList(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void scanWorldHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            const bool farWanted = g_on.load(std::memory_order_relaxed) && g_scanOn.load(std::memory_order_relaxed) && farFactor() > 1.001f;
            const bool early = farWanted && g_origBigList && detailOn() && g_farDefer.load(std::memory_order_relaxed);
            g_farPending = early;
            {
                // [sa] WHEELFLICKER: a checkpoint inside the game's own scan sends it back to the scheduler, which resumes it and
                // returns past this hook: no far pass at all that frame (measured: ~1% of the frames, 25x the cuts inside the pass).
                // So while the far pass is wanted the game's scan runs with checkpoints deferred too (pure CPU, no wait inside;
                // host time per scan in `foliage scan` scanworld_us / max). SA_FOLIAGE_DEFER=0: as before.
                const bool deferScan = farWanted && g_farDefer.load(std::memory_order_relaxed);
                core::hook::CheckpointDefer defer(deferScan ? &runtime->eeScheduler() : nullptr);
                const auto s0 = std::chrono::steady_clock::now();
                g_origScanWorld(rdram, ctx, runtime);
                if (farWanted) // [sa] TREEFLICK: back early from a self-call inside RequestModel: run on to `ra` here
                    finishCall(ra, rdram, ctx, runtime);
                if (deferScan)
                {
                    const uint64_t ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - s0).count());
                    g_scanWorldNs.fetch_add(ns, std::memory_order_relaxed);
                    g_scanWorldCalls.fetch_add(1, std::memory_order_relaxed);
                    if (ns > g_scanWorldMaxNs.load(std::memory_order_relaxed))
                        g_scanWorldMaxNs.store(ns, std::memory_order_relaxed);
                }
            }
            if (g_checkpointUnwind || ctx->pc != ra)
            {
                // the game's scan itself cut short: the scheduler resumes it and it returns past this hook, no far pass this frame
                g_farScanCut.fetch_add(1, std::memory_order_relaxed);
                // [sa] TREEFLICK: why (the flag unwind or another pc), and whether it happened with checkpoints deferred
                if (farWanted)
                    g_cutWanted.fetch_add(1, std::memory_order_relaxed);
                if (g_checkpointUnwind)
                    g_cutUnwind.fetch_add(1, std::memory_order_relaxed);
                g_cutLastPc.store(ctx->pc, std::memory_order_relaxed);
                g_cutLastRa.store(ra, std::memory_order_relaxed);
                if (farWanted && g_farLogEnd.load(std::memory_order_relaxed) != 0)
                {
                    g_farLogging = true;
                    g_farLogCur.frame = gtasa::drawdist::frameCount();
                    g_farLogCur.cut = 2; // 2: no pass (the game's scan was cut)
                    farLogFinish();
                }
                return;
            }
            if (!farWanted || (early && !g_farPending)) // done before the LOD sectors
                return;
            g_farPending = false;
            farPass(ra, rdram, ctx, runtime);
        }

        void farPass(uint32_t ra, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float m = farFactor();
            const uint32_t cam = gtasa::drawdist::rwCamera() & 0x1FFFFFFFu;
            if (!(m > 1.001f) || !cam || cam + 0x90u > PS2_RAM_SIZE)
                return;
            const float far = rdf(cam + kRwCamFarPlane);
            const float r = std::min((kGameScan + 20.0f) * m, far); // + 20: where the game's fade ends
            g_farR.store(r, std::memory_order_relaxed);
            if (!(r > kGameScan + 10.0f) || !(far > 0.0f))
                return;
            const uint32_t frame = rd32(cam + 4u) & 0x1FFFFFFFu;
            if (!frame || frame + 0x50u > PS2_RAM_SIZE)
                return;
            const auto t0 = std::chrono::steady_clock::now();
            g_farFrames.fetch_add(1, std::memory_order_relaxed);
            // [sa] WHEELFLICKER: no checkpoint inside the pass (SA_FOLIAGE_DEFER=0: the old cut-and-stop)
            core::hook::CheckpointDefer defer(g_farDefer.load(std::memory_order_relaxed) ? &runtime->eeScheduler() : nullptr);
            FarLogScope logScope;
            g_farLogging = g_farLogEnd.load(std::memory_order_relaxed) != 0;
            if (g_farLogging)
                g_farLogCur.frame = gtasa::drawdist::frameCount();
            auto logCut = [&] {
                if (g_farLogging)
                {
                    g_farLogCur.cut = 1;
                    g_farLogCur.us = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
                }
            };
            // the frustum's horizontal wedge: the far corners at ± viewWindow (RwMatrix right +0, up +0x10, at +0x20)
            const uint32_t mx = frame + 0x10u;
            const float vwx = rdf(cam + kRwCamViewWindow), vwy = rdf(cam + kRwCamViewWindow + 4u);
            const float cx = rdf(kCameraPos), cy = rdf(kCameraPos + 4u);
            float fx = rdf(mx + 0x20u), fy = rdf(mx + 0x24u);
            const float fl = std::sqrt(fx * fx + fy * fy);
            bool wedge = fl > 0.05f;
            float cosHalf = -1.0f;
            if (wedge)
            {
                fx /= fl;
                fy /= fl;
                for (int sx = -1; sx <= 1; sx += 2)
                    for (int sy = -1; sy <= 1; sy += 2)
                    {
                        const float x = rdf(mx + 0x20u) + sx * vwx * rdf(mx) + sy * vwy * rdf(mx + 0x10u);
                        const float y = rdf(mx + 0x24u) + sx * vwx * rdf(mx + 4u) + sy * vwy * rdf(mx + 0x14u);
                        const float l = std::sqrt(x * x + y * y);
                        const float c = l > 1e-4f ? (x * fx + y * fy) / l : -1.0f;
                        if (c <= 0.05f) // a corner points (almost) sideways or backwards: no wedge, the whole ring
                            wedge = false;
                        cosHalf = cosHalf < -0.5f ? c : std::min(cosHalf, c);
                    }
            }
            const float halfAngle = wedge ? std::acos(std::clamp(cosHalf, -1.0f, 1.0f)) : 3.2f;
            const int x0 = std::max(0, static_cast<int>(std::floor((cx - r) / kSectorSize + 60.0f)));
            const int x1 = std::min(kSectorsPerSide - 1, static_cast<int>(std::floor((cx + r) / kSectorSize + 60.0f)));
            const int y0 = std::max(0, static_cast<int>(std::floor((cy - r) / kSectorSize + 60.0f)));
            const int y1 = std::min(kSectorsPerSide - 1, static_cast<int>(std::floor((cy + r) / kSectorSize + 60.0f)));
            const uint16_t code = static_cast<uint16_t>(sa_guest::rd16(kScanCode));
            const bool streamOk = sa_guest::rd8(kStreamingDisabled) == 0 && sa_guest::rd8(kNoRequestFlag) == 0 &&
                                  !(sa_guest::rd8(kPriorityFlag) != 0 && static_cast<int32_t>(rd32(kPriorityCount)) > 0);
            const float lodMult = rdf(kLodDistMult);
            int alphaRoom = gtasa::drawdist::alphaListCapacity() - kAlphaReserve - alphaUsed();
            int added = 0, tested = 0, sectors = 0;
            bool stop = false;
            // the sectors of the ring inside the wedge, nearest first (the transparent list's room goes to the nearer trees)
            static std::vector<std::pair<float, uint32_t>> cand;
            cand.clear();
            for (int sy = y0; sy <= y1; ++sy)
                for (int sx = x0; sx <= x1; ++sx)
                {
                    const float scx = (static_cast<float>(sx) - 60.0f) * kSectorSize + kSectorSize * 0.5f - cx;
                    const float scy = (static_cast<float>(sy) - 60.0f) * kSectorSize + kSectorSize * 0.5f - cy;
                    const float d = std::sqrt(scx * scx + scy * scy);
                    if (d - kSectorHalfDiag > r || d + kSectorHalfDiag < kGameScan - kSectorSize)
                        continue; // outside the ring (the game scanned the inside; its scan code keeps a sector scanned twice harmless)
                    if (wedge && d > kSectorHalfDiag)
                    {
                        const float a = std::acos(std::clamp((scx * fx + scy * fy) / d, -1.0f, 1.0f));
                        if (a - std::asin(std::min(1.0f, kSectorHalfDiag / d)) > halfAngle)
                            continue;
                    }
                    cand.emplace_back(d, static_cast<uint32_t>(sy * kSectorsPerSide + sx));
                }
            std::sort(cand.begin(), cand.end());
            for (const auto &c : cand)
            {
                if (stop)
                    break;
                {
                    ++sectors;
                    const uint32_t sec = ::gtasa::addr::worldrender::physguard::kWorldSectors + c.second * 8u;
                    for (uint32_t list = 0; list < 2 && !stop; ++list)
                    {
                        uint32_t node = rd32(sec + 4u * list) & 0x1FFFFFFFu;
                        for (int guard = 0; node && guard < 4096 && !stop; ++guard)
                        {
                            const uint32_t ent = rd32(node) & 0x1FFFFFFFu;
                            node = rd32(node + 4u) & 0x1FFFFFFFu;
                            if (!ent || ent + 0x40u > PS2_RAM_SIZE || sa_guest::rd16(ent + 0x2Cu) == code)
                                continue;
                            const int16_t id = static_cast<int16_t>(sa_guest::rd16(ent + 0x22u));
                            const bool tree = id >= kFoliageFirst && id <= kFoliageLast;
                            const float reach = reachFactor(ent, id, lodMult);
                            if (!(reach > 0.0f))
                                continue;
                            if (!tree) // too far for its model: no need to ask the game (most buildings of the far sectors)
                            {
                                float p[3];
                                const uint32_t mi = rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) & 0x1FFFFFFFu;
                                const float most = rdf(mi + 0x18) * reach + 60.0f * reach;
                                if (!entityPos(ent, p) || (p[0] - cx) * (p[0] - cx) + (p[1] - cy) * (p[1] - cy) > most * most)
                                    continue;
                            }
                            // ScanSectorList_Sub: the scan code, offscreen flag (bit 1 of +0x1E) cleared, then the visibility
                            sa_guest::wr16(ent + 0x2Cu, code);
                            setOffscreen(ent, false);
                            ++tested;
                            SET_GPR_U32(ctx, 4, ent);
                            SET_GPR_U32(ctx, 5, kFarDistScratch);
                            g_inFarScan = true;
                            const bool ok = farCall(&setupHook, kFnSetupVisibility, ra, rdram, ctx, runtime);
                            g_inFarScan = false;
                            if (g_farLogging)
                                g_farLogCur.tested = tested;
                            if (!ok)
                                return logCut();
                            const uint32_t vis = GPR_U32(ctx, 2);
                            if (vis == 1u) // visible
                            {
                                if (alphaRoom <= 0 || added >= kFarMax)
                                {
                                    g_farAlphaStop.fetch_add(1, std::memory_order_relaxed);
                                    if (g_farLogging)
                                        g_farLogCur.stop = 1;
                                    stop = true;
                                    break;
                                }
                                SET_GPR_U32(ctx, 4, ent);
                                ctx->f[12] = rdf(kFarDistScratch);
                                if (!farCall(g_origAddToList, kFnAddEntityToRenderList, ra, rdram, ctx, runtime))
                                    return logCut();
                                ++added;
                                if (g_farLogging)
                                {
                                    g_farLogCur.added = added;
                                    g_farLogCur.ents.push_back(ent);
                                }
                                if (tree)
                                    --alphaRoom; // counted as transparent: most vegetation is (a solid one only leaves more room)
                                else if ((added & 15) == 0) // buildings are mostly solid: count what really went into the list
                                    alphaRoom = gtasa::drawdist::alphaListCapacity() - kAlphaReserve - alphaUsed();
                            }
                            else if (vis == 2u) // offscreen: the flag back (the invisible list wants entities within 30 units)
                                setOffscreen(ent, true);
                            else if (vis == 3u && streamOk) // stream me
                            {
                                SET_GPR_U32(ctx, 4, ent);
                                if (!farCall(g_origOnScreen, kFnIsOnScreen, ra, rdram, ctx, runtime))
                                    return logCut();
                                if (GPR_U32(ctx, 2) != 0u)
                                {
                                    SET_GPR_U32(ctx, 4, static_cast<uint32_t>(static_cast<int32_t>(id)));
                                    SET_GPR_U32(ctx, 5, 0u);
                                    if (!farCall(g_origRequest, kFnRequestModel, ra, rdram, ctx, runtime))
                                        return logCut();
                                    g_farRequests.fetch_add(1, std::memory_order_relaxed);
                                    if (g_farLogging)
                                        ++g_farLogCur.requests;
                                }
                            }
                        }
                    }
                }
            }
            ctx->pc = ra;
            g_farSectors.fetch_add(static_cast<uint32_t>(sectors), std::memory_order_relaxed);
            g_farTested.fetch_add(static_cast<uint32_t>(tested), std::memory_order_relaxed);
            g_farVisible.fetch_add(static_cast<uint32_t>(added), std::memory_order_relaxed);
            g_farLastVisible.store(added, std::memory_order_relaxed);
            g_farLastTested.store(tested, std::memory_order_relaxed);
            if (added > g_farMaxVisible.load(std::memory_order_relaxed))
                g_farMaxVisible.store(added, std::memory_order_relaxed);
            const uint64_t ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
            g_farNs.fetch_add(ns, std::memory_order_relaxed);
            if (g_farLogging)
                g_farLogCur.us = static_cast<uint32_t>(ns / 1000u);
            if (ns > g_farMaxNs.load(std::memory_order_relaxed))
                g_farMaxNs.store(ns, std::memory_order_relaxed);
        }
    }

    void setPercent(int percent) { g_pct.store(std::clamp(percent, kMinPercent, kMaxPercent)); }
    int percent() { return g_pct.load(); }
    bool disabledByEnv() { return g_envOff; }

    void registerSettings()
    {
        const settings::Rows imageDistance{"Image", "Distance"}; // util/settings_rows.h
        imageDistance.lookRow("graphics.foliage_distance", "Foliage distance", "How far trees and plants are drawn.",
                              settings::distanceSteps("100% (as detail distance)"), [](int v) { setPercent(v); });
        imageDistance.choice("graphics.grass", "Grass", "The grass that grows on the ground. Simple is easier on a weak graphics chip.",
                             {{"Off", 0}, {"Simple", 2}, {"On", 1}}, 1, "SA_GRASS", [](int v) {
                                 g_grassShown.store(v != 0);
                                 gsHwSetGrassFlat(v == 2);
                             });
    }

    void install(PS2Runtime &runtime)
    {
        const bool disabled = sa_env::off("SA_FOLIAGE");
        gtasa::diag::health::add("foliage", "tree / bush / plant draw distance (SA_FOLIAGE=0: off)", !disabled);
        g_envOff = disabled;
        g_detailOn.store(!disabled && sa_env::defaultOn("SA_DETAIL_FAR"));
        g_on.store(!disabled);
        g_ram = runtime.memory().getRDRAM();
        if (!core::hook::replace(runtime, kFnSetupVisibility, &setupHook, g_origSetup, "foliage", nullptr)) // "[sa-foliage] cannot hook 0x..."
            return;
        g_evenOn.store(sa_env::defaultOn("SA_FOLIAGE_EVEN"));
        g_fadeOn.store(!disabled && sa_env::defaultOn("SA_FOLIAGE_FADE"));
        if (!core::hook::replace(runtime, kFnAddEntityToRenderList, &addVisibleHook, g_origAddVisible, "foliage", nullptr) ||
            !core::hook::replace(runtime, kFnAddToLodRenderList, &addLodScratchHook, g_origAddLodScratch, "foliage", nullptr) ||
            !core::hook::replace(runtime, kFnRenderFadedEntity, &renderEntityHook, g_origRenderEntity, "foliage", nullptr))
            g_fadeOn.store(false); // all three or none
        g_watch = sa_env::is1("SA_FOLIAGE_WATCH") && core::hook::replace(runtime, kFnEntityDeleteRw, &deleteRwHook, g_origDeleteRw, "foliage", nullptr);
        if (disabled)
            std::fprintf(stderr, "[sa-foliage] off (SA_FOLIAGE=0): the game's own culling, only `foliage track` is available\n");

        // far scan: the world sectors beyond the game's 300-unit scan, vegetation only (SA_FOLIAGE_SCAN=0: the game's scan)
        g_scanEnvOff = sa_env::off("SA_FOLIAGE_SCAN");
        g_farDefer.store(sa_env::defaultOn("SA_FOLIAGE_DEFER"));
        g_farFinish.store(sa_env::defaultOn("SA_FOLIAGE_FINISH")); // [sa] TREEFLICK
        g_scanOn.store(!g_scanEnvOff);
        g_origAddToList = runtime.lookupFunction(kFnAddEntityToRenderList);
        g_origRequest = runtime.lookupFunction(kFnRequestModel);
        g_origOnScreen = runtime.lookupFunction(kFnIsOnScreen);
        if (disabled || g_scanEnvOff)
            g_scanOn.store(false);
        else if (!g_origAddToList || !g_origRequest || !g_origOnScreen ||
                 !core::hook::replace(runtime, kFnScanWorld, &scanWorldHook, g_origScanWorld, "foliage", nullptr))
        {
            g_scanOn.store(false);
            std::fprintf(stderr, "[sa-foliage] far scan not installed\n");
        }
        if (g_scanOn.load() && !core::hook::replace(runtime, kFnScanBigList, &bigListHook, g_origBigList, "foliage", nullptr))
            g_origBigList = nullptr; // the far pass stays after ScanWorld
        gtasa::diag::health::add("foliage_scan", "trees beyond the game's 300-unit scan (SA_FOLIAGE_SCAN=0: off)", g_scanOn.load());

        // plants: the same setting scales the ground triangles of the plant manager (SA_PLANTS=0: the game's radii)
        {
            g_plantsEnvOff = sa_env::off("SA_PLANTS");
            g_plantsOn.store(!g_plantsEnvOff && !disabled);
            g_grassFade.store(sa_env::defaultOn("SA_PLANTS_FADE"));
            g_grassFixEnvOff = sa_env::off("SA_GRASS_PAVEMENT_FIX");
            g_grassFix.store(!g_grassFixEnvOff);
            if (sa_env::nonZero("SA_FOLIAGE_INDEX_STRIDE56"))
                g_indexStride.store(::gtasa::addr::kBuildingElementSize);
            g_origPlantUpdate = runtime.lookupFunction(kFnPlantUpdate);
            g_origPlantStale = runtime.lookupFunction(kFnPlantStale);
            g_origPlantAdd = runtime.lookupFunction(kFnPlantAdd);
            g_origPlantQueue = runtime.lookupFunction(kFnPlantQueue);
            if (sa_env::isSet("SA_PLANT_THIN"))
            {
                g_thinExp.store(std::clamp(static_cast<float>(sa_env::doubleOr("SA_PLANT_THIN", 0.0)), 0.0f, 3.0f));
                g_thinNew.store(std::max(0.5f, g_thinExp.load()));
            }
            g_origSphere = runtime.lookupFunction(kFnSphere);
            if (g_origPlantUpdate && g_origPlantStale && g_origPlantAdd && g_origSphere && g_origPlantQueue)
            {
                runtime.replaceFunction(kFnPlantUpdate, &plantUpdateHook);
                runtime.replaceFunction(kFnPlantStale, &plantStaleHook);
                runtime.replaceFunction(kFnPlantAdd, &plantAddHook);
                runtime.replaceFunction(kFnPlantQueue, &plantQueueHook);
                runtime.replaceFunction(kFnSphere, &plantSphereHook);
                g_plantCheck.store(sa_env::is1("SA_PLANT_CHECK"));
                g_plantGuard.store(sa_env::defaultOn("SA_PLANT_GUARD"));
                if (g_plantCheck.load())
                {
                    core::hook::replace(runtime, kFnPlantRelease, &plantReleaseHook, g_origPlantRelease, "plants", nullptr);
                    std::fprintf(stderr, "[sa-plants] list check on (SA_PLANT_CHECK=1)\n");
                }
                core::hook::replace(runtime, kFnPlantRender, &plantRenderHook, g_origPlantRender, "plants", nullptr);
            }
            else
                std::fprintf(stderr, "[sa-foliage] cannot hook the plant manager\n");
            gtasa::diag::health::add("plants", "ground grass / plant radius (SA_PLANTS=0: off)", !g_plantsEnvOff);
            ps2control::addCommand("plants", [](const std::string &args, ps2control::Reply reply) {
                if (args.rfind("on", 0) == 0 || args.rfind("off", 0) == 0)
                {
                    if (g_plantsEnvOff)
                        return reply("error off for this run (SA_PLANTS=0)");
                    g_plantsOn.store(args[1] == 'n');
                    return reply(g_plantsOn.load() ? "ok on" : "ok off");
                }
                if (args == "simple" || args == "full")
                {
                    gsHwSetGrassFlat(args == "simple");
                    return reply("ok " + args);
                }
                if (args == "show" || args == "hide")
                {
                    g_grassShown.store(args == "show");
                    return reply(args == "show" ? "ok shown" : "ok hidden");
                }
                if (args == "break") // diagnostics: links the last record of the longest render list back to its first (the 11-29 freeze's cycle)
                {
                    uint32_t best = 0, bestN = 0;
                    for (uint32_t li = 0; li < 4; ++li)
                    {
                        uint32_t n = 0, p = rd32(kPlantListHeads + 4u * li) & 0x1FFFFFFFu;
                        for (; p && n < 2048; ++n, p = rd32(p + 0x4C) & 0x1FFFFFFFu) {}
                        if (n > bestN)
                            best = li, bestN = n;
                    }
                    if (bestN < 2)
                        return reply("error no render list with 2 records");
                    const uint32_t first = rd32(kPlantListHeads + 4u * best) & 0x1FFFFFFFu;
                    uint32_t last = first;
                    while (rd32(last + 0x4C) & 0x1FFFFFFFu)
                        last = rd32(last + 0x4C) & 0x1FFFFFFFu;
                    wr32(last + 0x4C, first);
                    return reply("ok list " + std::to_string(best) + " of " + std::to_string(bestN) + " records now a cycle");
                }
                if (args.rfind("index64", 0) == 0) // index64 [on|off]: the 64-byte element step of the entity index (default) or the real 56 (off); resets the index
                {
                    if (args == "index64 on" || args == "index64 off")
                    {
                        g_indexStride.store(args == "index64 on" ? 64u : ::gtasa::addr::kBuildingElementSize);
                        g_wLast = 0;
                        g_wPool = 2;
                        g_wIdx.clear(); // rebuilt in slices; read by the game thread only (this command runs on it)
                    }
                    return reply("ok stride=" + std::to_string(g_indexStride.load()) + " index=" + std::to_string(g_wCount.load()) + " index_us=" + std::to_string(g_wIndexUs.load()));
                }
                if (args == "fade on" || args == "fade off")
                {
                    g_grassFade.store(args == "fade on");
                    return reply("ok " + args);
                }
                if (args == "pop" || args == "pop reset" || args == "pop off") // what appears or goes at once, see popNote
                    return reply(popReport(args));
                if (args.rfind("fix", 0) == 0) // fix [on|off|clear|status]: the ground grass under pavement (SA_GRASS_PAVEMENT_FIX=0: off)
                {
                    const std::string a = args.size() > 4 ? args.substr(4) : std::string();
                    if (a == "on" || a == "off")
                    {
                        if (g_grassFixEnvOff)
                            return reply("error off for this run (SA_GRASS_PAVEMENT_FIX=0)");
                        g_grassFix.store(a == "on");
                        g_fixClearReq.store(true);
                    }
                    else if (a.rfind("pools ", 0) == 0) // pools X Y FILE: the same over the buildings / dummies pools (diagnostics)
                    {
                        float qx = 0, qy = 0;
                        char fn[512];
                        if (std::sscanf(a.c_str() + 6, "%f %f %511s", &qx, &qy, fn) != 3)
                            return reply("error pools X Y FILE");
                        FILE *f = std::fopen(fn, "w");
                        if (!f)
                            return reply("error cannot write");
                        int rows = 0, ents = 0;
                        for (uint32_t pg : {0x830u, 0x838u})
                        {
                            const uint32_t pool = rd32(kGp + pg) & 0x1FFFFFFFu;
                            const uint32_t objs = rd32(pool) & 0x1FFFFFFFu, flags = rd32(pool + 4) & 0x1FFFFFFFu, size = rd32(pool + 8);
                            for (uint32_t i = 0; i < size && i < 60000; ++i)
                            {
                                if (g_ram[flags + i] & 0x80)
                                    continue;
                                const uint32_t ent = objs + 64u * i;
                                const int16_t id = static_cast<int16_t>(rd32(ent + 0x20) >> 16);
                                uint32_t cm = 0;
                                const uint32_t col = modelCol(id, cm);
                                const uint32_t verts = col ? (rd32(col + 0x14) & 0x1FFFFFFFu) : 0u, tris = col ? (rd32(col + 0x18) & 0x1FFFFFFFu) : 0u;
                                float m[4][3];
                                if (!verts || !tris || !sa_entgeom::entityRows(g_ram, ent, m))
                                    continue;
                                float bl[3], bh[3];
                                sa_entgeom::cornerBox(g_ram, cm, m, bl, bh);
                                if (bh[0] < qx - 6 || bl[0] > qx + 6 || bh[1] < qy - 6 || bl[1] > qy + 6)
                                    continue;
                                ++ents;
                                const uint32_t nt = (rd32(col + 4) & 0xFFFFu);
                                for (uint32_t t = 0; t < nt && t < 30000; ++t)
                                {
                                    const uint32_t tp = tris + 8u * t;
                                    float x[3], y[3], z[3];
                                    sa_entgeom::colTriWorld(g_ram, tris, verts, t, m, x, y, z);
                                    if (std::min({x[0], x[1], x[2]}) - 4.0f < qx && std::max({x[0], x[1], x[2]}) + 4.0f > qx && std::min({y[0], y[1], y[2]}) - 4.0f < qy && std::max({y[0], y[1], y[2]}) + 4.0f > qy)
                                    {
                                        const uint8_t surf = g_ram[tp + 6];
                                        std::fprintf(f, "  t %u surf %u tab %08x tri %.2f %.2f %.2f / %.2f %.2f %.2f / %.2f %.2f %.2f\n", t, surf, surf < kPlantSurfCount ? rd32(kPlantSurfTab + 4u * surf) : 0u, x[0], y[0], z[0], x[1], y[1], z[1], x[2], y[2], z[2]);
                                        ++rows;
                                    }
                                }
                                {
                                    int inIdx = 0;
                                    for (const WEnt &w : g_wIdx)
                                        inIdx += w.ent == ent ? 1 : 0;
                                    const float plo[3] = {qx - 3, qy - 3, 10.0f}, phi[3] = {qx + 3, qy + 3, 15.0f};
                                    OtherTri tmp[128];
                                    int tn = 0;
                                    fixScanEntity(ent, 0, plo, phi, tmp, tn, 128);
                                    std::fprintf(f, "inIndex=%d scan=%d nt=%u\n", inIdx, tn, nt);
                                }
                                std::fprintf(f, "ent %08x pool %x id %d box %.1f %.1f %.1f / %.1f %.1f %.1f cm %08x col %08x type %u\n", ent, pg, id, bl[0], bl[1], bl[2], bh[0], bh[1], bh[2], cm, col, (rd32(ent + 0x34) >> 16) & 7u);
                                ++rows;
                            }
                        }
                        std::fclose(f);
                        return reply("ok " + std::to_string(rows));
                    }
                    else if (a.rfind("probe ", 0) == 0) // probe X Y FILE: every collision triangle of the cached entities over (X, Y): entity, surface, plant table, height
                    {
                        float qx = 0, qy = 0;
                        char fn[512];
                        if (std::sscanf(a.c_str() + 6, "%f %f %511s", &qx, &qy, fn) != 3)
                            return reply("error probe X Y FILE");
                        FILE *f = std::fopen(fn, "w");
                        if (!f)
                            return reply("error cannot write");
                        int rows = 0;
                        uint32_t e = rd32(kPlantEntCache) & 0x1FFFFFFFu;
                        for (int guard = 0; e && guard < 4000; ++guard, e = rd32(e + 0x0C) & 0x1FFFFFFFu)
                        {
                            const uint32_t ent = rd32(e) & 0x1FFFFFFFu, arr = rd32(e + 4) & 0x1FFFFFFFu, nt = rd32(e + 8) & 0xFFFFu;
                            if (!ent || !arr || ((rd32(ent + 0x34) >> 16) & 7u) == 2u)
                                continue;
                            const int16_t id = static_cast<int16_t>(rd32(ent + 0x20) >> 16);
                            uint32_t cm = 0;
                            const uint32_t col = modelCol(id, cm);
                            const uint32_t verts = col ? (rd32(col + 0x14) & 0x1FFFFFFFu) : 0u, tris = col ? (rd32(col + 0x18) & 0x1FFFFFFFu) : 0u;
                            float m[4][3];
                            if (!verts || !tris || !sa_entgeom::entityRows(g_ram, ent, m))
                                continue;
                            for (uint32_t t = 0; t < nt && t < 30000; ++t)
                            {
                                const uint32_t tp = tris + 8u * t;
                                float x[3], y[3], z[3];
                                sa_entgeom::colTriWorld(g_ram, tris, verts, t, m, x, y, z);
                                const bool in = std::min({x[0], x[1], x[2]}) - 4.0f < qx && std::max({x[0], x[1], x[2]}) + 4.0f > qx &&
                                                std::min({y[0], y[1], y[2]}) - 4.0f < qy && std::max({y[0], y[1], y[2]}) + 4.0f > qy;
                                if (!in)
                                    continue;
                                const Plane pl = planeOf(x, y, z);
                                const uint8_t surf = g_ram[tp + 6];
                                std::fprintf(f, "ent %08x id %d t %u surf %u tab %08x plantTri %08x zAt %.3f tri %.2f %.2f %.2f / %.2f %.2f %.2f / %.2f %.2f %.2f\n", ent, id, t, surf,
                                             surf < kPlantSurfCount ? rd32(kPlantSurfTab + 4u * surf) : 0u, rd32(arr + 4u * t), pl.ok ? pl.z0 + pl.zx * qx + pl.zy * qy : -999.0f, x[0], y[0], z[0], x[1], y[1], z[1], x[2], y[2], z[2]);
                                ++rows;
                            }
                        }
                        std::fclose(f);
                        return reply("ok " + std::to_string(rows));
                    }
                    else if (a.rfind("log", 0) == 0)
                        g_fixLog.store(std::atoi(a.c_str() + 3));
                    else if (a == "clear")
                        g_fixAnalysed.store(0), g_fixDropped.store(0), g_fixSplit.store(0), g_fixClear.store(0), g_fixSkipped.store(0), g_fixCand.store(0), g_fixQueued.store(0), g_fixPieceQueued.store(0), g_fixPlantsIn.store(0), g_fixPlantsOut.store(0), g_fixAnalyseUs.store(0), g_fixQueueUs.store(0);
                    char b[420];
                    std::snprintf(b, sizeof(b), "ok fix=%d index=%u analysed=%u clear=%u dropped=%u split=%u skipped=%u cand=%u cached=%zu queuedSplit=%u pieces=%u plants=%llu->%llu analyse_us=%llu queue_us=%llu",
                                  g_grassFix.load() ? 1 : 0, g_wCount.load(), g_fixAnalysed.load(), g_fixClear.load(), g_fixDropped.load(), g_fixSplit.load(), g_fixSkipped.load(), g_fixCand.load(), g_fixCached.load(), g_fixQueued.load(),
                                  g_fixPieceQueued.load(), static_cast<unsigned long long>(g_fixPlantsIn.load()), static_cast<unsigned long long>(g_fixPlantsOut.load()), static_cast<unsigned long long>(g_fixAnalyseUs.load()), static_cast<unsigned long long>(g_fixQueueUs.load()));
                    return reply(b);
                }
                if (args.rfind("ents ", 0) == 0) // ents FILE: the plant manager's entity cache (diagnostics for the pavement fix): entity, model, collision header, section / triangle counts
                {
                    FILE *f = std::fopen(args.c_str() + 5, "w");
                    if (!f)
                        return reply("error cannot write");
                    int rows = 0;
                    uint32_t e = rd32(kPlantEntCache) & 0x1FFFFFFFu;
                    for (int n = 0; e && n < 2000; ++n, e = rd32(e + 0x0C) & 0x1FFFFFFFu)
                    {
                        const uint32_t ent = rd32(e) & 0x1FFFFFFFu, arr = rd32(e + 4) & 0x1FFFFFFFu;
                        const uint32_t nt = rd32(e + 8) & 0xFFFFu;
                        const int16_t id = ent ? static_cast<int16_t>(rd32(ent + 0x20) >> 16) : int16_t(-1);
                        uint32_t cm = 0;
                        const uint32_t col = modelCol(id, cm);
                        const uint32_t mat = ent ? (rd32(ent + 0x14) & 0x1FFFFFFFu) : 0u;
                        uint32_t withPlants = 0;
                        for (uint32_t t = 0; arr && t < nt && t < 20000; ++t)
                            withPlants += rd32(arr + 4 * t) ? 1u : 0u;
                        std::fprintf(f, "e %08x ent %08x id %d type %u mat %08x nt %u plantTris %u cm %08x col %08x\n", e, ent, id, (rd32(ent + 0x34) >> 16) & 7u, mat, nt, withPlants, cm, col);
                        if (cm)
                        {
                            std::fprintf(f, "  cm:");
                            for (uint32_t o = 0; o < 0x40; o += 4)
                                std::fprintf(f, " %08x", rd32(cm + o));
                            std::fprintf(f, "\n  floats:");
                            for (uint32_t o = 0; o < 0x30; o += 4)
                                std::fprintf(f, " %.2f", rdf(cm + o));
                            std::fprintf(f, "\n");
                        }
                        if (col)
                        {
                            std::fprintf(f, "  col:");
                            for (uint32_t o = 0; o < 0x30; o += 4)
                                std::fprintf(f, " %08x", rd32(col + o));
                            std::fprintf(f, "\n");
                            const uint32_t tris = rd32(col + 0x18) & 0x1FFFFFFFu;
                            uint32_t match = 0, tested = 0;
                            for (uint32_t t = 0; arr && tris && t < nt && t < 20000; ++t)
                            {
                                const uint32_t L = rd32(arr + 4 * t) & 0x1FFFFFFFu;
                                if (!L)
                                    continue;
                                ++tested;
                                match += g_ram[tris + 8 * t + 6] == g_ram[L + 0x46] ? 1u : 0u;
                                if (tested <= 2)
                                    std::fprintf(f, "  tri%u bytes %02x %02x %02x %02x %02x %02x %02x %02x loc %08x surf46 %02x\n", t, g_ram[tris + 8 * t], g_ram[tris + 8 * t + 1], g_ram[tris + 8 * t + 2], g_ram[tris + 8 * t + 3], g_ram[tris + 8 * t + 4], g_ram[tris + 8 * t + 5], g_ram[tris + 8 * t + 6], g_ram[tris + 8 * t + 7], L, g_ram[L + 0x46]);
                            }
                            std::fprintf(f, "  surfMatch %u/%u\n", match, tested);
                        }
                        ++rows;
                    }
                    std::fclose(f);
                    return reply("ok " + std::to_string(rows));
                }
                if (args.rfind("raw ", 0) == 0) // raw FILE: the 0x54 bytes of every active location triangle
                {
                    FILE *f = std::fopen(args.c_str() + 5 - 1, "w");
                    if (!f)
                        return reply("error cannot write");
                    int rows = 0;
                    for (uint32_t li = 0; li < 4; ++li)
                    {
                        uint32_t p = rd32(kPlantListHeads + 4u * li) & 0x1FFFFFFFu;
                        for (int n = 0; p && n < 4000; ++n, p = rd32(p + 0x4C) & 0x1FFFFFFFu)
                        {
                            std::fprintf(f, "%u %08x:", li, p);
                            for (uint32_t o = 0; o < 0x54; o += 4)
                                std::fprintf(f, " %08x", rd32(p + o));
                            std::fprintf(f, "\n");
                            ++rows;
                        }
                    }
                    std::fclose(f);
                    return reply("ok " + std::to_string(rows));
                }
                if (args.rfind("dump ", 0) == 0) // dump FILE: one line per active location triangle: list, centre x y, nearest sample distance, plant counts
                {
                    FILE *f = std::fopen(args.c_str() + 5, "w");
                    if (!f)
                        return reply("error cannot write");
                    const float cx = rdf(kCamMatrix + 0x30u), cy = rdf(kCamMatrix + 0x34u); // the camera position
                    int rows = 0;
                    std::fprintf(f, "cam %.1f %.1f\n", cx, cy);
                    for (uint32_t li = 0; li < 4; ++li)
                    {
                        uint32_t p = rd32(kPlantListHeads + 4u * li) & 0x1FFFFFFFu;
                        for (int n = 0; p && n < 4000; ++n, p = rd32(p + 0x4C) & 0x1FFFFFFFu)
                        {
                            float dmin = 1e9f;
                            static constexpr uint32_t off[4] = {0x00, 0x0C, 0x18, 0x24};
                            for (uint32_t o : off)
                                dmin = std::min(dmin, std::hypot(cx - rdf(p + o), cy - rdf(p + o + 4)));
                            uint16_t c[3];
                            std::memcpy(c, g_ram + p + 0x40, 6);
                            std::fprintf(f, "%u %.1f %.1f %.1f %u %u %u v %.2f %.2f %.2f / %.2f %.2f %.2f / %.2f %.2f %.2f\n", li, rdf(p + 0x24),
                                         rdf(p + 0x28), dmin, c[0], c[1], c[2], rdf(p), rdf(p + 4), rdf(p + 8), rdf(p + 0x0C), rdf(p + 0x10),
                                         rdf(p + 0x14), rdf(p + 0x18), rdf(p + 0x1C), rdf(p + 0x20));
                            ++rows;
                        }
                    }
                    std::fclose(f);
                    return reply("ok " + std::to_string(rows));
                }
                int lists[4];
                for (int i = 0; i < 4; ++i)
                {
                    int n = 0;
                    uint32_t p = rd32(kPlantListHeads + 4u * i) & 0x1FFFFFFFu;
                    while (p && n < 1000)
                    {
                        ++n;
                        p = rd32(p + 0x4C) & 0x1FFFFFFFu;
                    }
                    lists[i] = n;
                }
                char b[512];
                std::snprintf(b, sizeof(b), "ok on=%d k=%.2f roomy=%d free=%d active=%d,%d,%d,%d addR=%.1f protected=%u sphere=%u/%u stale=%u pool=%d addcalls=%u adds=%u tested=%u hits=%u fallback=%u thinned=%u plants=%u->%u thin=%.1f guard=%d guard_fixes=%u check_fails=%u rel_bad=%u", g_plantsOn.load() ? 1 : 0,
                              g_plantK.load(), g_plantRoomy.load() ? 1 : 0, g_plantFree.load(), lists[0], lists[1], lists[2], lists[3],
                              std::sqrt(std::max(0.0f, rdf(kPlantAddR2))), g_plantProtected.load(), g_plantSphere.load(), g_plantSphereCalls.load(), g_plantStaleCalls.load(), g_plantTotal.load(), g_plantAddCalls.load(), g_plantAdds.load(), g_plantTested.load(), g_plantHits.load(), g_plantFallback.load(), g_plantThinned.load(), g_plantPlantsIn.load(), g_plantPlantsOut.load(), g_thinExp.load(), g_plantGuard.load() ? 1 : 0, g_plantGuardFixes.load(), g_plantCheckFails.load(), g_plantRelBad.load());
                reply(b);
            });
        }
        // foliage track FILE FRAMES: every SetupEntityVisibility call of the next FRAMES frames (frame, entity, model, result, distance)
        ps2control::addCommand("foliage", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("track ", 0) == 0) // track FILE FRAMES
            {
                char fn[512];
                int n = 0;
                if (std::sscanf(args.c_str() + 6, "%511s %d", fn, &n) != 2 || n < 1)
                    return reply("error track FILE FRAMES");
                {
                    std::lock_guard<std::mutex> lk(g_mutex);
                    g_track.clear();
                    g_track.reserve(400000);
                }
                g_trackFile = fn;
                g_trackEnd.store(gtasa::drawdist::frameCount() + static_cast<uint64_t>(n));
                return reply("ok tracking (the file is written when the frames are done)");
            }
            if (args.rfind("scan log ", 0) == 0) // foliage scan log FILE FRAMES: one line per far pass (farLogFinish)
            {
                char fn[512];
                int n = 0;
                if (std::sscanf(args.c_str() + 9, "%511s %d", fn, &n) != 2 || n < 1)
                    return reply("error scan log FILE FRAMES");
                {
                    std::lock_guard<std::mutex> lk(g_farLogMutex);
                    g_farLog.clear();
                    g_farLog.reserve(static_cast<size_t>(n) + 8u);
                    g_farLogFile = fn;
                }
                g_farLogEnd.store(gtasa::drawdist::frameCount() + static_cast<uint64_t>(n));
                return reply(std::string("ok logging defer=") + (g_farDefer.load() ? "1" : "0"));
            }
            if (args == "even on" || args == "even off") // small bushes reach as far as tall grass
            {
                g_evenOn.store(args == "even on");
                return reply("ok " + args);
            }
            if (args.rfind("detail", 0) == 0) // foliage detail [on|off]: full-detail buildings beyond 300 units
            {
                if (args == "detail on" || args == "detail off")
                    g_detailOn.store(args == "detail on");
                char b[160];
                std::snprintf(b, sizeof(b), "ok detail=%d scaled=%u early=%u factor=%.2f", detailOn() ? 1 : 0, g_detailScaled.load(), g_farEarly.load(), farFactor());
                return reply(b);
            }
            if (args.rfind("fade", 0) == 0) // foliage fade [on|off]: the game's fade at the end of the draw distance
            {
                if (args == "fade on" || args == "fade off")
                    g_fadeOn.store(args == "fade on");
                return reply(std::string("ok fade=") + (g_fadeOn.load() ? "1" : "0") + " drawn=" + std::to_string(g_faded.exchange(0)));
            }
            if (args.rfind("scan", 0) == 0) // foliage scan [on|off|reset]: the far scan (state and counters)
            {
                const std::string a = args.size() > 5 ? args.substr(5) : std::string();
                if (a == "on" || a == "off")
                {
                    if (g_scanEnvOff || !g_origScanWorld)
                        return reply("error off for this run (SA_FOLIAGE_SCAN=0, SA_FOLIAGE=0 or not installed)");
                    g_scanOn.store(a == "on");
                }
                else if (a == "defer on" || a == "defer off") // the checkpoint deferral live (A/B in one run)
                    g_farDefer.store(a == "defer on");
                else if (a == "finish on" || a == "finish off") // [sa] TREEFLICK: finishGuestCall live (A/B in one run)
                    g_farFinish.store(a == "finish on");
                else if (a == "reset")
                {
                    sa_atomic::storeZero(g_farFrames, g_farSectors, g_farTested, g_farVisible, g_farRequests, g_farCut, g_farAlphaStop, g_farNs, g_farMaxNs, g_farScanCut, g_scanWorldNs, g_scanWorldMaxNs, g_scanWorldCalls, g_cutWanted, g_cutUnwind, g_finishOk, g_finishFail);
                    g_farMaxVisible.store(0);
                }
                const uint32_t fr = g_farFrames.load();
                char b[560];
                std::snprintf(b, sizeof(b),
                              "ok scan=%d r=%.0f frames=%u sectors/frame=%.1f tested/frame=%.1f added/frame=%.1f last=%d/%d max_added=%d requests=%u "
                              "alpha_stop=%u cut=%u us/frame=%.1f max_us=%.1f alpha_cap=%d scanworld_cut=%u defer=%d scanworld_us=%.1f scanworld_max_us=%.1f",
                              g_scanOn.load() ? 1 : 0, g_farR.load(), fr, fr ? static_cast<double>(g_farSectors.load()) / fr : 0.0,
                              fr ? static_cast<double>(g_farTested.load()) / fr : 0.0, fr ? static_cast<double>(g_farVisible.load()) / fr : 0.0,
                              g_farLastVisible.load(), g_farLastTested.load(), g_farMaxVisible.load(), g_farRequests.load(), g_farAlphaStop.load(),
                              g_farCut.load(), fr ? static_cast<double>(g_farNs.load()) / fr / 1000.0 : 0.0, static_cast<double>(g_farMaxNs.load()) / 1000.0,
                              gtasa::drawdist::alphaListCapacity(), g_farScanCut.load(), g_farDefer.load() ? 1 : 0,
                              g_scanWorldCalls.load() ? static_cast<double>(g_scanWorldNs.load()) / g_scanWorldCalls.load() / 1000.0 : 0.0,
                              static_cast<double>(g_scanWorldMaxNs.load()) / 1000.0);
                char c[200];
                std::snprintf(c, sizeof(c), " cut_wanted=%u cut_unwind=%u cut_pc=%08x cut_ra=%08x finish=%d finished=%u finish_fail=%u",
                              g_cutWanted.load(), g_cutUnwind.load(), g_cutLastPc.load(), g_cutLastRa.load(), g_farFinish.load() ? 1 : 0,
                              g_finishOk.load(), g_finishFail.load());
                return reply(std::string(b) + c);
            }
            if (args.rfind("on", 0) == 0 || args.rfind("off", 0) == 0) // foliage on|off: the setting's effect without a restart
            {
                if (g_envOff)
                    return reply("error off for this run (SA_FOLIAGE=0)");
                g_on.store(args[1] == 'n');
                return reply(g_on.load() ? "ok on" : "ok off");
            }
            if (args == "watch") // the counters of SA_FOLIAGE_WATCH=1 (since the last call)
            {
                char b[160];
                std::snprintf(b, sizeof(b), "ok watch=%d taken=%u gone=%u gone_trees=%u blink=%u", g_watch ? 1 : 0, g_watchDel.exchange(0), g_watchGone.exchange(0),
                              g_watchGoneTree.exchange(0), g_watchBlink.exchange(0));
                return reply(b);
            }
            if (args == "status" || args.empty())
                {
                    char b[200];
                    std::snprintf(b, sizeof(b), "ok on=%d pct=%d m=%.2f scaled=%u tracking=%d last=%zu", g_on.load() ? 1 : 0, g_pct.load(),
                                  g_lastM.load(), g_scaled.load(), g_trackEnd.load() ? 1 : 0, g_trackRows);
                    return reply(b);
                }
            reply("ok");
        });
    }
}
