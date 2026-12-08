// [sa] Realistic spawning of traffic and pedestrians (SLUS_209.46 v1.03; $gp = 0x66B0F0).
//
// What the game does (CCarCtrl::GenerateOneRandomCar 0x1C0640, CCarCtrl::PossiblyRemoveVehicle 0x1C5D80,
// CPopulation::ManagePed 0x1A8CF0):
// - A random car is first created (in the pool, at its node on the road), THEN judged: at 0x1C3DD0 it asks
//   CEntity::GetIsOnScreen (0x231500: the entity's bounding sphere against the camera's near / far / side planes). On
//   screen it only stays when its distance from the player is between 100 and 120 x GenerationDistMultiplier (x70/FOV
//   x our spawn distance setting), else it is deleted again; off screen it stays only within 45 units (or when the
//   caller allows it). So a car appears on screen out at 100..120 x the multiplier ("beyond the draw distance" on a PS2),
//   and with the spawn distance, draw distance and LOD settings raised the player sees it pop in 150..300 units away,
//   straight ahead; nothing compares it with other vehicles but the node's own free-space test.
// - PossiblyRemoveVehicle deletes a car when its 2D distance from the player is above 120 x multiplier (on screen) or
//   45 units (off screen by GetIsOnScreen). CPopulation::ManagePed returns 1 (the caller removes the ped) beyond
//   54.5..65 x multiplier / 25 x multiplier when off screen.
//
// What this adds (SA_REALISTIC_SPAWN=0 or the F2 setting off = the game's own behaviour):
// - A view test of our own that matches the real camera: the camera matrix (0x6FEEB0), the FOV (70 / the game's
//   GenerationDistMultiplier) and the aspect CDraw keeps ($gp+0xFC), widened by a safe margin and the entity's radius;
//   nothing is in view beyond the far clip CDraw keeps ($gp+0xF4) or behind the camera.
// - Car creation: the GetIsOnScreen call at 0x1C3DD0 is answered by this test. A car in view, too close to the player,
//   or overlapping another vehicle is rejected: the answer is "on screen" and GenerationDistMultiplier is dropped to a
//   tiny value until the generator call returns, so the game's own distance test fails and the game deletes the car
//   itself (no guest call of ours; the multiplier is put back after the call). A car out of view is answered "off
//   screen" and goes through the game's off-screen branch (within 45 units).
// - Car removal: PossiblyRemoveVehicle is skipped while the car is in view (and within the far clip).
// - Ped removal: ManagePed's "remove" answer is turned into "keep" while the ped is in view.
// - Ped creation: after AddToPopulation, a ped created in view or overlapping another ped / a vehicle is moved out of the
//   way by ... (see sa_population.cpp notes; peds are judged after the call and removed through the pool).
//
// Also here: the watcher behind the `popwatch` control command - spawns and despawns of vehicles and peds with their
// distance and whether they were in view (wide and narrow cone), measured per frame from the pools, so the policy can be
// compared with the game's own behaviour (tools/popwatch.py, docs/PS2RECOMP_PATCHES.md).
#include "game/sa_popspawn.h"
#include "game/sa_addr.h" // [sa] game addresses (stage 4: the named constants of this file)
#include "game/sa_guest.h" // guest RAM readers (inSpan / load / store)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_camview.h" // camview::toCamera
#include "game/sa_display.h"
#include "game/sa_wideids.h"
#include "ps2_runtime.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace gtasa
{
namespace population
{
namespace spawn
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::popspawn; // [sa] its game addresses: src/game/sa_addr.h
        constexpr uint32_t kPedPoolPtr = kGp + 0x828u, kVehPoolPtr = kGp + 0x82Cu;
        constexpr uint32_t kPedSize = 0x810u, kVehSize = 0xA80u;
        constexpr uint32_t kDrawFarClip = kGp + 0xF4u, kDrawAspect = kGp + 0xFCu;
        constexpr float kRefStep = 5.0f / 3.0f;
        float g_acc[2] = {0, 0};
        double g_gameMs = 0;
        uint32_t g_gateRun[2] = {0, 0}, g_gateSkip[2] = {0, 0};
        std::vector<uint32_t> g_pedKill;
        std::vector<uint32_t> g_pedKillFrame; // frame the ped was queued (take-back mode 2 waits a few frames and re-validates)
        std::vector<uint8_t> g_pedKillRef;
        int g_takeback = 3; // SA_PED_TAKEBACK: 0 = never take created peds back, 1 = RemovePed from the CPopulation::Update hook, 2 = same, 3+ frames later and only if the slot is still the same ped, 3 = ManagePed answers "remove" for the ped, so the game's own caller removes it
        float g_pedGuard2 = 10.0f;
        constexpr uint32_t kVisibleList = ::gtasa::wideids::kVisList, kVisibleLodList = ::gtasa::wideids::kLodList; // relocated by tools/relocate_tables.py (0x703BC0 / 0x704B80 originally)
        constexpr uint32_t kVisibleCap = ::gtasa::wideids::kVisListCapacity, kVisibleLodCap = ::gtasa::wideids::kLodListCapacity;
        constexpr uint32_t kPedVehicle = 0x5CCu, kEntMoveSpeed = 0x44u; // SA CPed::m_pVehicle, CPhysical::m_vecMoveSpeed (sa_dbgoverlay.cpp, SA_TRAINER_ADDRESSES.md)

        float g_lastGenBase = 0;
        uint8_t *g_ram = nullptr;
        void (*g_setGen)(float) = nullptr;
        uint32_t g_ramSize = 0;
        std::atomic<bool> g_policy{false}; // [sa] the setting (default off for new installs) sets it at start
        // A jump of the player (trainer tp, script teleport, load) switches our policy off for a few game seconds (the game's own
        // tests and removals run meanwhile): SA_SPAWN_TP_GRACE seconds, 0 = never. Teleport crash hunt, NATIVE_PACING.md.
        std::atomic<bool> g_grace{false};
        float g_graceSecs = 0.0f;
        double g_graceUntilMs = 0;
        float g_prevPlayer[3] = {0, 0, 0};
        bool g_havePrevPlayer = false;
        int g_off = 0; // SA_SPAWN_OFF bit mask (experiments): 1 car creation rejection, 2 car removal skip, 4 ped removal skip, 8 ped take-back, 16 time gate
        bool policyOn() { return g_policy.load() && !g_grace.load(); }
        float g_margin = 12.0f;      // degrees added to the half angles (removal / 'wide' statistics)
        float g_spawnMargin = 6.0f; // ... for judging a new car (the game's on-screen answer lags the camera by about a frame)
        constexpr uint32_t kHoldFrames = 150; // a vehicle / ped seen in view is not removed for this many game frames (about 3-5 s)
        float g_lastClose[7] = {}; // [sa] the last new car rejected as too close: distance to the player, to the camera, the entity's x y and the camera's x y
        float g_nearGuard = 22.0f;   // a new car closer than this to the player is rejected, in view or not
        float g_pedGuard = 12.0f;
        float g_overlapCar = 5.2f;   // 2D distance below which two vehicles overlap
        // Spawning ahead (SA_SPAWN_AHEAD=0 = the first version: nothing in the cone, the game's own off-screen rule behind):
        float g_minSpawn = 70.0f;    // a new car is never created closer than this to the player OR the camera, in view or not (SA_SPAWN_MIN)
        float g_hideMargin = 15.0f;  // degrees added to the game's (square, superset of the picture) frustum for "out of sight" (SA_SPAWN_HIDE_MARGIN)
        bool g_ahead = true;         // allow cars in the cone when they are beyond the distance cars are drawn; spawn band raised to match
        float g_visBase = 75.0f;     // learned: farthest drawn vehicle distance / LODDistMultiplier (running max, starts here; measured: drawn out to ~225 units at LOD 3.0)
        bool g_boost = false;        // SA_SPAWN_BOOST=1: lift GenerationDistMultiplier for the car generator so its band starts beyond the draw range (experimental)
        bool g_learnVis = false;     // SA_SPAWN_LEARN=1: raise g_visBase from the farthest drawn vehicle (off: large vehicles are drawn out to 330 units and would starve ahead spawning)
        float g_aheadFrac = 0.92f;   // in the cone, a new car must be at least this fraction of the draw range away (SA_SPAWN_AHEAD_FRAC): the game's own ring (100..120 x multiplier) sits at about the draw limit, a car there is a few pixels
        // [sa] Empty streets fix (SA_SPAWN_CLOSE=0 = the previous policy): the game keeps a new car it judges off screen when it is within
        // 45 units, and the car generator makes most of those 35..45 units away. The policy minimum (70) rejected every one of them, and the
        // ring cars (224 units) are rare, so streets stayed empty. A close car is now kept when it is out of sight (outside the frustum plus
        // the hide margin) and at least g_closeMin from player and camera; in view it is still refused. When nothing was kept for
        // g_starveSecs game seconds, ring cars in the cone are accepted from g_starveFrac of the draw range instead of g_aheadFrac.
        bool g_closeHidden = true;
        float g_closeMin = 25.0f;     // SA_SPAWN_CLOSE_MIN: hard minimum distance (player and camera) for an out-of-sight close car
        float g_starveSecs = 6.0f;    // SA_SPAWN_STARVE: game seconds without a kept car before the ring rule relaxes (0 = never)
        float g_starveFrac = 0.6f;    // SA_SPAWN_STARVE_FRAC
        double g_lastKeepMs = 0;
        uint32_t g_closeKept = 0, g_starveKept = 0;
        float g_overlapPed = 0.9f;
        // [sa] Occlusion (SA_SPAWN_OCCLUDE=0 = the frustum alone): an entity inside the frustum whose every test ray from the camera hits
        // the map (the game's own line-of-sight test, buildings only) counts as out of sight - it may be created there, and it is not
        // held back from removal. Rays go to the entity's centre + kRayLow and + kRayHigh (a car's body and roof, a ped's waist and head).
        LineTest g_line = nullptr;
        bool g_occlude = true;
        uint32_t g_losCalls = 0, g_losBlocked = 0, g_losUnknown = 0;
        uint32_t g_losCheck[2][3] = {}; // self-check every 30 frames: [0] ray to the player, [1] ray 8 units straight ahead of the camera; [clear, blocked, unknown]
        double g_losUs = 0;
        constexpr uint32_t kLosCacheFrames = 8; // a tracked entity's answer is reused this many frames

        // guest RAM through this file's RDRAM pointer: every address KSEG-folded, bound g_ramSize (sa_guest.h)
        bool inRam(uint32_t a, uint32_t n) { return sa_guest::inSpan(a & sa_guest::kKsegMask, n, g_ramSize); }
        uint32_t rd32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a & sa_guest::kKsegMask, inRam(a, 4)); }
        float rdf(uint32_t a) { return sa_guest::asFloat(rd32(a)); }
        void wrf(uint32_t a, float f) { sa_guest::store(g_ram, a & sa_guest::kKsegMask, inRam(a, 4), f); }

        // ---- camera / view ----
        struct View
        {
            float pos[3] = {0, 0, 0}, fwd[3] = {0, 1, 0}, right[3] = {1, 0, 0}, up[3] = {0, 0, 1};
            float tanH = 1.0f, tanV = 1.0f, tanVReal = 0.75f; // the game's frustum half extents (tangents); tanVReal: what the picture shows
            float farClip = 400.0f;
            float aspect = 4.0f / 3.0f;
            float player[3] = {0, 0, 0};
            bool havePlayer = false;
            bool valid = false;
        } g_view;

        void entityPos(uint32_t e, float out[3])
        {
            const uint32_t m = rd32(e + 0x14u) & 0x1FFFFFFFu;
            const uint32_t p = (m && inRam(m, 0x40)) ? m + 0x30u : e + 4u;
            for (int i = 0; i < 3; ++i)
                out[i] = rdf(p + 4u * static_cast<uint32_t>(i));
        }

        float lodMult() { const float l = rdf(kLodDistMult); return (l > 0.05f && l < 50.0f) ? l : 1.0f; }
        // distance beyond which a vehicle is not drawn (its model's draw distance x LODDistMultiplier, far clip), plus a margin
        float vehVisRange()
        {
            return std::min(g_visBase * lodMult(), g_view.farClip + 5.0f);
        }

        void loadView(float genBase)
        {
            View &v = g_view;
            for (int i = 0; i < 3; ++i)
            {
                v.right[i] = rdf(kCamMatrix + 4u * i);
                v.fwd[i] = rdf(kCamMatrix + 0x10u + 4u * i);
                v.up[i] = rdf(kCamMatrix + 0x20u + 4u * i);
                v.pos[i] = rdf(kCamMatrix + 0x30u + 4u * i);
            }
            const float fovDeg = genBase > 0.05f ? 70.0f / genBase : 70.0f;
            const float aspect = rdf(kDrawAspect);
            v.aspect = (aspect > 0.5f && aspect < 8.0f) ? aspect : 4.0f / 3.0f;
            const float tanFov = std::tan(fovDeg * 0.5f * 3.14159265f / 180.0f);
            float sx = 1.0f, sy = 1.0f; // [sa] the view widened to the picture (sa_display.cpp: Hor+ / Vert+)
            display::viewScale(sx, sy);
            v.tanH = tanFov * sx;
            v.tanVReal = tanFov / (v.aspect * sy);
            // the game's planes are square (measured: x and z planes both 70 degrees at aspect 16:9), a superset of the picture;
            // sa_display.cpp widens them to max(w, 1 / w) times
            v.tanV = tanFov * std::max(sx, 1.0f / sy);
            const float far = rdf(kDrawFarClip);
            v.farClip = (far > 50.0f && far < 20000.0f) ? far : 400.0f;
            const uint32_t pl = rd32(kPlayerPed) & 0x1FFFFFFFu;
            v.havePlayer = pl && inRam(pl, 0x20);
            if (v.havePlayer)
                entityPos(pl, v.player);
            v.valid = std::isfinite(v.pos[0]) && std::isfinite(v.fwd[0]);
        }

        // In the camera's view (frustum widened by `marginDeg` and the sphere's radius), within the far clip.
        // wide = false: the game's frustum as is (no margin) - the ground truth for what is on the screen.
        bool inView(const float p[3], float radius, float marginDeg, float &dist, bool realVertical = false)
        {
            const View &v = g_view;
            float r[3], x, y, z;
            camview::toCamera(v, p, r, x, y, z); // src/game/sa_camview.h
            dist = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
            if (y + radius <= 0.2f)
                return false;
            if (y - radius > v.farClip)
                return false;
            // sphere against the four side planes, exactly: a plane through the camera at half angle theta has the signed
            // distance |x| cos(theta) - y sin(theta); the sphere is inside while that is <= radius
            const float m = marginDeg * 3.14159265f / 180.0f;
            const float th = std::atan(v.tanH) + m, tv = std::atan(realVertical ? v.tanVReal : v.tanV) + m;
            if (th >= 1.5f || tv >= 1.5f) // wider than ~86 degrees: everything in front is in view
                return y > -radius;
            return std::fabs(x) * std::cos(th) - y * std::sin(th) <= radius && std::fabs(z) * std::cos(tv) - y * std::sin(tv) <= radius;
        }

        // one ray from the camera: 1 clear, 0 blocked, -1 unknown
        int ray(const float to[3])
        {
            if (!g_line)
                return -1;
            const auto t0 = std::chrono::steady_clock::now();
            const int r = g_line(g_view.pos, to);
            g_losUs += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
            ++g_losCalls;
            g_losBlocked += r == 0 ? 1u : 0u;
            g_losUnknown += r < 0 ? 1u : 0u;
            return r;
        }
        // true when the map hides the point (vehicle: k = 0, ped: k = 1) from the camera: both rays blocked
        bool occluded(int k, const float p[3])
        {
            if (!g_occlude || (g_off & 128) || !g_view.valid)
                return false;
            const float lo = k == 0 ? 0.3f : 0.0f, hi = k == 0 ? 1.4f : 0.7f;
            const float a[3] = {p[0], p[1], p[2] + lo};
            if (ray(a) != 0)
                return false;
            const float b[3] = {p[0], p[1], p[2] + hi};
            return ray(b) == 0;
        }

        // ---- pools ----
        struct Pool
        {
            uint32_t objs = 0, flags = 0, esize = 0;
            int n = 0;
        };
        bool poolOf(uint32_t ptrAddr, uint32_t esize, Pool &p)
        {
            const uint32_t pool = rd32(ptrAddr) & 0x1FFFFFFFu;
            if (!pool || !inRam(pool, 0x14))
                return false;
            p.objs = rd32(pool) & 0x1FFFFFFFu;
            p.flags = rd32(pool + 4u) & 0x1FFFFFFFu;
            p.n = static_cast<int>(rd32(pool + 8u));
            p.esize = esize;
            return p.n > 0 && p.n <= 512 && inRam(p.flags, static_cast<uint32_t>(p.n)) &&
                   inRam(p.objs, static_cast<uint32_t>(p.n) * esize);
        }
        bool slotUsed(const Pool &p, int i) { return !(g_ram[p.flags + static_cast<uint32_t>(i)] & 0x80u); }
        uint32_t slotAddr(const Pool &p, int i) { return p.objs + static_cast<uint32_t>(i) * p.esize; }

        // ---- tracked entities / statistics ----
        struct Tracked
        {
            bool alive = false;
            uint8_t ref = 0;
            float pos[3] = {0, 0, 0};
            float firstDist = 0;
            uint16_t model = 0;
            uint8_t source = 0; // 0 none, 1 CarGen, 2 PedGen, 3 occupant of a generated car
            uint32_t spawnFrame = 0, lastDrawn = 0; // lastDrawn: last frame the entity was in the renderer's visible lists (0 = never)
            uint32_t lastView = 0; // last frame it was inside the widened view (removal waits kHoldFrames after that)
            bool pending = false; // created but not placed yet (position still the origin): accounted once it is
            uint8_t removedBy = 0; // 1 PossiblyRemoveVehicle, 2 ManagePed
            float pos0[3] = {0, 0, 0}; // where it was created (heading check)
            uint8_t headChecks = 0; // generator cars: heading vs velocity logged at +1 / +30 / +90 frames
            float fwd[2] = {0, 0};  // [sa] heading watch: last frame's forward axis (x, y) of the vehicle's matrix
            uint16_t backRun = 0;   // frames in a row it moved against its forward axis
            float prev[3] = {0, 0, 0}; // position last frame (heading watch)
            bool headInit = false;
            uint16_t traceLeft = 0; // frames still traced to the log after a snap (heading watch)
            struct HeadSample
            {
                uint32_t frame;
                int16_t head, travel;
                float step, pd;
                uint8_t status;
            } hist[48] = {};
            uint8_t histAt = 0;
            uint32_t losFrame = 0; // [sa] occlusion cache: frame of the last line-of-sight test, and its answer
            bool losHidden = false;
        };
        // [sa] heading watch (vehicles): a heading that turns more than ~120 degrees in one frame (a snap), and frames a moving car
        // travels against its own forward axis (drawn driving backwards), by distance from the camera (kRings)
        struct HeadWatch
        {
            uint32_t snaps[5] = {0}, snapsFar = 0, backStarts[5] = {0}, backStartsFar = 0, backFrames = 0, movingFrames = 0;
        } g_head;
        void resetHead(Tracked &t)
        {
            t.headInit = false, t.backRun = 0, t.traceLeft = 0, t.histAt = 0;
            for (auto &h : t.hist)
                h.frame = 0;
        }
        constexpr int kMaxSlots = 512;
        Tracked g_veh[kMaxSlots], g_ped[kMaxSlots];

        constexpr float kRings[5] = {30.0f, 60.0f, 100.0f, 150.0f, 250.0f};
        struct Kind
        {
            uint32_t spawns = 0, despawns = 0;
            // by source: generator spawns / removals by the game's removal code vs others
            uint32_t genSpawns = 0, remByGame = 0, otherSpawns = 0, otherDespawns = 0;
            uint32_t spawnViewNarrow[5] = {0}, spawnViewWide[5] = {0}; // in view and within kRings[i]
            uint32_t despawnViewNarrow[5] = {0}, despawnViewWide[5] = {0};
            uint32_t genSpawnViewNarrow[5] = {0}, genSpawnViewWide[5] = {0};
            uint32_t remViewNarrow[5] = {0}, remViewWide[5] = {0};
            uint32_t overlaps = 0;       // spawned within the overlap distance of another entity of the kind
            uint32_t closeSpawns = 0;    // generator spawn within 22 units of the player
            double distSum = 0;
            uint32_t distN = 0;
            uint32_t popIn[5] = {0}, popOut[5] = {0}; // generator spawns first drawn within 12 frames / removals within 3 frames of last being drawn, by distance ring
            uint32_t drawnHist[9] = {0};             // entity-frames in the visible lists by distance from the camera (50 units wide, the last open)
            float maxDrawn = 0;
            uint32_t phantoms = 0;       // created and removed again before ever being placed
            uint32_t rejectedView = 0, rejectedOverlap = 0, rejectedClose = 0, deferred = 0, acceptedHidden = 0;
            // [sa] generator spawns by what the player could see: in the picture and in sight / in the picture but behind the map
            // (line of sight blocked) / in front of the camera but outside the picture / behind the camera; acceptedOccluded: spawns
            // the policy let through because the line of sight was blocked; removals by the game's code in the picture and in sight
            uint32_t genSeen = 0, genOccluded = 0, genFrontOut = 0, genBehind = 0, acceptedOccluded = 0, remSeen = 0, remOccluded = 0;
        } g_k[2]; // 0 vehicles, 1 peds
        std::mutex g_mu;
        uint32_t g_frames = 0;
        uint32_t g_gameOnScreenAtSpawn[2][2] = {{0}}; // [gameSaid][oursSaid] at the car-spawn site
        uint32_t g_validate[2][2][2] = {{{0}}};       // [car removal site 0 / ped removal site 1][game][our narrow cone]

        struct Event
        {
            uint32_t frame;
            char kind;   // V / P
            char what;   // S spawn, D despawn, R deferred removal, X rejected spawn
            uint8_t src; // source / remover
            uint16_t model;
            float dist, playerDist;
            bool vn, vw; // in view (narrow, wide)
            float cx = 0, cy = 0, cz = 0; // position in the camera's frame (right, forward, up)
        };
        std::deque<Event> g_log;
        FILE *g_logFile = nullptr;
        void pushEvent(const Event &e)
        {
            g_log.push_back(e);
            if (g_log.size() > 600)
                g_log.pop_front();
            if (g_logFile)
            {
                std::fprintf(g_logFile, "%u %c%c src=%u model=%u d=%.1f pd=%.1f view=%d/%d cam=%.1f,%.1f,%.1f\n", e.frame, e.kind, e.what, e.src,
                             e.model, e.dist, e.playerDist, e.vn ? 1 : 0, e.vw ? 1 : 0, e.cx, e.cy, e.cz);
                std::fflush(g_logFile);
            }
        }

        float playerDist(const float p[3])
        {
            if (!g_view.havePlayer)
                return -1.0f;
            const float dx = p[0] - g_view.player[0], dy = p[1] - g_view.player[1], dz = p[2] - g_view.player[2];
            return std::sqrt(dx * dx + dy * dy + dz * dz);
        }

        // count a spawn or despawn of kind k at p
        uint32_t g_lastDrawnOfGone = 0; // set by the caller before accounting a despawn
        void account(int k, bool spawn, int src, uint16_t model, const float p[3], uint8_t by)
        {
            Kind &K = g_k[k];
            if (!spawn && g_lastDrawnOfGone && g_frames - g_lastDrawnOfGone <= 3)
            {
                float cd = 0;
                inView(p, 1.0f, 0.0f, cd);
                for (int i = 0; i < 5; ++i)
                    if (cd <= kRings[i])
                        ++K.popOut[i];
            }
            float d = 0;
            const float rad = k == 0 ? 3.0f : 0.6f;
            const bool vn = inView(p, rad, 0.0f, d, true); // the picture itself
            const bool vw = inView(p, rad, g_margin, d);   // the game's planes + margin
            const float pd = playerDist(p);
            if (spawn)
            {
                ++K.spawns;
                const bool gen = src == 1 || src == 2;
                if (gen)
                    ++K.genSpawns;
                else
                    ++K.otherSpawns;
                K.distSum += d;
                ++K.distN;
                for (int i = 0; i < 5; ++i)
                {
                    if (vn && d <= kRings[i])
                    {
                        ++K.spawnViewNarrow[i];
                        if (gen)
                            ++K.genSpawnViewNarrow[i];
                    }
                    if (vw && d <= kRings[i])
                    {
                        ++K.spawnViewWide[i];
                        if (gen)
                            ++K.genSpawnViewWide[i];
                    }
                }
                if (gen && pd >= 0 && pd < g_nearGuard)
                    ++K.closeSpawns;
                if (gen)
                {
                    float cr[3], cx, cy, cz;
                    camview::toCamera(g_view, p, cr, cx, cy, cz);
                    if (vn)
                        ++(occluded(k, p) ? K.genOccluded : K.genSeen);
                    else
                        ++(cy > 0 ? K.genFrontOut : K.genBehind);
                }
            }
            else
            {
                ++K.despawns;
                if (by)
                    ++K.remByGame;
                if (by && vn)
                    ++(occluded(k, p) ? K.remOccluded : K.remSeen);
                else
                    ++K.otherDespawns;
                for (int i = 0; i < 5; ++i)
                {
                    if (vn && d <= kRings[i])
                    {
                        ++K.despawnViewNarrow[i];
                        if (by)
                            ++K.remViewNarrow[i];
                    }
                    if (vw && d <= kRings[i])
                    {
                        ++K.despawnViewWide[i];
                        if (by)
                            ++K.remViewWide[i];
                    }
                }
            }
            Event ev{g_frames, k == 0 ? 'V' : 'P', spawn ? 'S' : 'D', static_cast<uint8_t>(spawn ? src : by), model, d, pd, vn, vw};
            {
                const View &v = g_view;
                const float r[3] = {p[0] - v.pos[0], p[1] - v.pos[1], p[2] - v.pos[2]};
                ev.cx = r[0] * v.right[0] + r[1] * v.right[1] + r[2] * v.right[2];
                ev.cy = r[0] * v.fwd[0] + r[1] * v.fwd[1] + r[2] * v.fwd[2];
                ev.cz = r[0] * v.up[0] + r[1] * v.up[1] + r[2] * v.up[2];
            }
            pushEvent(ev);
        }

        bool occludedCached(int k, Tracked &t, const float p[3])
        {
            if (t.losFrame && g_frames - t.losFrame < kLosCacheFrames)
                return t.losHidden;
            t.losFrame = g_frames;
            t.losHidden = occluded(k, p);
            return t.losHidden;
        }

        int overlapCount(int k, uint32_t self, const float p[3])
        {
            Pool pool;
            if (!poolOf(k == 0 ? kVehPoolPtr : kPedPoolPtr, k == 0 ? kVehSize : kPedSize, pool))
                return 0;
            const float lim = k == 0 ? g_overlapCar : g_overlapPed;
            int n = 0;
            for (int i = 0; i < pool.n; ++i)
            {
                if (!slotUsed(pool, i))
                    continue;
                const uint32_t e = slotAddr(pool, i);
                if (e == self)
                    continue;
                float q[3];
                entityPos(e, q);
                const float dx = q[0] - p[0], dy = q[1] - p[1], dz = q[2] - p[2];
                if (std::fabs(dz) < 3.0f && dx * dx + dy * dy < lim * lim)
                    ++n;
            }
            return n;
        }

        // [sa] heading watch of one vehicle (frame(), policy on or off): snaps of the forward axis and travel against it
        void headWatch(Tracked &t, uint32_t e, const float q[3])
        {
            const int slot = static_cast<int>(&t - g_veh);
            const uint32_t m = rd32(e + 0x14u) & 0x1FFFFFFFu; // CPlaceable::m_matrix
            if (!m || !inRam(m, 0x40))
                return;
            float fx = rdf(m + 0x10u), fy = rdf(m + 0x14u);
            const float fl = std::sqrt(fx * fx + fy * fy);
            if (!(fl > 0.2f))
                return;
            fx /= fl, fy /= fl;
            const float dx = q[0] - t.prev[0], dy = q[1] - t.prev[1];
            const bool had = t.headInit;
            t.prev[0] = q[0], t.prev[1] = q[1], t.prev[2] = q[2];
            const float pfx = t.fwd[0], pfy = t.fwd[1];
            t.fwd[0] = fx, t.fwd[1] = fy;
            t.headInit = true;
            if (!had)
                return;
            float cd = 0;
            inView(q, 1.0f, 0.0f, cd);
            const float pd = playerDist(q);
            const uint8_t status = g_ram[(e + 0x36u) & sa_guest::kKsegMask];
            const float dl = std::sqrt(dx * dx + dy * dy);
            const bool jump = dl > 8.0f; // teleported / placed: not a heading change
            if (g_logFile)
            {
                t.hist[t.histAt] = {g_frames, static_cast<int16_t>(std::atan2(fy, fx) * 57.2958f), static_cast<int16_t>(std::atan2(dy, dx) * 57.2958f), dl, pd, status};
                t.histAt = static_cast<uint8_t>((t.histAt + 1) % 48);
            }
            if (g_logFile && t.traceLeft)
            {
                --t.traceLeft;
                const float ms[3] = {rdf(e + 0x44u), rdf(e + 0x48u), rdf(e + 0x4Cu)};
                std::fprintf(g_logFile, "%u VTRACE slot=%d model=%u head=%.0f travel=%.0f step=%.3f ms=%.3f,%.3f status=%02x pd=%.1f\n", g_frames, slot, t.model,
                             std::atan2(fy, fx) * 57.2958f, std::atan2(dy, dx) * 57.2958f, dl, ms[0], ms[1], status, pd);
            }
            if (!jump && fx * pfx + fy * pfy < -0.5f)
            {
                if (g_logFile && !t.traceLeft)
                    for (int i = 0; i < 48; ++i)
                    {
                        const auto &h = t.hist[(t.histAt + i) % 48];
                        if (h.frame)
                            std::fprintf(g_logFile, "%u VPRE slot=%d head=%d travel=%d step=%.3f status=%02x pd=%.1f\n", h.frame, slot, h.head, h.travel, h.step, h.status, h.pd);
                    }
                t.traceLeft = 360;
                int ring = -1;
                for (int i = 0; i < 5 && ring < 0; ++i)
                    if (pd <= kRings[i])
                        ring = i;
                for (int i = 0; i < 5; ++i)
                    if (pd <= kRings[i])
                        ++g_head.snaps[i];
                if (ring < 0)
                    ++g_head.snapsFar;
                if (g_logFile)
                {
                    std::fprintf(g_logFile, "%u VSNAP slot=%d model=%u pd=%.1f cd=%.1f step=%.3f status=%02x dot=%.2f backrun=%u ped=%d\n", g_frames, slot, t.model, pd, cd, dl,
                                 status, fx * pfx + fy * pfy, t.backRun, rd32(e + 0x468u) ? 1 : 0);
                    std::fflush(g_logFile);
                }
            }
            if (jump || dl < 0.02f) // standing (or placed): no travel direction
            {
                t.backRun = 0;
                return;
            }
            ++g_head.movingFrames;
            const float along = (fx * dx + fy * dy) / dl;
            if (along < -0.7f)
            {
                ++g_head.backFrames;
                if (t.backRun++ == 0)
                {
                    for (int i = 0; i < 5; ++i)
                        if (pd <= kRings[i])
                            ++g_head.backStarts[i];
                    if (pd > kRings[4])
                        ++g_head.backStartsFar;
                    if (g_logFile)
                    {
                        std::fprintf(g_logFile, "%u VBACK model=%u pd=%.1f cd=%.1f step=%.3f status=%02x\n", g_frames, t.model, pd, cd, dl, status);
                        std::fflush(g_logFile);
                    }
                }
            }
            else if (along > 0.7f)
            {
                if (t.backRun && g_logFile)
                {
                    std::fprintf(g_logFile, "%u VBACKEND model=%u frames=%u pd=%.1f status=%02x\n", g_frames, t.model, t.backRun, pd, status);
                    std::fflush(g_logFile);
                }
                t.backRun = 0;
            }
        }

        // flags snapshots for begin()/end()
        std::vector<uint8_t> g_snapVeh, g_snapPed;
        Source g_src = Source::None;
        bool g_genTouched = false; // a car was rejected at the spawn site: GenerationDistMultiplier is lowered

        void snapshot(int k, std::vector<uint8_t> &out)
        {
            Pool pool;
            out.clear();
            if (!poolOf(k == 0 ? kVehPoolPtr : kPedPoolPtr, k == 0 ? kVehSize : kPedSize, pool))
                return;
            out.assign(g_ram + pool.flags, g_ram + pool.flags + pool.n);
        }
    } // namespace

    void init(uint8_t *rdram, uint32_t ramSize, void (*setGen)(float))
    {
        g_setGen = setGen;
        g_ram = rdram;
        g_ramSize = ramSize;
        if (sa_env::off("SA_REALISTIC_SPAWN"))
            g_policy.store(false);
        if (const auto e = sa_env::optDouble("SA_SPAWN_TP_GRACE"))
            g_graceSecs = std::clamp(static_cast<float>(*e), 0.0f, 120.0f);
        if (const auto e = sa_env::optInt("SA_SPAWN_OFF"))
            g_off = *e;
        if (const auto e = sa_env::optInt("SA_PED_TAKEBACK"))
            g_takeback = std::clamp(*e, 0, 3);
        if (sa_env::off("SA_SPAWN_AHEAD"))
            g_ahead = false;
        if (sa_env::off("SA_SPAWN_OCCLUDE"))
            g_occlude = false;
        if (const auto e = sa_env::optDouble("SA_SPAWN_AHEAD_FRAC"))
            g_aheadFrac = std::clamp(static_cast<float>(*e), 0.3f, 2.0f);
        if (sa_env::is1("SA_SPAWN_LEARN"))
            g_learnVis = true;
        if (sa_env::is1("SA_SPAWN_BOOST"))
            g_boost = true;
        if (sa_env::off("SA_SPAWN_CLOSE"))
            g_closeHidden = false;
        if (const auto e = sa_env::optDouble("SA_SPAWN_CLOSE_MIN"))
            g_closeMin = std::clamp(static_cast<float>(*e), 5.0f, 70.0f);
        if (const auto e = sa_env::optDouble("SA_SPAWN_STARVE"))
            g_starveSecs = std::clamp(static_cast<float>(*e), 0.0f, 600.0f);
        if (const auto e = sa_env::optDouble("SA_SPAWN_STARVE_FRAC"))
            g_starveFrac = std::clamp(static_cast<float>(*e), 0.3f, 1.0f);
        if (const auto e = sa_env::optDouble("SA_SPAWN_MIN"))
            g_minSpawn = std::clamp(static_cast<float>(*e), 0.0f, 200.0f);
        if (const auto e = sa_env::optDouble("SA_SPAWN_HIDE_MARGIN"))
            g_hideMargin = std::clamp(static_cast<float>(*e), 0.0f, 60.0f);
        if (const auto e = sa_env::optDouble("SA_SPAWN_VISBASE"))
            g_visBase = std::clamp(static_cast<float>(*e), 20.0f, 400.0f);
        if (sa_env::isSet("SA_SPAWN_MARGIN"))
            g_margin = std::clamp(static_cast<float>(sa_env::doubleOr("SA_SPAWN_MARGIN", 0.0)), 0.0f, 60.0f);
        if (const char *e = sa_env::nonEmpty("SA_POPWATCH_LOG"))
            g_logFile = std::fopen(e, "w");
    }

    void setRealistic(bool on) { g_policy.store(on); }
    void setLineTest(LineTest fn) { g_line = fn; }
    bool realistic() { return g_policy.load(); }

    namespace
    {
        // ---- test aid: the player's vehicle on a route (like the debug rig's cruise, which SA does not run) ----
        struct Drive
        {
            std::vector<float> x, y, z, s;
            float speed = 0, at = 0;
            bool active = false;
        } g_drive;

        void drivePoint(float d, float &x, float &y, float &z)
        {
            const Drive &c = g_drive;
            const size_t n = c.s.size();
            d = std::max(0.0f, d);
            const size_t i = std::min<size_t>(n - 1, static_cast<size_t>(std::upper_bound(c.s.begin(), c.s.end(), d) - c.s.begin()));
            if (i == 0)
            {
                x = c.x[0], y = c.y[0], z = c.z[0];
                return;
            }
            const float len = c.s[i] - c.s[i - 1], t = len > 0.0f ? std::min(1.0f, (d - c.s[i - 1]) / len) : 0.0f;
            x = c.x[i - 1] + (c.x[i] - c.x[i - 1]) * t;
            y = c.y[i - 1] + (c.y[i] - c.y[i - 1]) * t;
            z = c.z[i - 1] + (c.z[i] - c.z[i - 1]) * t;
        }

        void driveFrame()
        {
            Drive &c = g_drive;
            if (!c.active)
                return;
            const uint32_t ped = rd32(kPlayerPed) & 0x1FFFFFFFu;
            const uint32_t veh = ped ? rd32(ped + kPedVehicle) & 0x1FFFFFFFu : 0; // CPed: the vehicle it is in
            if (!veh || !inRam(veh, 0x200))
                return;
            const float step = std::clamp(rdf(kTimeStep), 0.0f, 3.0f); // CTimer::ms_fTimeStep (1/50 s)
            const float total = c.s.back();
            c.at = std::fmod(c.at + c.speed * step / 50.0f, total);
            float x, y, z, ax, ay, az;
            drivePoint(c.at, x, y, z);
            drivePoint(std::fmod(c.at + 8.0f, total), ax, ay, az);
            float fx = ax - x, fy = ay - y, fz = az - z;
            const float fl = std::sqrt(fx * fx + fy * fy + fz * fz);
            if (fl < 1e-3f)
                return;
            fx /= fl, fy /= fl, fz /= fl;
            const float hl = std::sqrt(fx * fx + fy * fy);
            const float rx = hl > 1e-4f ? fy / hl : 1.0f, ry = hl > 1e-4f ? -fx / hl : 0.0f;
            const float ux = ry * fz, uy = -rx * fz, uz = rx * fy - ry * fx;
            const float m[16] = {rx, ry, 0, 0, fx, fy, fz, 0, ux, uy, uz, 0, x, y, z + 0.05f, 1};
            const uint32_t mat = rd32(veh + 0x14u) & 0x1FFFFFFFu;
            if (!mat || !inRam(mat, 0x40))
                return;
            for (int i = 0; i < 15; ++i)
                if ((i & 3) != 3)
                    std::memcpy(g_ram + mat + static_cast<uint32_t>(i) * 4u, &m[i], 4);
            const float v = c.speed / 50.0f, mv[3] = {fx * v, fy * v, fz * v};
            if (inRam(veh + kEntMoveSpeed, sizeof(mv)))
                std::memcpy(g_ram + veh + kEntMoveSpeed, mv, sizeof(mv)); // CPhysical move speed
        }
    } // namespace

    const char *driveStart(const char *routeFile, float speed)
    {
        std::ifstream f(routeFile);
        if (!f)
            return "error cannot read the route";
        Drive c;
        float px, py, pz;
        while (f >> px >> py >> pz)
        {
            if (!c.x.empty())
            {
                const float dx = px - c.x.back(), dy = py - c.y.back(), dz = pz - c.z.back();
                const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (d < 0.25f)
                    continue;
                c.s.push_back(c.s.back() + d);
            }
            else
                c.s.push_back(0.0f);
            c.x.push_back(px), c.y.push_back(py), c.z.push_back(pz);
        }
        if (c.x.size() < 2 || speed <= 0.0f)
            return "error the route needs two points or more and a speed";
        c.speed = speed;
        c.active = true;
        std::lock_guard<std::mutex> lock(g_mu);
        g_drive = std::move(c);
        return "ok driving";
    }

    void driveStop()
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_drive.active = false;
    }

    void frame(float genBase)
    {
        std::lock_guard<std::mutex> lock(g_mu);
        ++g_frames;
        driveFrame();
        {
            float step = rdf(kTimeStep);
            if (!(step > 0.05f && step <= 3.0f)) // unreadable / paused: fail open, one reference step per frame (never starve generation)
                step = kRefStep;
            g_acc[0] = std::min(g_acc[0] + step, 4.0f * kRefStep);
            g_acc[1] = std::min(g_acc[1] + 2.0f * step, 8.0f * kRefStep);
            g_gameMs += step * 20.0f;
        }
        g_lastGenBase = genBase;
        loadView(genBase);
        if (!g_view.valid)
            return;
        if (g_view.havePlayer)
        {
            const float dx = g_view.player[0] - g_prevPlayer[0], dy = g_view.player[1] - g_prevPlayer[1], dz = g_view.player[2] - g_prevPlayer[2];
            if (g_havePrevPlayer && g_graceSecs > 0 && dx * dx + dy * dy + dz * dz > 50.0f * 50.0f)
            {
                g_graceUntilMs = g_gameMs + 1000.0 * g_graceSecs;
                g_pedKill.clear(), g_pedKillFrame.clear(), g_pedKillRef.clear();
            }
            std::memcpy(g_prevPlayer, g_view.player, sizeof(g_prevPlayer));
            g_havePrevPlayer = true;
        }
        g_grace.store(g_gameMs < g_graceUntilMs);
        if (g_line && g_occlude && g_frames % 30 == 0 && g_view.havePlayer)
        {
            const float pl[3] = {g_view.player[0], g_view.player[1], g_view.player[2] + 0.5f};
            const float ah[3] = {g_view.pos[0] + 8.0f * g_view.fwd[0], g_view.pos[1] + 8.0f * g_view.fwd[1], g_view.pos[2] + 8.0f * g_view.fwd[2]};
            const int r0 = ray(pl), r1 = ray(ah);
            ++g_losCheck[0][r0 == 1 ? 0 : r0 == 0 ? 1 : 2];
            ++g_losCheck[1][r1 == 1 ? 0 : r1 == 0 ? 1 : 2];
        }
        // what the renderer drew last frame: the entities in its two visible lists
        static std::vector<uint32_t> drawn;
        drawn.clear();
        for (int l = 0; l < 2; ++l)
        {
            const int cnt = static_cast<int>(rd32(l == 0 ? kNumVisible : kNumVisibleLods));
            const uint32_t base = l == 0 ? kVisibleList : kVisibleLodList;
            const int cap = static_cast<int>(l == 0 ? kVisibleCap : kVisibleLodCap);
            for (int i = 0; i < cnt && i < cap; ++i)
                drawn.push_back(rd32(base + 4u * static_cast<uint32_t>(i)) & 0x1FFFFFFFu);
        }
        std::sort(drawn.begin(), drawn.end());
        for (int k = 0; k < 2; ++k)
        {
            Pool pool;
            if (!poolOf(k == 0 ? kVehPoolPtr : kPedPoolPtr, k == 0 ? kVehSize : kPedSize, pool))
                continue;
            Tracked *T = k == 0 ? g_veh : g_ped;
            const int n = std::min(pool.n, kMaxSlots);
            for (int i = 0; i < n; ++i)
            {
                Tracked &t = T[i];
                const bool used = slotUsed(pool, i);
                const uint8_t ref = g_ram[pool.flags + static_cast<uint32_t>(i)] & 0x7Fu;
                const uint32_t e = slotAddr(pool, i);
                if (t.alive && (!used || t.ref != ref)) // gone (or the slot was reused within a frame)
                {
                    if (t.pending)
                        ++g_k[k].phantoms;
                    else
                    {
                        g_lastDrawnOfGone = t.lastDrawn;
                        account(k, false, 0, t.model, t.pos, t.removedBy);
                        g_lastDrawnOfGone = 0;
                    }
                    t.alive = false;
                }
                if (used && !t.alive) // new entity not seen by a creation hook
                {
                    t.alive = true;
                    t.ref = ref;
                    t.source = 0;
                    t.removedBy = 0;
                    t.pending = true;
                    resetHead(t);
                    t.model = static_cast<uint16_t>(rd32(e + 0x20u) >> 16);
                }
                if (used)
                {
                    float q[3];
                    entityPos(e, q);
                    if (t.pending)
                    {
                        if (std::fabs(q[0]) + std::fabs(q[1]) < 1.0f)
                            continue; // not placed yet
                        std::memcpy(t.pos, q, sizeof(q));
                        t.pending = false;
                        t.headChecks = 0;
                        std::memcpy(t.pos0, q, sizeof(q));
                        t.lastView = g_frames;
                        t.spawnFrame = g_frames;
                        t.lastDrawn = 0;
                        if (k == 0 || t.source != 3)
                            if (overlapCount(k, e, t.pos) > 0 && t.source != 0)
                                ++g_k[k].overlaps;
                        if (k == 1 && t.source == 2 && policyOn() && !(g_off & 8) && g_view.valid)
                        {
                            float dd2;
                            const bool vis = inView(t.pos, 1.0f, g_spawnMargin, dd2, true) && !occluded(1, t.pos);
                            const float pd = playerDist(t.pos);
                            const bool near = pd >= 0 && pd < g_pedGuard2;
                            const bool ovl = overlapCount(1, e, t.pos) > 0;
                            if ((vis || near || ovl) && g_takeback != 0 && g_pedKill.size() < 16)
                            {
                                ++(vis ? g_k[1].rejectedView : near ? g_k[1].rejectedClose : g_k[1].rejectedOverlap);
                                g_pedKill.push_back(e);
                                g_pedKillFrame.push_back(g_frames);
                                g_pedKillRef.push_back(ref);
                                t.alive = false; // not counted: taken back
                                continue;
                            }
                        }
                        account(k, true, t.source, t.model, t.pos, 0);
                    }
                    else
                        std::memcpy(t.pos, q, sizeof(q));
                    if (k == 0 && !t.pending && t.source == 1 && g_logFile && t.headChecks < 3)
                    {
                        const uint32_t due[3] = {1, 30, 90};
                        if (g_frames - t.spawnFrame >= due[t.headChecks])
                        {
                            const uint32_t m = rd32(e + 0x14u) & 0x1FFFFFFFu;
                            if (m && inRam(m, 0x40))
                            {
                                const float fx = rdf(m + 0x10u), fy = rdf(m + 0x14u);
                                // far cars are moved along their path by the game without a move speed: use the displacement since creation
                                const float vx = q[0] - t.pos0[0], vy = q[1] - t.pos0[1];
                                const float sp = std::sqrt(vx * vx + vy * vy), fl = std::sqrt(fx * fx + fy * fy);
                                const float along = (sp > 0.5f && fl > 1e-4f) ? (fx * vx + fy * vy) / (sp * fl) : 0.0f;
                                // heading relative to the camera: +1 = same way as the camera looks (driving away from it)
                                const View &vw = g_view;
                                const float cf = (fx * vw.fwd[0] + fy * vw.fwd[1]) / std::max(1e-4f, fl * std::sqrt(vw.fwd[0] * vw.fwd[0] + vw.fwd[1] * vw.fwd[1]));
                                std::fprintf(g_logFile, "%u VH model=%u age=%u moved=%.2f along=%.2f camfwd=%.2f d=%.1f\n", g_frames, t.model,
                                             g_frames - t.spawnFrame, sp, along, cf, playerDist(t.pos));
                                std::fflush(g_logFile);
                            }
                            ++t.headChecks;
                        }
                    }
                    if (k == 0 && !t.pending)
                        headWatch(t, e, q);
                    float dd;
                    if (!t.pending && inView(t.pos, k == 0 ? 3.5f : 1.0f, g_margin, dd, true) && !occludedCached(k, t, t.pos))
                        t.lastView = g_frames;
                    if (!t.pending && std::binary_search(drawn.begin(), drawn.end(), e))
                    {
                        float cd = 0;
                        inView(t.pos, 1.0f, 0.0f, cd);
                        Kind &K = g_k[k];
                        K.drawnHist[std::min(8, static_cast<int>(cd / 50.0f))]++;
                        K.maxDrawn = std::max(K.maxDrawn, cd);
                        if (k == 0 && g_learnVis && g_frames - t.spawnFrame > 90 && g_view.farClip > 300.0f && cd < g_view.farClip * 0.9f) // not clipped by the far plane: the model's own limit
                            g_visBase = std::max(g_visBase, std::min(cd / lodMult(), 400.0f));
                        if (t.lastDrawn == 0 && t.source != 0 && g_frames - t.spawnFrame <= 12)
                            for (int i = 0; i < 5; ++i)
                                if (cd <= kRings[i])
                                    ++K.popIn[i];
                        t.lastDrawn = g_frames;
                    }
                }
            }
        }
    }

    void begin(Source s)
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_src = s;
        snapshot(0, g_snapVeh);
        snapshot(1, g_snapPed);
    }

    void end(Source s)
    {
        std::lock_guard<std::mutex> lock(g_mu);
        for (int k = 0; k < 2; ++k)
        {
            Pool pool;
            if (!poolOf(k == 0 ? kVehPoolPtr : kPedPoolPtr, k == 0 ? kVehSize : kPedSize, pool))
                continue;
            const std::vector<uint8_t> &snap = k == 0 ? g_snapVeh : g_snapPed;
            Tracked *T = k == 0 ? g_veh : g_ped;
            const int n = std::min<int>(pool.n, std::min<int>(kMaxSlots, static_cast<int>(snap.size())));
            for (int i = 0; i < n; ++i)
            {
                const bool wasUsed = !(snap[static_cast<size_t>(i)] & 0x80u);
                if (!slotUsed(pool, i) || (wasUsed && (snap[static_cast<size_t>(i)] & 0x7Fu) == (g_ram[pool.flags + static_cast<uint32_t>(i)] & 0x7Fu)))
                    continue;
                // created during the call: tagged here, accounted once it has a position (frame())
                Tracked &t = T[i];
                const uint32_t e = slotAddr(pool, i);
                if (t.alive && !t.pending)
                    account(k, false, 0, t.model, t.pos, t.removedBy);
                t.alive = true;
                t.pending = true;
                resetHead(t);
                t.ref = g_ram[pool.flags + static_cast<uint32_t>(i)] & 0x7Fu;
                t.removedBy = 0;
                t.model = static_cast<uint16_t>(rd32(e + 0x20u) >> 16);
                int src = static_cast<int>(s);
                if (s == Source::CarGen && k == 1)
                    src = 3; // driver / passenger of a generated car
                t.source = static_cast<uint8_t>(src);
            }
        }
        g_src = Source::None;
        (void)g_genTouched;
    }

    namespace
    {
        // slot of an entity in its pool, -1 when it is not one
        int slotOf(int k, uint32_t e)
        {
            Pool pool;
            if (!poolOf(k == 0 ? kVehPoolPtr : kPedPoolPtr, k == 0 ? kVehSize : kPedSize, pool) || e < pool.objs)
                return -1;
            const uint32_t off = e - pool.objs;
            if (off % pool.esize)
                return -1;
            const int i = static_cast<int>(off / pool.esize);
            return i < pool.n && i < kMaxSlots ? i : -1;
        }
    }

    namespace
    {
        float g_remPos[3];
        uint16_t g_remModel = 0;
    }

    void removalBegin(int kind, uint32_t entity, int by)
    {
        std::lock_guard<std::mutex> lock(g_mu);
        const uint32_t e = entity & 0x1FFFFFFFu;
        const int i = slotOf(kind, e);
        if (i >= 0)
            (kind == 0 ? g_veh : g_ped)[i].removedBy = static_cast<uint8_t>(by);
        entityPos(e, g_remPos);
        g_remModel = static_cast<uint16_t>(rd32(e + 0x20u) >> 16);
    }

    void removalEnd(int kind, uint32_t entity)
    {
        std::lock_guard<std::mutex> lock(g_mu);
        Pool pool;
        const int i = slotOf(kind, entity & 0x1FFFFFFFu);
        if (i < 0 || !poolOf(kind == 0 ? kVehPoolPtr : kPedPoolPtr, kind == 0 ? kVehSize : kPedSize, pool))
            return;
        Tracked &t = (kind == 0 ? g_veh : g_ped)[i];
        if (slotUsed(pool, i)) // still here: it was not removed
        {
            t.removedBy = 0;
            return;
        }
        // removed by the game's own code: counted now, with the position it had (frame() would see a vanished slot)
        if (t.alive)
        {
            if (t.pending)
                ++g_k[kind].phantoms;
            else
            {
                g_lastDrawnOfGone = t.lastDrawn;
                account(kind, false, 0, g_remModel, g_remPos, t.removedBy);
                g_lastDrawnOfGone = 0;
            }
            t.alive = false;
        }
    }

    namespace
    {
        // in the widened view now, or seen in it within the last kHoldFrames (the game's own test lags the camera)
        bool recentlyInView(int kind, uint32_t e, float radius)
        {
            float p[3], d;
            entityPos(e, p);
            const int i = slotOf(kind, e);
            if (inView(p, radius, g_margin, d, true))
            {
                if (i < 0)
                    return !occluded(kind, p);
                Tracked &t = (kind == 0 ? g_veh : g_ped)[i];
                if (!occludedCached(kind, t, p))
                    return true;
            }
            if (i < 0)
                return false;
            const Tracked &t = (kind == 0 ? g_veh : g_ped)[i];
            return t.alive && g_frames - t.lastView < kHoldFrames;
        }
    }

    bool deferVehicleRemoval(uint32_t vehicle)
    {
        if (!policyOn() || (g_off & 2))
            return false;
        std::lock_guard<std::mutex> lock(g_mu);
        if (!g_view.valid || !recentlyInView(0, vehicle & 0x1FFFFFFFu, 4.0f))
            return false;
        ++g_k[0].deferred;
        return true;
    }

    bool isJudgedSite(uint32_t ra) { return ra == kSiteCarSpawn || ra == kSitePedRemove || ra == kSiteCarRemove; }

    int onScreenOverride(uint32_t entity, uint32_t site, uint32_t gameAnswer)
    {
        if (!isJudgedSite(site))
            return -1;
        std::lock_guard<std::mutex> lock(g_mu);
        if (!g_view.valid)
            return -1;
        if (site == kSitePedRemove || site == kSiteCarRemove)
        {
            // validation: the game's answer against our narrow cone (the game's own frustum, no margin)
            const uint32_t e = entity & 0x1FFFFFFFu;
            float p[3], d;
            entityPos(e, p);
            const bool narrow = inView(p, site == kSitePedRemove ? 1.0f : 3.5f, 0.0f, d); // the game's own planes
            ++g_validate[site == kSitePedRemove ? 1 : 0][gameAnswer ? 1 : 0][narrow ? 1 : 0];
            static int dbg = 0;
            if (sa_env::isSet("SA_POPWATCH_DEBUG") && (gameAnswer ? 1 : 0) != (narrow ? 1 : 0) && dbg < 60)
            {
                ++dbg;
                float r[3], cx, cy, cz;
                camview::toCamera(g_view, p, r, cx, cy, cz); // src/game/sa_camview.h
                std::fprintf(stderr, "[popwatch-dbg] site=%s game=%u ours=%d cam(x,y,z)=%.1f %.1f %.1f x/y=%.2f z/y=%.2f d=%.0f\n",
                             site == kSitePedRemove ? "ped" : "car", gameAnswer, narrow ? 1 : 0, cx, cy, cz, cy != 0 ? cx / cy : 0.0f,
                             cy != 0 ? cz / cy : 0.0f, d);
            }
            if (site == kSiteCarRemove)
                return -1;
            int answer = gameAnswer ? 1 : 0;
            if (policyOn() && !(g_off & 4) && recentlyInView(1, e, 1.0f))
            {
                if (!answer)
                    ++g_k[1].deferred;
                answer = 1; // in view: the ped is only flagged, not removed
            }
            if (!answer)
            {
                const int i = slotOf(1, e);
                if (i >= 0)
                    g_ped[i].removedBy = 2;
            }
            return answer;
        }
        const uint32_t e = entity & 0x1FFFFFFFu;
        float p[3], d;
        entityPos(e, p);
        const bool vis = inView(p, 3.5f, g_spawnMargin, d, true); // the picture's shape (aspect), not the game's taller planes
        ++g_gameOnScreenAtSpawn[gameAnswer ? 1 : 0][vis ? 1 : 0];
        if (!policyOn())
            return -1;
        const float pd = playerDist(p);
        bool reject = false;
        if (g_off & 1)
            return -1;
        if (g_ahead && !(g_off & 32))
        {
            // Out of sight = outside the game's square frustum (a superset of the picture, corners of any aspect included) plus
            // g_hideMargin, or farther than any vehicle is drawn. Distances only (never time): the same at every frame rate.
            float dc;
            const bool coneFrustum = inView(p, 3.5f, g_hideMargin, dc, false);
            const bool occl = coneFrustum && occluded(0, p); // in the frustum but the map hides it: out of sight
            const bool cone = coneFrustum && !occl;
            const bool close = (pd >= 0 && pd < g_minSpawn) || dc < g_minSpawn;
            const bool starved = g_starveSecs > 0 && g_gameMs - g_lastKeepMs > 1000.0 * g_starveSecs;
            if (close && g_closeHidden && !cone && !(pd >= 0 && pd < g_closeMin) && dc >= g_closeMin && overlapCount(0, e, p) == 0)
            {
                ++g_closeKept;
                ++g_k[0].acceptedHidden;
                g_k[0].acceptedOccluded += occl ? 1u : 0u;
                g_lastKeepMs = g_gameMs;
                return 0; // out of sight and close: the game's own off-screen rule (kept within 45 units)
            }
            if (close)
            {
                g_lastClose[0] = pd, g_lastClose[1] = dc, g_lastClose[2] = d, g_lastClose[3] = p[0], g_lastClose[4] = p[1], g_lastClose[5] = g_view.pos[0], g_lastClose[6] = g_view.pos[1];
                ++g_k[0].rejectedClose;
                reject = true;
            }
            else if (cone && dc < (starved ? g_starveFrac : g_aheadFrac) * vehVisRange())
            {
                ++g_k[0].rejectedView;
                reject = true;
            }
            else if (overlapCount(0, e, p) > 0)
            {
                ++g_k[0].rejectedOverlap;
                reject = true;
            }
            else
            {
                ++g_k[0].acceptedHidden;
                g_k[0].acceptedOccluded += occl ? 1u : 0u;
                if (cone && starved && dc < g_aheadFrac * vehVisRange())
                    ++g_starveKept;
                g_lastKeepMs = g_gameMs;
                return 1; // hidden: judged as "on screen" so the game keeps it in its 100..120 x multiplier band (not only within 45 units)
            }
        }
        else if (vis && !occluded(0, p))
        {
            ++g_k[0].rejectedView;
            reject = true;
        }
        else if (pd >= 0 && pd < g_nearGuard)
        {
            ++g_k[0].rejectedClose;
            reject = true;
        }
        else if (overlapCount(0, e, p) > 0)
        {
            ++g_k[0].rejectedOverlap;
            reject = true;
        }
        if (!reject)
            return -1; // not ours to reject: the game's own answer stands (on screen in its taller frustum but outside the picture is kept at 100..120 x the multiplier; off screen within 45 units)
        if (g_setGen)
            g_setGen(0.001f); // the game's own distance test now fails: it deletes the car itself
        g_genTouched = true;
        return 1;
    }

    bool timeGate(int ch, float tries)
    {
        if (!policyOn() || (g_off & 16))
            return true;
        std::lock_guard<std::mutex> lock(g_mu);
        const float cost = kRefStep / std::clamp(tries, 1.0f, 4.0f);
        if (g_acc[ch] >= cost * 0.97f)
        {
            g_acc[ch] -= cost;
            ++g_gateRun[ch];
            return true;
        }
        ++g_gateSkip[ch];
        return false;
    }

    // Mode 3: ManagePed(ped) is asked from the game's own per-ped loop; "remove" for a queued ped makes the game's caller do the removal
    bool pedTakebackWanted(uint32_t ped)
    {
        if (g_takeback != 3)
            return false;
        std::lock_guard<std::mutex> lock(g_mu);
        const uint32_t e = ped & 0x1FFFFFFFu;
        for (size_t i = 0; i < g_pedKill.size(); ++i)
            if (g_pedKill[i] == e)
            {
                g_pedKill.erase(g_pedKill.begin() + static_cast<long>(i));
                g_pedKillFrame.erase(g_pedKillFrame.begin() + static_cast<long>(i));
                g_pedKillRef.erase(g_pedKillRef.begin() + static_cast<long>(i));
                return true;
            }
        // queued peds the loop never reached (gone or reused slots): dropped after 600 frames
        while (!g_pedKill.empty() && g_frames - g_pedKillFrame[0] > 600)
            g_pedKill.erase(g_pedKill.begin()), g_pedKillFrame.erase(g_pedKillFrame.begin()), g_pedKillRef.erase(g_pedKillRef.begin());
        return false;
    }

    int takePedKills(uint32_t *out, int n)
    {
        if (g_takeback == 3)
            return 0;
        std::lock_guard<std::mutex> lock(g_mu);
        int c = 0;
        if (g_takeback == 2)
        {
            Pool pool;
            const bool ok = poolOf(kPedPoolPtr, kPedSize, pool);
            size_t keep = 0;
            for (size_t i = 0; i < g_pedKill.size(); ++i)
            {
                const uint32_t e = g_pedKill[i];
                if (g_frames - g_pedKillFrame[i] < 3 && g_frames >= g_pedKillFrame[i])
                {
                    g_pedKill[keep] = e, g_pedKillFrame[keep] = g_pedKillFrame[i], g_pedKillRef[keep] = g_pedKillRef[i], ++keep;
                    continue; // not yet
                }
                const uint32_t idx = ok && e >= pool.objs ? (e - pool.objs) / kPedSize : 0xFFFFu;
                if (ok && idx < static_cast<uint32_t>(pool.n) && slotAddr(pool, static_cast<int>(idx)) == e &&
                    slotUsed(pool, static_cast<int>(idx)) && (g_ram[pool.flags + idx] & 0x7Fu) == g_pedKillRef[i] && c < n)
                    out[c++] = e;
            }
            g_pedKill.resize(keep), g_pedKillFrame.resize(keep), g_pedKillRef.resize(keep);
            return c;
        }
        for (; c < n && c < static_cast<int>(g_pedKill.size()); ++c)
            out[c] = g_pedKill[static_cast<size_t>(c)];
        g_pedKill.erase(g_pedKill.begin(), g_pedKill.begin() + c);
        g_pedKillFrame.erase(g_pedKillFrame.begin(), g_pedKillFrame.begin() + c);
        g_pedKillRef.erase(g_pedKillRef.begin(), g_pedKillRef.begin() + c);
        return c;
    }

    float carBandMultiplier(float cur)
    {
        if (!policyOn() || !g_ahead || !g_boost || (g_off & 64) || !g_view.valid)
            return cur;
        // the game keeps an on-screen car only between 100 and 120 x GenerationDistMultiplier from the player: lift the multiplier
        // (cars only: around GenerateOneRandomCar / PossiblyRemoveVehicle) so the band starts beyond the distance cars are drawn
        const float need = vehVisRange() * 1.10f / 100.0f;
        return std::min(std::max(cur, need), 12.0f);
    }

    bool carGenRejected()
    {
        std::lock_guard<std::mutex> lock(g_mu);
        const bool r = g_genTouched;
        g_genTouched = false;
        return r;
    }

    void resetStats()
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_k[0] = Kind{};
        g_k[1] = Kind{};
        g_head = HeadWatch{};
        g_losCalls = g_losBlocked = g_losUnknown = 0;
        std::memset(g_losCheck, 0, sizeof(g_losCheck));
        g_losUs = 0;
        g_log.clear();
        g_frames = 0;
        g_gameMs = 0;
        g_lastKeepMs = 0;
        g_closeKept = g_starveKept = 0;
        g_gateRun[0] = g_gateRun[1] = g_gateSkip[0] = g_gateSkip[1] = 0;
        std::memset(g_gameOnScreenAtSpawn, 0, sizeof(g_gameOnScreenAtSpawn));
        std::memset(g_validate, 0, sizeof(g_validate));
    }


    void statsLine(char *buf, int n)
    {
        std::lock_guard<std::mutex> lock(g_mu);
        std::string s = "ok policy=" + std::string(policyOn() ? "on" : "off") + " frames=" + std::to_string(g_frames);
        char t[256];
        std::snprintf(t, sizeof(t), " fov_tanH=%.3f aspect=%.3f far=%.0f lod=%.2f visbase=%.0f visrange=%.0f gen=%.0f", g_view.tanH, g_view.aspect, g_view.farClip,
                      lodMult(), g_visBase, vehVisRange(), g_lastGenBase);
        s += t;
        const char *name[2] = {"veh", "ped"};
        for (int k = 0; k < 2; ++k)
        {
            const Kind &K = g_k[k];
            std::snprintf(t, sizeof(t), " %s{spawn=%u gen=%u other=%u despawn=%u game_rm=%u other_rm=%u overlap=%u close=%u meand=%.0f", name[k],
                          K.spawns, K.genSpawns, K.otherSpawns, K.despawns, K.remByGame, K.otherDespawns, K.overlaps, K.closeSpawns,
                          K.distN ? K.distSum / K.distN : 0.0);
            s += t;
            auto arr = [&](const char *label, const uint32_t *a) {
                std::snprintf(t, sizeof(t), " %s=%u/%u/%u/%u/%u", label, a[0], a[1], a[2], a[3], a[4]);
                s += t;
            };
            arr("spawn_vis_narrow", K.spawnViewNarrow);
            arr("spawn_vis_wide", K.spawnViewWide);
            arr("gen_vis_narrow", K.genSpawnViewNarrow);
            arr("gen_vis_wide", K.genSpawnViewWide);
            arr("despawn_vis_narrow", K.despawnViewNarrow);
            arr("despawn_vis_wide", K.despawnViewWide);
            arr("rm_vis_narrow", K.remViewNarrow);
            arr("rm_vis_wide", K.remViewWide);
            arr("pop_in_drawn", K.popIn);
            arr("pop_out_drawn", K.popOut);
            std::snprintf(t, sizeof(t), " drawn_hist=%u/%u/%u/%u/%u/%u/%u/%u/%u max_drawn=%.0f", K.drawnHist[0], K.drawnHist[1], K.drawnHist[2], K.drawnHist[3],
                          K.drawnHist[4], K.drawnHist[5], K.drawnHist[6], K.drawnHist[7], K.drawnHist[8], K.maxDrawn);
            s += t;
            // gen_sight = generator spawns seen / in the picture but occluded / in front outside the picture / behind the camera;
            // rm_sight = removals by the game's code seen / occluded
            std::snprintf(t, sizeof(t), " gen_sight=%u/%u/%u/%u rm_sight=%u/%u occl_ok=%u", K.genSeen, K.genOccluded,
                          K.genFrontOut, K.genBehind, K.remSeen, K.remOccluded, K.acceptedOccluded);
            s += t;
            std::snprintf(t, sizeof(t), " phantom=%u rej=%u/%u/%u deferred=%u hidden_ok=%u}", K.phantoms, K.rejectedView, K.rejectedOverlap, K.rejectedClose, K.deferred, K.acceptedHidden);
            if (&K == &g_k[0])
            {
                char u[200];
                std::snprintf(u, sizeof(u), " lastclose{pd=%.0f dc=%.0f d=%.0f car=%.0f,%.0f cam=%.0f,%.0f}", g_lastClose[0], g_lastClose[1], g_lastClose[2], g_lastClose[3], g_lastClose[4], g_lastClose[5], g_lastClose[6]);
                s += u;
                std::snprintf(u, sizeof(u), " closekept=%u starvekept=%u", g_closeKept, g_starveKept);
                s += u;
            }
            s += t;
        }
        std::snprintf(t, sizeof(t), " head{snap=%u/%u/%u/%u/%u far=%u back_start=%u/%u/%u/%u/%u far=%u back_frames=%u moving_frames=%u}", g_head.snaps[0], g_head.snaps[1],
                      g_head.snaps[2], g_head.snaps[3], g_head.snaps[4], g_head.snapsFar, g_head.backStarts[0], g_head.backStarts[1], g_head.backStarts[2],
                      g_head.backStarts[3], g_head.backStarts[4], g_head.backStartsFar, g_head.backFrames, g_head.movingFrames);
        s += t;
        std::snprintf(t, sizeof(t), " plr=%.0f,%.0f,%.0f cam=%.0f,%.0f,%.0f", g_view.player[0], g_view.player[1], g_view.player[2], g_view.pos[0], g_view.pos[1], g_view.pos[2]);
        s += t;
        std::snprintf(t, sizeof(t), " los{on=%d calls=%u blocked=%u unknown=%u us=%.0f check_player=%u/%u/%u check_ahead=%u/%u/%u}", g_occlude ? 1 : 0, g_losCalls,
                      g_losBlocked, g_losUnknown, g_losUs, g_losCheck[0][0], g_losCheck[0][1], g_losCheck[0][2], g_losCheck[1][0], g_losCheck[1][1], g_losCheck[1][2]);
        s += t;
        std::snprintf(t, sizeof(t), " gametime_s=%.1f gate_run=%u/%u gate_skip=%u/%u", g_gameMs / 1000.0, g_gateRun[0], g_gateRun[1], g_gateSkip[0], g_gateSkip[1]);
        s += t;
        std::snprintf(t, sizeof(t), " carsite(game,ours)=%u/%u/%u/%u", g_gameOnScreenAtSpawn[0][0], g_gameOnScreenAtSpawn[0][1],
                      g_gameOnScreenAtSpawn[1][0], g_gameOnScreenAtSpawn[1][1]);
        s += t;
        std::snprintf(t, sizeof(t), " check_car(game0:ours0/1,game1:ours0/1)=%u/%u/%u/%u check_ped=%u/%u/%u/%u", g_validate[0][0][0], g_validate[0][0][1],
                      g_validate[0][1][0], g_validate[0][1][1], g_validate[1][0][0], g_validate[1][0][1], g_validate[1][1][0], g_validate[1][1][1]);
        s += t;
        std::snprintf(buf, static_cast<size_t>(n), "%s", s.c_str());
    }

    void logLines(int max, char *buf, int n)
    {
        std::lock_guard<std::mutex> lock(g_mu);
        std::string s = "ok";
        const int start = std::max<int>(0, static_cast<int>(g_log.size()) - max);
        for (size_t i = static_cast<size_t>(start); i < g_log.size(); ++i)
        {
            const Event &e = g_log[i];
            char t[160];
            std::snprintf(t, sizeof(t), " | %u %c%c src=%u m=%u d=%.0f pd=%.0f v=%d%d", e.frame, e.kind, e.what, e.src, e.model, e.dist, e.playerDist,
                          e.vn ? 1 : 0, e.vw ? 1 : 0);
            s += t;
        }
        std::snprintf(buf, static_cast<size_t>(n), "%s", s.c_str());
    }
} // namespace spawn
} // namespace population
} // namespace gtasa
