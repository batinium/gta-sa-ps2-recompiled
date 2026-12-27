// [sa] Traffic and pedestrian density, spawn distance (SLUS_209.46 v1.03; $gp = 0x66B0F0).
//
// How the game fills the streets:
// - Peds: CPopulation::Update (0x1A84E0) calls CPopulation::AddToPopulation (0x1AA4A0) with a ring of 42.5..50.5 units
//   (x TheCamera.GenerationDistMultiplier 0x6FE624 x a speed factor 0x1AE120; a closer ring of 25 units out of view).
//   AddToPopulation adds peds while the ambient ped count ($gp+0x330) is below
//   min(MaxNumberOfPedsInUse 0x6650B4 = 25, the zone's popcycle numbers $gp+0x150C..0x1518)
//   x CPopulation::PedDensityMultiplier (0x6650AC) x a time-of-day factor (0x1B0040).
//   In an interior (CGame::currArea 0x66B868 not 0) the cap is 0x6650B8 alone, without the zone's numbers (0x1AA780): the door the player came
//   through sets it to that interior's own number of people (0x4BD6A0, 40 from the ELF's data, 0 on the way out). While the count is below
//   the cap CPopulation::Update also puts people at the interior's attractors (0x1AF370: counters, machines, stools), one try a frame.
//   Peds are removed beyond 54.5 / 65 units x GenerationDistMultiplier (0x1A8CF0): out of the picture at once, in it they are marked
//   (+0x4A8 bit 3), fade out and go at alpha 0 (0x1A8DFC). Off screen they go beyond 25 units after 4 s. A person is drawn up to
//   60 units x LODDistMultiplier (CVisibilityPlugins::RenderPedCB 0x291BF0), so a longer draw distance alone shows nobody further away.
// - Cars: CCarCtrl::GenerateRandomCars (0x1C04C0, once a frame, nothing while CCarCtrl::NumRandomCars $gp+0x368 >= 30)
//   calls GenerateOneRandomCar (0x1C0640) twice. It adds a car while the ambient car count ($gp+0x368 + 0x36C + 0x370 +
//   0x37C + 0x380) is below MaxNumberOfCarsInUse (0x665138 = 12) x CCarCtrl::CarDensityMultiplier (0x665134) x a
//   time-of-day factor (0x1B0010), and below the zone's popcycle car numbers ($gp+0x151C..0x1528) x the same. New cars
//   appear about 110 units x GenerationDistMultiplier out; PossiblyRemoveVehicle (0x1C5D80) removes them beyond 120 x
//   that (on screen) or 45 units (out of view). Parked car generators (0x296080) use 110 / 165 x the same multiplier,
//   and the vehicle LOD / fade distances (CVisibilityPlugins::SetRenderWareCamera 0x291D80) 45 / 70 / 150 x it.
// - Both multipliers are 1.0 from the ELF's data; mission scripts set them (SET_CAR_DENSITY_MULTIPLIER 01EB,
//   SET_PED_DENSITY_MULTIPLIER 03DE: e.g. 0 to clear the streets) and nothing else writes or reads them.
// - Pools: peds 74 (0x810 bytes, CPool at *$gp+0x828), vehicles 70 (0xA80, *$gp+0x82C). Car drivers and passengers are
//   peds of the same pool.
//
// What this does (100% everywhere = the game's values):
// - Ped / traffic density %: the multiplier the game (or the mission script) set, times the setting, while
//   AddToPopulation / GenerateOneRandomCar run (put back after them). Since the game multiplies its caps by them, they
//   scale the caps too (12 ambient cars and 25 peds at 100%); 30 random cars stay the game's own ceiling.
// - Spawn distance %: GenerationDistMultiplier x the setting whenever one of its readers runs (ped and car generation
//   and removal, parked car generators, vehicle LOD / fade); CCamera::Process writes it fresh each frame. So cars and
//   peds appear and go further out, and vehicles keep their full model and fade out proportionally further.
// - Far people (SA_PED_RANGE=0: off): with a detail distance above the spawn distance, people stay (while in view, or 4 s after) and are made as far
//   out as they are drawn. They come on top: the cap near the player counts only the people the old distance would have kept, the far
//   ones have a cap of their own (farShare) and make room for the near ones when the ped pool runs short. Not indoors, not in multiplayer.
// - Nobody appears in view near the player while enough people are there (SA_PED_NEAR_OUT=0: they do): see nearFull in addPopHook.
// - Far cars (SA_CAR_RANGE=0: off), sa_population_cars.inl: with a long detail distance traffic is made, kept and drawn further out.
// - Indoors (currArea not 0) people on foot are the game's own amount at every setting (SA_PED_INDOOR_PS2=0: scaled there too, as before):
//   no scaled cap or group numbers, no extra calls, the game's distances for making and removing them. Cars keep their settings (stadiums).
// - Pool guard: the generators are skipped while fewer than kPedReserve ped or kVehReserve vehicle slots are free (pool
//   sizes read from the pools, so bigger pools are used as they are), leaving room for mission and player spawns.
//
// SA_PED_RANGE=0: no far people; SA_PED_COP_LIMIT=0: police beyond the old distance do not count against the number the stars allow, as before; SA_PED_FAR_FADE=0: they come and go as fast as the near ones; SA_PED_HOLD_FADE=0: with realistic spawning a person whose removal is put off fades out all the same, as before.
// SA_POPULATION=0: nothing hooked. SA_PED_DENSITY / SA_CAR_DENSITY / SA_SPAWN_DIST (percent) override the settings;
// SA_POP_GUARD=0 turns the pool guard off. SA_REALISTIC_SPAWN=0 / F2 Game > Population > Realistic spawning (sa_popspawn.cpp). Control channel: `density` (state, pools, counters), `density reset`.
#include "game/sa_ramview.h"
#include "game/sa_population.h"
#include "core/guest/game_function.h" // ps2GameFunction
#include "core/guest/hook.h" // [sa] core::hook::replace
#include "core/guest/whole_call.h"
#include "game/sa_addr.h" // [sa] game addresses (stage 4: the named constants of this file)
#include "game/sa_guest.h" // guest RAM readers (inSpan / load / store)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/atomic_util.h" // [sa] storeZero / atomicMax (the counters of the state line)
#include "game/sa_net.h" // net::connected
#include "game/sa_net_crowd.h" // [sa] multiplayer: who fills the streets
#include "game/sa_diag.h" // [sa] plugin health (docs/REPORTING.md)
#include "game/sa_popspawn.h"
#include "game/sa_popscale.h" // pedScale / ScaledCount: what the settings do outside and inside
#include "game/sa_drawdist.h"

#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h" // settings::Rows
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace gtasa::population
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::population; // [sa] its game addresses: src/game/sa_addr.h

        constexpr uint32_t kNumAmbientPeds = kGp + 0x330u; // total ped count AddToPopulation compares
        constexpr uint32_t kCarCounts[5] = {kGp + 0x368u, kGp + 0x36Cu, kGp + 0x370u, kGp + 0x37Cu, kGp + 0x380u};
        constexpr uint32_t kPedPoolPtr = kGp + 0x828u;
        constexpr uint32_t kVehPoolPtr = kGp + 0x82Cu;
        constexpr int kPedReserve = 16; // ped slots left free for missions / the player's group / car occupants
        constexpr int kVehReserve = 12;
        constexpr float kRingMin = 42.5f, kRingMax = 50.5f, kKeepDist = 54.5f; // the game's own distances for people (the file comment)
        constexpr int kFarReserve = 40; // nobody is made far away with fewer free slots
        constexpr uint32_t kPedBytes = 0x810u;

        gtasa::RamPtr g_ram; // game/sa_ramview.h
        PS2Runtime::RecompiledFunction g_origPopUpdate = nullptr, g_origManagePed = nullptr, g_origAddPop = nullptr,
                                       g_origGenCar = nullptr, g_origRemoveVeh = nullptr, g_origVisCam = nullptr,
                                       g_origCarGen = nullptr, g_origOnScreen = nullptr, g_origWorldRemove = nullptr,
                                       g_origCurve = nullptr, g_origCoors = nullptr;

        std::atomic<int> g_pedPct{kDefaultPedDensity}, g_carPct{kDefaultCarDensity}, g_distPct{kDefaultSpawnDistance};
        std::atomic<bool> g_guardOn{true};
        bool g_on = false; // hooks installed

        // A game float scaled by a setting. `written` is what this put there last: anything else found there is the
        // game's own value (a script command, CCamera::Process). Survives a call that unwinds before it could put the
        // value back (the next call recognises its own value).
        struct Scaled
        {
            uint32_t addr;
            float base = 0.0f, written = 0.0f;
            bool have = false;
        };
        Scaled g_pedDen{kPedDensity}, g_carDen{kCarDensity}, g_gen{kGenDist};
        // [sa] CPopCycle's per-group ped numbers for the zone and hour ($gp+0x150C..0x1518, written by CPopCycle::Update): see addPopHook
        Scaled g_zonePeds[4] = {{kGp + 0x150Cu}, {kGp + 0x1510u}, {kGp + 0x1514u}, {kGp + 0x1518u}};

        ScaledCount g_maxPeds[2]; // kMaxPeds, kMaxPedsInt
        bool g_indoorPs2 = true;  // SA_PED_INDOOR_PS2

        // counters (game thread writes, control thread reads)
        std::atomic<int> g_pedUsed{0}, g_pedSize{0}, g_vehUsed{0}, g_vehSize{0}, g_maxPedUsed{0}, g_maxVehUsed{0};
        std::atomic<uint32_t> g_addPopCalls{0}, g_genCarCalls{0}, g_skipPed{0}, g_skipCar{0};
        // [sa] why the streets stay empty: the calls of GenerateOneRandomCar that went to the game, those that made a car (the ambient count went
        // up), and those that did not, split by what the counters said before the call: ambient >= the cap (12 x density), 30 random cars
        // (the game's ceiling), or room for more but no car made (no model loaded, no road node, too close or in view, the spawn policy)
        std::atomic<uint32_t> g_genMade{0}, g_genNoneCap{0}, g_genNoneCeil{0}, g_genNoneOther{0};
        // [sa] AddToPopulation calls made below / at its cap (min(MaxNumberOfPedsInUse, the zone's popcycle peds) x density)
        std::atomic<uint32_t> g_pedBelowCap{0}, g_pedAtCap{0};
        std::atomic<float> g_pedCap{0.0f};
        bool g_pedTries = true; // SA_PED_TRIES
        bool g_pedZones = true; // SA_PED_ZONES
        std::atomic<float> g_pedBase{1.0f}, g_carBase{1.0f}, g_genBase{1.0f}, g_genEff{1.0f};
        // [sa] Traffic cars turning round (SA_CAR_CURVE_TIME=0 = the game's code as is): see curveHook
        bool g_curveFix = true;
        std::atomic<uint32_t> g_curveRebased{0}, g_genClamped{0};

        bool inRam(uint32_t a, uint32_t n) { return sa_guest::inSpan(a, n); }
        uint32_t rd32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a & sa_guest::kKsegMask, inRam(a & sa_guest::kKsegMask, 4)); }
        float rdf(uint32_t a) { return sa_guest::asFloat(rd32(a)); }
        void wrf(uint32_t a, float f) { sa_guest::store(g_ram, a, inRam(a, 4), f); }
        using sa_atomic::atomicMax; // src/util/atomic_util.h
        float factor(const std::atomic<int> &pct, int lo, int hi) { return std::clamp(pct.load(), lo, hi) / 100.0f; }

        // base x k into the game's variable (k = 1: the game's own value)
        void apply(Scaled &s, float k)
        {
            const float cur = rdf(s.addr);
            if (!s.have || cur != s.written)
                s.base = cur;
            s.have = true;
            const float v = s.base * k;
            if (v != cur)
                wrf(s.addr, v);
            s.written = v;
        }
        // the game's value back (when nothing else changed it meanwhile)
        void restore(Scaled &s)
        {
            if (g_checkpointUnwind || !s.have || rdf(s.addr) != s.written)
                return;
            wrf(s.addr, s.base);
            s.written = s.base;
        }

        // used and total slots of a CPool (objects +0, flags +4 (bit 7 = free), size +8)
        bool poolUse(uint32_t poolPtrAddr, int &used, int &size)
        {
            const uint32_t pool = rd32(poolPtrAddr) & 0x1FFFFFFFu;
            if (!pool || !inRam(pool, 0x14))
                return false;
            const uint32_t flags = rd32(pool + 4u) & 0x1FFFFFFFu;
            const int n = static_cast<int>(rd32(pool + 8u));
            if (n <= 0 || n > 100000 || !inRam(flags, static_cast<uint32_t>(n)))
                return false;
            int u = 0;
            for (int i = 0; i < n; ++i)
                u += (g_ram[flags + static_cast<uint32_t>(i)] & 0x80u) ? 0 : 1;
            used = u;
            size = n;
            return true;
        }
        // true when the pools have room for more ambient peds (and cars, when `car`)
        bool poolsHaveRoom(bool car)
        {
            int pu = 0, ps = 0, vu = 0, vs = 0;
            const bool okP = poolUse(kPedPoolPtr, pu, ps), okV = poolUse(kVehPoolPtr, vu, vs);
            if (okP)
            {
                g_pedUsed.store(pu);
                g_pedSize.store(ps);
                atomicMax(g_maxPedUsed, pu);
            }
            if (okV)
            {
                g_vehUsed.store(vu);
                g_vehSize.store(vs);
                atomicMax(g_maxVehUsed, vu);
            }
            if (!g_guardOn.load())
                return true;
            if (okP && ps - pu < kPedReserve)
                return false;
            if (car && okV && vs - vu < kVehReserve)
                return false;
            return true;
        }

        PedScale pedScaleNow()
        {
            return pedScale(factor(g_pedPct, kMinDensity, kMaxDensity), factor(g_distPct, kMinDistance, kMaxDistance), g_pedTries,
                            rd32(::gtasa::addr::kCurrArea), g_indoorPs2);
        }

        // ---- [sa] far people ----
        bool g_rangeOn = true;    // SA_PED_RANGE
        bool g_holdFade = true;   // SA_PED_HOLD_FADE
        bool g_copLimit = true;   // SA_PED_COP_LIMIT
        bool g_nearOut = true;    // SA_PED_NEAR_OUT
        std::atomic<uint32_t> g_nearHeld{0};
        float g_walk = 1.0f;      // CPopulation::PedCreationDistMultiplier, from AddToPopulation's arguments
        uint32_t g_farTurn = 0;
        std::atomic<int> g_farPeds{0};
        std::atomic<float> g_farCap{0.0f}, g_range{1.0f};
        constexpr double kKeepUnseenMs = 4000.0; // the game's own patience with people off screen
        std::atomic<uint32_t> g_farCalls{0}, g_farMade{0}, g_countsLate{0}, g_unmarked{0};

        // how far people are kept now, as pedScaleNow().distance (the game's walk factor not in it)
        float pedRangeNow(float distance)
        {
            const float r = !g_rangeOn || rd32(::gtasa::addr::kCurrArea) != 0u || net::connected()
                                ? distance
                                : pedRange(distance, static_cast<float>(drawdist::lodPercent()) / 100.0f, g_walk);
            g_range.store(r);
            return r;
        }
        // the player's wanted stars
        int starsNow()
        {
            const uint32_t pl = rd32(::gtasa::addr::worldrender::popspawn::kPlayerPed) & sa_guest::kKsegMask;
            const uint32_t data = pl ? rd32(pl + kPedPlayerData) & sa_guest::kKsegMask : 0u;
            const uint32_t wanted = data ? rd32(data) & sa_guest::kKsegMask : 0u;
            return wanted ? static_cast<int>(rd32(wanted + kWantedStars)) : 0;
        }
        // the distance ManagePed judges a ped by, -1 for one it does not touch (in a car, a mission's)
        float judgedDistance(uint32_t ped, const float at[2])
        {
            if ((rd32(ped + ::gtasa::addr::net::kPedFlags) & ::gtasa::addr::net::kPedInVehicle) || (rd32(ped + ::gtasa::addr::kPedMadeBy) & 0xFFu) != 1u)
                return -1.0f;
            const uint32_t m = rd32(ped + 0x14u) & sa_guest::kKsegMask;
            const uint32_t p = m ? m + 0x30u : ped + 4u;
            const float dx = rdf(p) - at[0], dy = rdf(p + 4u) - at[1];
            const uint32_t type = rd32(ped + kPedTypeField);
            return std::sqrt(dx * dx + dy * dy) * rdf(ped + kPedDistScale) - (type >= 7u && type <= 16u ? 30.0f : 0.0f);
        }
        uint32_t pedCounterAt(uint32_t type)
        {
            switch (type)
            {
            case 4: case 20: return kPedsMen;
            case 5: case 22: return kPedsWomen;
            case 6: return kPedsCops;
            case 17: return kPedsDealers;
            case 18: case 19: return kPedsOther;
            default: return type >= 7u && type <= 16u ? kGangPeds + 4u * type : 0u;
            }
        }
        // The game's counts of people, changed for the length of one AddToPopulation call (countShown) and put right by the difference, so that
        // who is made or goes meanwhile stays counted. A call cut short by an EE checkpoint is put right before the next frame's counting.
        struct Counts
        {
            uint32_t addr[18] = {};
            int less[18] = {};
            int n = 0;
            void take(uint32_t a, int d)
            {
                if (!d)
                    return;
                sa_guest::store<uint32_t>(g_ram, a, true, rd32(a) - static_cast<uint32_t>(d));
                addr[n] = a, less[n++] = d;
            }
            void giveBack()
            {
                for (int i = 0; i < n; ++i)
                    sa_guest::store<uint32_t>(g_ram, addr[i], true, rd32(addr[i]) + static_cast<uint32_t>(less[i]));
                n = 0;
            }
        } g_counts;
        // the counted people on foot beyond `beyond`, per type
        int countFar(float beyond, const float at[2], int (&byType)[32])
        {
            const uint32_t pool = rd32(kPedPoolPtr) & sa_guest::kKsegMask;
            if (!pool || !inRam(pool, 0x14))
                return 0;
            const uint32_t objs = rd32(pool) & sa_guest::kKsegMask, flags = rd32(pool + 4u) & sa_guest::kKsegMask, n = rd32(pool + 8u);
            if (n > 4096u || !inRam(flags, n) || !inRam(objs, n * kPedBytes))
                return 0;
            int all = 0;
            for (uint32_t i = 0; i < n; ++i)
            {
                const uint32_t ped = objs + i * kPedBytes;
                if ((g_ram[flags + i] & 0x80u) || !(g_ram[ped + kPedCountedByte] & 4u))
                    continue;
                if (const uint32_t type = rd32(ped + kPedTypeField); pedCounterAt(type) && judgedDistance(ped, at) > beyond)
                    ++byType[type], ++all;
            }
            return all;
        }
        void showCounts(const int (&far)[32], bool farCall, float share)
        {
            static constexpr uint32_t kTypes[] = {4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18};
            int civ = 0, gangs = 0, rest = 0;
            for (const uint32_t t : kTypes)
            {
                const uint32_t a = pedCounterAt(t);
                const int f = far[t] + (t == 4 ? far[20] : t == 5 ? far[22] : t == 18 ? far[19] : 0);
                const int now = static_cast<int>(rd32(a)), d = now - countShown(now, f, farCall, share);
                g_counts.take(a, t == 6 && g_copLimit ? now - policeShown(now, farCall) : d);
                (t <= 5 ? civ : t >= 7 && t <= 16 ? gangs : rest) += t == 17 ? 0 : d;
            }
            g_counts.take(kPedsCivSum, civ);
            g_counts.take(kPedsGangSum, gangs);
            g_counts.take(kNumAmbientPeds, civ + gangs + rest);
        }

        // [sa] people far out fade in and out slowly (farFade)
        struct Fade
        {
            uint32_t ped = 0; // 0: the game's own fade
            uint8_t ref = 0;
            bool out = false;
            float level = 0;
        };
        bool g_farFade = true; // SA_PED_FAR_FADE
        std::vector<Fade> g_fades; // per slot of the ped pool
        std::vector<uint8_t> g_seenRef; // the pool's slot byte when the person was looked at last: a change is somebody new
        std::atomic<uint32_t> g_fadeIn{0}, g_fadeOut{0};

        uint32_t alphaAt(uint32_t ped)
        {
            const uint32_t clump = rd32(ped + kEntityClump) & sa_guest::kKsegMask;
            const uint32_t a = clump ? clump + rd32(kClumpAlphaOffset) + 4u : 0u;
            return a && inRam(a, 4) ? a : 0u;
        }
        // called before ManagePed, which takes a person away who is fading out and at 0
        void farFadeStep(uint32_t ped, bool farOut, bool marked, bool edge)
        {
            const uint32_t pool = rd32(kPedPoolPtr) & sa_guest::kKsegMask;
            const uint32_t objs = pool ? rd32(pool) & sa_guest::kKsegMask : 0u, n = pool ? rd32(pool + 8u) : 0u, i = (ped - objs) / kPedBytes;
            if (!objs || ped < objs || i >= n || n > 4096u)
                return;
            if (g_fades.size() != n)
                g_fades.assign(n, {}), g_seenRef.assign(n, 0xFFu);
            const uint8_t ref = g_ram[(rd32(pool + 4u) & sa_guest::kKsegMask) + i];
            const uint32_t at = alphaAt(ped);
            Fade &f = g_fades[i];
            const bool fresh = std::exchange(g_seenRef[i], ref) != ref;
            if (fresh)
                f.ped = 0;
            if (!at)
                return;
            const int alpha = static_cast<int>(rd32(at));
            if (const uint32_t cam = rd32(kVisCamPos) & sa_guest::kKsegMask; edge && cam && inRam(cam, 12u))
            {
                // who is kept in the picture beyond the old distance (gangs have 30 units more) would be cut off where the game draws nobody
                float p[3], d2 = 0.0f;
                const uint32_t m = rd32(ped + 0x14u) & sa_guest::kKsegMask;
                for (uint32_t k = 0; k < 3u; ++k)
                    p[k] = rdf((m ? m + 0x30u : ped + 4u) + 4u * k) - rdf(cam + 4u * k), d2 += p[k] * p[k];
                if (const int most = edgeOpacity(std::sqrt(std::max(rdf(kPedDrawDistSq), 0.0f)) - std::sqrt(d2)); most < 255)
                {
                    if (alpha > std::max(most, 0))
                        sa_guest::store<int32_t>(g_ram, at, true, std::max(most, 0));
                    f.ped = 0; // at the edge he is nearly invisible anyway
                    return;
                }
            }
            if (!f.ped && farOut && (marked || (fresh && alpha <= 32)))
            {
                f = {ped, ref, marked, marked ? static_cast<float>(std::min(alpha + 8, 255)) : 0.0f};
                (marked ? g_fadeOut : g_fadeIn).fetch_add(1, std::memory_order_relaxed);
            }
            if (!f.ped)
                return;
            f.out = marked; // turned round on the way: from where he is
            const FadeStep s = farFade(f.level, f.out, static_cast<float>(spawn::stepMs()));
            f.level = s.level;
            sa_guest::store<int32_t>(g_ram, at, true, s.write);
            if (!f.out && f.level >= 255.0f)
                f.ped = 0;
        }

        void applyGen(float k)
        {
            apply(g_gen, k);
            g_genBase.store(g_gen.base);
            g_genEff.store(g_gen.written);
        }
        void applyGen() { applyGen(factor(g_distPct, kMinDistance, kMaxDistance)); }

        // sa_popspawn.cpp lowers the multiplier through here: the value counts as ours (apply() does not take it for the game's)
        void setGenValue(float v)
        {
            wrf(g_gen.addr, v);
            g_gen.written = v;
            g_gen.have = true;
        }

#include "game/sa_population_cars.inl" // [sa] far cars

        // [sa] The guest context of the hook running now (game thread): sa_popspawn.cpp asks the game's own line-of-sight test from inside
        // the population hooks, which needs a guest stack to run it on (lineTest below).
        struct HookCtx
        {
            uint8_t *rdram;
            R5900Context *ctx;
            PS2Runtime *runtime;
            HookCtx *prev;
        };
        thread_local HookCtx *t_hook = nullptr;
        struct HookScope
        {
            HookCtx h;
            HookScope(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) : h{rdram, ctx, runtime, t_hook} { t_hook = &h; }
            ~HookScope() { t_hook = h.prev; }
        };
        const bool g_losDefer = sa_env::defaultOn("SA_LOS_DEFER"); // [sa] FREEZE: checkpoints deferred during lineTest's guest call
        std::atomic<uint32_t> g_losCut{0}, g_losCutLocked{0};       // `density` los_cut= / los_cut_locked=
        // CWorld::GetIsLineOfSightClear(from, to, buildings only) on a copy of the hook's context, below its stack pointer
        int lineTest(const float from[3], const float to[3])
        {
            HookCtx *h = t_hook;
            if (!h || g_checkpointUnwind)
                return -1;
            static PS2Runtime::RecompiledFunction fn = nullptr;
            if (!fn)
                fn = h->runtime->lookupFunction(::gtasa::addr::worldrender::popspawn::kFnLineOfSightClear);
            if (!fn)
                return -1;
            R5900Context cc = *h->ctx;
            R5900Context *c = &cc;
            const uint32_t sp = (GPR_U32(c, 29) - 0x80u) & ~0xFu;
            const uint32_t va = sp + 0x20u, vb = sp + 0x30u;
            if (!inRam(sp & sa_guest::kKsegMask, 0x80))
                return -1;
            sa_guest::store<uint32_t>(h->rdram, sp & sa_guest::kKsegMask, true, 0u); // 9th argument (cameraIgnore = false), 8 bytes at 0($sp)
            sa_guest::store<uint32_t>(h->rdram, (sp + 4u) & sa_guest::kKsegMask, true, 0u);
            for (int i = 0; i < 3; ++i)
            {
                sa_guest::store(h->rdram, (va + 4u * static_cast<uint32_t>(i)) & sa_guest::kKsegMask, true, from[i]);
                sa_guest::store(h->rdram, (vb + 4u * static_cast<uint32_t>(i)) & sa_guest::kKsegMask, true, to[i]);
            }
            SET_GPR_U32(c, 29, sp);
            SET_GPR_U32(c, 4, va);
            SET_GPR_U32(c, 5, vb);
            SET_GPR_U32(c, 6, 1u); // buildings (the map: walls, terrain)
            for (int r = 7; r <= 11; ++r)
                SET_GPR_U32(c, r, 0u); // vehicles, peds, objects, dummies, see-through
            SET_GPR_U32(c, 31, ::gtasa::addr::kTrainerReturnPad);
            c->pc = ::gtasa::addr::worldrender::popspawn::kFnLineOfSightClear;
            const int lockBefore = ::gtasa::drawdist::heapLockDepth();
            {
                // [sa] FREEZE (SA_LOS_DEFER, default on; =0: the old cut-and-drop): the test runs on a copy of the context, so a call an EE
                // checkpoint cuts short cannot be resumed and is dropped half done. Its collision code frees memory (0x27DFE0 -> 0x284420
                // -> 0x284570 -> 0x121770 -> operator delete 0x10EBA0 -> free 0x1018E0, which takes the heap lock gp+0xA4): a test dropped
                // between the lock and its give-back left the lock taken and the main thread waited on it for good at its next
                // allocation (the tp_sweep freeze, idle pc 0x245e94, main thread waiting on sema 3 in MoveMemory). Checkpoints are
                // deferred for the call (it never waits: the lock is free when it starts, the main thread is its only user).
                core::hook::CheckpointDefer defer(g_losDefer ? &h->runtime->eeScheduler() : nullptr);
                fn(h->rdram, c, h->runtime);
            }
            if (c->pc != ::gtasa::addr::kTrainerReturnPad || g_checkpointUnwind)
            {
                const int lockAfter = ::gtasa::drawdist::heapLockDepth();
                const bool leaked = lockBefore >= 0 && lockAfter > lockBefore;
                const uint32_t n = g_losCut.fetch_add(1, std::memory_order_relaxed) + 1u;
                if (leaked)
                    g_losCutLocked.fetch_add(1, std::memory_order_relaxed);
                if (n <= 8u || leaked)
                    std::fprintf(stderr, "[sa-population] line-of-sight test cut short by an EE checkpoint at pc 0x%08x and dropped half done%s (#%u, SA_LOS_DEFER=%d)\n",
                                 c->pc, leaked ? ", WITH THE HEAP LOCK TAKEN (gp+0xA4): the next allocation waits for good" : "", n, g_losDefer ? 1 : 0);
                return -1;
            }
            return (GPR_U32(c, 2) & 0xFFu) ? 1 : 0;
        }

        // [sa] Traffic cars that drive backwards and then turn round. A car on its path computes its place on the current curve from
        // (now - entered) / time-on-curve, with now - entered as an unsigned number. Putting it on the next curve, fn_001B6760 sets
        // entered = (int)((float)now - fraction * time-on-curve): the float has 24 bits, so with CTimer above 2^24 ms (4.7 hours of
        // game time; a long-running save has 447 M ms, where a float is exact to 32 ms only) entered is rounded, by up to 16 ms past
        // now when the car starts the curve near its beginning. now - entered is then "negative", read as 4 billion: the car is
        // thrown to the far end of its curve and turned round (its matrix faces back while it keeps its speed), and turns back over
        // 2-3 s. Measured (hidden runs, the user's save, 120 s each): 2-3 such turns per run; with CTimer set to 2^20: none.
        // Fix: the call runs with CTimer (2^21) and entered shifted down by the same amount (now - entered, the only other time it reads,
        // stays the same), so the float is exact, and both are shifted back after it.
        constexpr uint32_t kCurveTimeBase = 1u << 21; // CTimer during the call (2^21 ms: a float is exact to 1/4 ms)
        constexpr uint32_t kFloatExactMs = 1u << 24; // below 2^24 ms a float holds CTimer exactly: nothing to do
        core::hook::WholeSite g_curveSite{"car onto its curve"};
        PS2_GUEST_CC void curveHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ap = GPR_U32(ctx, 4) & sa_guest::kKsegMask;
            const uint32_t now = rd32(::gtasa::addr::kTimerMs);
            if (!g_curveFix || g_checkpointUnwind || now < kFloatExactMs || !inRam(ap + kAutopilotEntered, 4))
                return g_origCurve(rdram, ctx, runtime);
            const uint32_t shift = now - kCurveTimeBase;
            sa_guest::store<uint32_t>(g_ram, ::gtasa::addr::kTimerMs, true, kCurveTimeBase);
            sa_guest::store<uint32_t>(g_ram, ap + kAutopilotEntered, true, rd32(ap + kAutopilotEntered) - shift);
            core::hook::callWhole(g_curveSite, g_origCurve, rdram, ctx, runtime);
            if (rd32(::gtasa::addr::kTimerMs) == kCurveTimeBase)
                sa_guest::store<uint32_t>(g_ram, ::gtasa::addr::kTimerMs, true, now);
            sa_guest::store<uint32_t>(g_ram, ap + kAutopilotEntered, true, rd32(ap + kAutopilotEntered) + shift);
            g_curveRebased.fetch_add(1, std::memory_order_relaxed);
        }
        // the same rounding in GenerateOneRandomCar (0x1C33E0) for the new car: an entered time up to 64 ms in the future is now
        void clampNewCarCurveTime()
        {
            if (!g_curveFix)
                return;
            const uint32_t now = rd32(::gtasa::addr::kTimerMs);
            const uint32_t pool = rd32(kVehPoolPtr) & 0x1FFFFFFFu;
            if (now < kFloatExactMs || !pool || !inRam(pool, 0x14))
                return;
            const uint32_t objs = rd32(pool) & 0x1FFFFFFFu, flags = rd32(pool + 4u) & 0x1FFFFFFFu;
            const int n = static_cast<int>(rd32(pool + 8u));
            constexpr uint32_t kVehSize = 0xA80u;
            if (n <= 0 || n > 4096 || !inRam(flags, static_cast<uint32_t>(n)) || !inRam(objs, static_cast<uint32_t>(n) * kVehSize))
                return;
            for (int i = 0; i < n; ++i)
            {
                if (g_ram[flags + static_cast<uint32_t>(i)] & 0x80u)
                    continue;
                const uint32_t at = objs + static_cast<uint32_t>(i) * kVehSize + kVehAutopilotEntered;
                const int32_t ahead = static_cast<int32_t>(rd32(at) - now);
                if (ahead > 0 && ahead <= 64)
                {
                    sa_guest::store<uint32_t>(g_ram, at, true, now);
                    g_genClamped.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }

        // readers of GenerationDistMultiplier: scale it on the way in (CCamera::Process rewrites it each frame)
        PS2_GUEST_CC void popUpdateHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            HookScope scope(rdram, ctx, runtime);
            if (g_counts.n) // AddToPopulation was cut short last frame and has ended since
            {
                g_countsLate.fetch_add(1, std::memory_order_relaxed);
                g_counts.giveBack();
            }
            applyGen(pedScaleNow().distance);
            spawn::frame(g_gen.base);
            g_origPopUpdate(rdram, ctx, runtime);
        }
        PS2_GUEST_CC void managePedHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            HookScope scope(rdram, ctx, runtime);
            const uint32_t ped = GPR_U32(ctx, 4), p = ped & sa_guest::kKsegMask;
            const float plain = pedScaleNow().distance;
            float dist = plain;
            const bool hunter = g_copLimit && inRam(p, kPedBytes) && rd32(p + kPedTypeField) == 6u && starsNow() >= kHuntStars; // policeShown
            // [sa] as far as people are drawn, for one the player sees or saw a moment ago; the others go at the old distance
            if (const float r = pedRangeNow(dist); r > dist && !hunter && spawn::pedUnseenMs(ped) < kKeepUnseenMs)
                dist = r;
            applyGen(dist);
            const bool known = inRam(p, kPedBytes), marked = known && (g_ram[p + kPedFadeByte] & 8u);
            if (marked)
                spawn::pedFading(ped);
            if (const uint32_t from = GPR_U32(ctx, 5); known && inRam(from & sa_guest::kKsegMask, 8u))
            {
                const float at[2] = {rdf(from), rdf(from + 4u)};
                const float d = judgedDistance(p, at);
                const bool farOut = dist > plain && d > kKeepDist * g_gen.base * plain * g_walk;
                // [sa] realistic spawning, made in sight: gone before he is faded in (the game does not read ManagePed's answer, 0x1A9670)
                if (d != -1.0f && spawn::pedTakenBack(ped, farOut))
                {
                    applyGen(plain);
                    return ps2GameFunction<kFnRemovePed>(rdram, ctx, runtime);
                }
                if (g_farFade)
                {
                    const uint32_t type = rd32(p + kPedTypeField);
                    const bool kept = dist > plain || (g_holdFade && spawn::realistic());
                    const float all = d + (type >= 7u && type <= 16u ? 30.0f : 0.0f);
                    const bool beyond = d != -1.0f && all > kKeepDist * g_gen.base * plain * g_walk;
                    farFadeStep(p, beyond && dist > plain, marked, beyond && kept);
                }
            }
            g_origManagePed(rdram, ctx, runtime);
            if (!g_checkpointUnwind && dist != plain)
                applyGen(plain); // the rest of CPopulation::Update makes people at the plain distance
            if (!g_checkpointUnwind && spawn::pedHeldNow(ped) && g_holdFade && known && !marked && (g_ram[p + kPedFadeByte] & 8u))
            {
                g_ram[p + kPedFadeByte] &= static_cast<uint8_t>(~8u); // put off: not faded out either
                g_unmarked.fetch_add(1, std::memory_order_relaxed);
            }
        }

        std::mutex g_whoMu;
        std::map<uint32_t, uint32_t> g_who; // return address of CWorld::Remove callers -> count (debug)
        PS2_GUEST_CC void worldRemoveHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                std::lock_guard<std::mutex> lock(g_whoMu);
                ++g_who[GPR_U32(ctx, 31)];
            }
            g_origWorldRemove(rdram, ctx, runtime);
        }

        // CEntity::GetIsOnScreen: the car generator's judgement of a new car, the ped and car removal tests are ours when the
        // policy is on (sa_popspawn.cpp); all other callers get the game's answer
        PS2_GUEST_CC void onScreenHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31), ent = GPR_U32(ctx, 4);
            g_origOnScreen(rdram, ctx, runtime);
            if (g_checkpointUnwind || !spawn::isJudgedSite(ra))
                return;
            HookScope scope(rdram, ctx, runtime);
            const int o = spawn::onScreenOverride(ent, ra, GPR_U32(ctx, 2) & 0xFFu);
            if (o >= 0)
                SET_GPR_U32(ctx, 2, static_cast<uint32_t>(o));
        }
        // [sa] Watched, not whole: it can wait. A car's end takes its number plate's texture along, and that end goes round until the DMA
        // has sent the last packets the plate is in. The DMA's interrupt comes at a checkpoint: held back, the game stood still for good.
        core::hook::WholeSite g_removeVehSite{"vehicle removal", core::hook::WholeSite::Kind::Watch};
        PS2_GUEST_CC void removeVehHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            HookScope scope(rdram, ctx, runtime);
            const uint32_t veh = GPR_U32(ctx, 4);
            applyGen(carKeepNow(veh & sa_guest::kKsegMask));
            if (spawn::deferVehicleRemoval(veh)) // in view: the removal waits until it is out of sight
            {
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            if (const float m = spawn::carBandMultiplier(g_gen.written); m > g_gen.written)
                setGenValue(m); // same band as the generator, or a car made at 100 x m would be removed at once
            spawn::removalBegin(0, veh, 1);
            if (!core::hook::callWhole(g_removeVehSite, g_origRemoveVeh, rdram, ctx, runtime))
                return; // the game finishes it later, with this multiplier; the next hook here puts the plain one back
            spawn::removalEnd(0, veh);
            applyGen();
        }
        PS2_GUEST_CC void visCamHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            applyGen();
            g_origVisCam(rdram, ctx, runtime);
            if (const float m = carRangeNow(); m > factor(g_distPct, kMinDistance, kMaxDistance))
                wrf(kVehDrawDistSq, 150.0f * 150.0f * g_gen.base * g_gen.base * m * m); // the full model still ends where it did
        }
        PS2_GUEST_CC void carGenHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!net::crowd::makesOwn()) // "out of range": no parked car either
            {
                SET_GPR_U32(ctx, 2, 0u);
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            if (const float m = carRangeNow(); m > factor(g_distPct, kMinDistance, kMaxDistance) && parkedFarHere(GPR_U32(ctx, 4) & sa_guest::kKsegMask))
            {
                const R5900Context in = *ctx;
                applyGen(m);
                g_origCarGen(rdram, ctx, runtime);
                if (g_checkpointUnwind || (GPR_U32(ctx, 2) & 0xFFu))
                    return;
                *ctx = in; // not out there: nearer, as before
            }
            applyGen();
            g_origCarGen(rdram, ctx, runtime);
            if (!g_checkpointUnwind && (GPR_U32(ctx, 2) & 0xFFu) && !sa_guest::onMission()) // [sa] quiet traffic (not in a mission: its car must be there): in range, but its place is in plain sight: not now, the player looks away first
            {
                const uint32_t gen = GPR_U32(ctx, 4) & sa_guest::kKsegMask;
                if (inRam(gen, 16u))
                {
                    const uint32_t xy = rd32(gen + 4u);
                    const float at[3] = {static_cast<int16_t>(xy & 0xFFFFu) / 8.0f, static_cast<int16_t>(xy >> 16) / 8.0f, static_cast<int16_t>(rd32(gen + 8u) & 0xFFFFu) / 8.0f};
                    HookScope scope(rdram, ctx, runtime);
                    if (spawn::parkedCarInSight(at))
                        SET_GPR_U32(ctx, 2, 0u);
                }
            }
        }

        // AddToPopulation reads both multipliers (cars: whether to add the occupants of passing cars)
        PS2_GUEST_CC void addPopHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_addPopCalls.fetch_add(1, std::memory_order_relaxed);
            if (!net::crowd::makesOwn()) // [sa] multiplayer: another player's game fills the streets here
            {
                SET_GPR_U32(ctx, 2, 0u);
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            // fps-independent: one call per 1/30 s of game time; [sa] at a raised ped density (SA_PED_TRIES=0: no) one per 1/30 s / density,
            // at most one per frame: AddToPopulation places at most one ped (or group) per call and most calls place none
            const PedScale scale = pedScaleNow();
            if (!spawn::timeGate(0, scale.tries))
            {
                SET_GPR_U32(ctx, 2, 0u);
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            if (!poolsHaveRoom(false))
            {
                g_skipPed.fetch_add(1, std::memory_order_relaxed);
                SET_GPR_U32(ctx, 2, 0u); // nothing added
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            // [sa] Pedestrian density that works (SA_PED_ZONES=0 = only PedDensityMultiplier, as before). AddToPopulation's cap is
            // min(MaxNumberOfPedsInUse, the zone's group numbers summed) x PedDensityMultiplier, but the ped it then makes is chosen by
            // CPopCycle::FindNewPedType (0x4F38C0), which gives a group only while that group's count is below its own zone number
            // ($gp+0x150C: 0x320 count, +0x1510: the gang counts, +0x1514: 0x318, +0x1518: 0x310 + 0x314) - unscaled. At 300% the cap
            // tripled, the groups did not: 97% of the calls ended there and the streets had as many people as at 100%. During the call
            // the group numbers and MaxNumberOfPedsInUse are scaled by the setting instead, and the multiplier
            // keeps the game's (mission's) own value: the cap is the same min(25, sum) x setting x mission, the groups follow it.
            // Indoors pedK is 1 (SA_PED_INDOOR_PS2=0: the setting): the cap there is the interior's own number and not held down by the zone's,
            // so a scaled one filled shops and casinos with that many more people, most of them at the attractors.
            const float pedK = scale.amount;
            constexpr uint32_t kCaps[2] = {kMaxPeds, kMaxPedsInt};
            if (g_pedZones)
            {
                apply(g_pedDen, 1.0f);
                for (Scaled &z : g_zonePeds)
                    apply(z, pedK);
                for (int i = 0; i < 2; ++i)
                    if (const int32_t now = static_cast<int32_t>(rd32(kCaps[i])), v = g_maxPeds[i].enter(now, pedK); v != now)
                        sa_guest::store<int32_t>(g_ram, kCaps[i], true, v);
            }
            else
                apply(g_pedDen, pedK);
            apply(g_carDen, factor(g_carPct, kMinDensity, kMaxDensity));
            g_pedBase.store(g_pedDen.base);
            g_carBase.store(g_carDen.base);
            const float zonePeds = rdf(kGp + 0x150Cu) + rdf(kGp + 0x1510u) + rdf(kGp + 0x1514u) + rdf(kGp + 0x1518u);
            // AddToPopulation's own cap (0x1AA738..0x1AA7E8): min(MaxNumberOfPedsInUse, zone peds) x PedDensityMultiplier (x 0.6 in some states); indoors the interior's
            // number alone
            const float pedCap = (rd32(::gtasa::addr::kCurrArea) ? static_cast<float>(static_cast<int>(rd32(kMaxPedsInt)))
                                                                 : std::min(static_cast<float>(static_cast<int>(rd32(kMaxPeds))), zonePeds)) *
                                 rdf(kPedDensity);
            g_pedCap.store(pedCap);
            // [sa] far people: every second call makes one out there while there is room, the other fills the streets near the player
            const float genNow = std::max(g_gen.written, 0.01f);
            g_walk = std::clamp(ctx->f[12] / (kRingMin * genNow), 1.0f, 1.5f);
            const float range = pedRangeNow(scale.distance), share = farShare(range, scale.distance);
            bool farCall = false;
            if (share > 0.0f && !g_counts.n && !g_checkpointUnwind)
            {
                const uint32_t pl = rd32(::gtasa::addr::worldrender::popspawn::kPlayerPed) & sa_guest::kKsegMask;
                const uint32_t m = pl ? rd32(pl + 0x14u) & sa_guest::kKsegMask : 0u;
                const float at[2] = {rdf(m ? m + 0x30u : pl + 4u), rdf(m ? m + 0x34u : pl + 8u)};
                int far[32] = {};
                const int n = pl ? countFar(kKeepDist * g_gen.written * g_walk, at, far) : 0;
                g_farPeds.store(n);
                g_farCap.store(pedCap * share);
                int used = 0, size = 0;
                farCall = pl && static_cast<float>(n) < pedCap * share && poolUse(kPedPoolPtr, used, size) && size - used >= kFarReserve && (++g_farTurn & 1u);
                showCounts(far, farCall, share);
                if (farCall)
                {
                    g_farCalls.fetch_add(1, std::memory_order_relaxed);
                    ctx->f[12] = kRingMin * g_gen.base * range * g_walk;
                    ctx->f[13] = kRingMax * g_gen.base * range * g_walk;
                    ctx->f[14] = ctx->f[15] = 0.0f; // nobody close by, out of view
                }
            }
            else
            {
                g_farPeds.store(0);
                g_farCap.store(0.0f);
            }
            // [sa] enough people near the player: no more of them in view there, only out of view. The ring in view is empty then, not 0: its outer
            // radius also says which path nodes are looked at for both (0x1E7558, 0x1E7808). The 10 units ring of a load fills everything.
            const float nearCount = static_cast<float>(static_cast<int>(rd32(kNumAmbientPeds))); // (of a near call: those beyond the old distance left out)
            if (g_nearOut && share > 0.0f && !farCall && !spawn::realistic() && !sa_guest::onMission() && starsNow() < kHuntStars &&
                ctx->f[12] > 0.9f * kRingMin * genNow && nearCount >= kNearEnough * pedCap)
            {
                ctx->f[12] = ctx->f[13] + 1.0f;
                g_nearHeld.fetch_add(1, std::memory_order_relaxed);
            }
            int before = 0, after = 0, slots = 0;
            poolUse(kPedPoolPtr, before, slots);
            spawn::begin(spawn::Source::PedGen);
            g_origAddPop(rdram, ctx, runtime);
            spawn::end(spawn::Source::PedGen, g_checkpointUnwind);
            if (farCall && poolUse(kPedPoolPtr, after, slots) && after > before)
                g_farMade.fetch_add(static_cast<uint32_t>(after - before), std::memory_order_relaxed);
            if (!g_checkpointUnwind)
            {
                g_counts.giveBack();
                if (farCall)
                    SET_GPR_U32(ctx, 2, 0u); // "below the cap" would put people at the attractors near the player: the other call's business
            }
            if (g_pedZones && !g_checkpointUnwind)
            {
                for (Scaled &z : g_zonePeds)
                    restore(z);
                for (int i = 0; i < 2; ++i)
                    if (const int32_t now = static_cast<int32_t>(rd32(kCaps[i])), v = g_maxPeds[i].leave(now); v != now)
                        sa_guest::store<int32_t>(g_ram, kCaps[i], true, v);
            }
            // pedcalls= below / at the cap. v0 = AddToPopulation's own "below the cap" (s0, set at 0x1AA7F4); the peds it made are counted by `popwatch` (ped gen=)
            if (!farCall)
                ((GPR_U32(ctx, 2) & 0xFFu) ? g_pedBelowCap : g_pedAtCap).fetch_add(1, std::memory_order_relaxed);
            restore(g_pedDen);
            restore(g_carDen);
        }

        core::hook::WholeSite g_genCarSite{"car generator", core::hook::WholeSite::Kind::Watch};
        PS2_GUEST_CC void genCarHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_genCarCalls.fetch_add(1, std::memory_order_relaxed);
            if (!net::crowd::makesOwn() || !spawn::timeGate(1))
            {
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            if (!poolsHaveRoom(true))
            {
                g_skipCar.fetch_add(1, std::memory_order_relaxed);
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            applyGen();
            apply(g_carDen, factor(g_carPct, kMinDensity, kMaxDensity));
            g_carBase.store(g_carDen.base);
            farCarsBegin();
            if (const float m = spawn::carBandMultiplier(g_gen.written); m > g_gen.written) // [sa] ahead: band beyond the draw range
                setGenValue(m);
            int before = 0;
            for (uint32_t a : kCarCounts)
                before += static_cast<int>(rd32(a));
            const int numRandom = static_cast<int>(rd32(kCarCounts[0]));
            const float cap = static_cast<float>(static_cast<int>(rd32(kMaxCars))) * rdf(kCarDensity);
            spawn::begin(spawn::Source::CarGen);
            core::hook::callWhole(g_genCarSite, g_origGenCar, rdram, ctx, runtime);
            spawn::end(spawn::Source::CarGen);
            g_farCarCall = false;
            int after = 0;
            for (uint32_t a : kCarCounts)
                after += static_cast<int>(rd32(a));
            if (after > before)
            {
                g_genMade.fetch_add(1, std::memory_order_relaxed);
                clampNewCarCurveTime();
            }
            else if (numRandom >= 30)
                g_genNoneCeil.fetch_add(1, std::memory_order_relaxed);
            else if (static_cast<float>(before) >= cap)
                g_genNoneCap.fetch_add(1, std::memory_order_relaxed);
            else
                g_genNoneOther.fetch_add(1, std::memory_order_relaxed);
            applyGen(); // back to the plain multiplier (also after a rejected spawn lowered it)
            restore(g_carDen);
        }

        bool hook(PS2Runtime &runtime, uint32_t addr, PS2Runtime::RecompiledFunction fn, PS2Runtime::RecompiledFunction &orig)
        {
            return core::hook::replace(runtime, addr, fn, orig, "population", "population");
        }

        // `density peds`: the player's x,y,z, then per person of the streets on foot: pool handle, distance, height above the player, upward speed, clump
        // fading out, ms unseen (capped), opacity 0..255; a read while the game runs: for measuring, not for decisions
        std::string pedList()
        {
            const auto place = [](uint32_t e) {
                const uint32_t m = rd32(e + 0x14u) & sa_guest::kKsegMask;
                return m ? m + 0x30u : e + 4u;
            };
            const uint32_t pl = rd32(::gtasa::addr::worldrender::popspawn::kPlayerPed) & sa_guest::kKsegMask, pool = rd32(kPedPoolPtr) & sa_guest::kKsegMask;
            if (!pl || !pool)
                return "error no player";
            const float at[3] = {rdf(place(pl)), rdf(place(pl) + 4u), rdf(place(pl) + 8u)};
            const uint32_t objs = rd32(pool) & sa_guest::kKsegMask, flags = rd32(pool + 4u) & sa_guest::kKsegMask, n = std::min(rd32(pool + 8u), 512u);
            char t[96];
            std::snprintf(t, sizeof(t), "ok %.1f,%.1f,%.1f", at[0], at[1], at[2]);
            std::string out = t;
            for (uint32_t i = 0; i < n && inRam(flags, n) && inRam(objs, n * kPedBytes); ++i)
            {
                const uint32_t ped = objs + i * kPedBytes;
                if ((g_ram[flags + i] & 0x80u) || ped == pl || judgedDistance(ped, at) < -50.0f)
                    continue;
                if ((rd32(ped + ::gtasa::addr::net::kPedFlags) & ::gtasa::addr::net::kPedInVehicle) || (rd32(ped + ::gtasa::addr::kPedMadeBy) & 0xFFu) != 1u)
                    continue;
                const uint32_t p = place(ped);
                const float dx = rdf(p) - at[0], dy = rdf(p + 4u) - at[1];
                std::snprintf(t, sizeof(t), " %u,%.1f,%.1f,%.2f,%d,%.0f,%d", i << 8 | g_ram[flags + i], std::sqrt(dx * dx + dy * dy), rdf(p + 8u) - at[2], rdf(ped + 0x4Cu),
                              (g_ram[ped + kPedFadeByte] & 8u) ? 1 : 0, std::min(spawn::pedUnseenMs(ped), 99999.0),
                              alphaAt(ped) ? static_cast<int>(rd32(alphaAt(ped))) : -1);
                out += t;
            }
            return out;
        }

        void addDensityCommand()
        {
            // density [reset] -> ok ped=<setting>x<game> car=... dist=... peds=<pool used>/<size> (max) vehs=... ambient ...
            ps2control::addCommand("density", [](const std::string &args, ps2control::Reply reply) {
                if (args.rfind("reset", 0) == 0)
                {
                    sa_atomic::storeZero(g_maxPedUsed, g_maxVehUsed, g_skipPed, g_skipCar, g_addPopCalls, g_genCarCalls,
                                         g_genMade, g_genNoneCap, g_genNoneCeil, g_genNoneOther, g_pedBelowCap, g_pedAtCap);
                }
                if (args.rfind("peds", 0) == 0)
                    return reply(pedList());
                int cars = 0;
                for (uint32_t a : kCarCounts)
                    cars += static_cast<int>(rd32(a));
                int pu = 0, ps = 0, vu = 0, vs = 0;
                poolUse(kPedPoolPtr, pu, ps); // a read: the game thread may change it meanwhile (counts only)
                poolUse(kVehPoolPtr, vu, vs);
                char buf[2000];
                std::snprintf(buf, sizeof(buf),
                              "ok %s ped=%.2fx%.2f car=%.2fx%.2f dist=%.2f gen=%.3f/%.3f peds=%d/%d max=%d vehs=%d/%d max=%d "
                              "ambient_peds=%d ambient_cars=%d random_cars=%d maxpeds=%d/%d maxcars=%d guard=%d skip=%u/%u calls=%u/%u",
                              g_on ? "on" : "off", factor(g_pedPct, kMinDensity, kMaxDensity), g_pedBase.load(), factor(g_carPct, kMinDensity, kMaxDensity),
                              g_carBase.load(), factor(g_distPct, kMinDistance, kMaxDistance), g_genEff.load(), g_genBase.load(), pu, ps,
                              g_maxPedUsed.load(), vu, vs, g_maxVehUsed.load(), static_cast<int>(rd32(kNumAmbientPeds)), cars,
                              static_cast<int>(rd32(kCarCounts[0])), static_cast<int>(rd32(kMaxPeds)), static_cast<int>(rd32(kMaxPedsInt)),
                              static_cast<int>(rd32(kMaxCars)), g_guardOn.load() ? 1 : 0, g_skipPed.load(), g_skipCar.load(),
                              g_addPopCalls.load(), g_genCarCalls.load());
                // [sa] cargen=<made>/<none: ambient at the cap>/<none: 30 random cars>/<none with room: no car made> zonecap=<popcycle car numbers>
                // x the multiplier; the cars are held back by the cap when most calls end in "at the cap", by something else (model / node / view) otherwise
                size_t n = std::strlen(buf);
                std::snprintf(buf + n, sizeof(buf) - n, " pedzones=%d pedcalls=%u/%u zonepeds=%.2f,%.2f,%.2f,%.2f pedcap=%.1f", g_pedZones ? 1 : 0, g_pedBelowCap.load(), g_pedAtCap.load(), rdf(kGp + 0x150Cu), rdf(kGp + 0x1510u), rdf(kGp + 0x1514u), rdf(kGp + 0x1518u), g_pedCap.load());
                n = std::strlen(buf);
                // area= the interior (0 outside), pedscale= what peds are multiplied by there, capleft= scaled caps found still standing (a call cut short)
                std::snprintf(buf + n, sizeof(buf) - n, " area=%u pedscale=%.2f indoor_ps2=%d capleft=%u", rd32(::gtasa::addr::kCurrArea), pedScaleNow().amount, g_indoorPs2 ? 1 : 0,
                              g_maxPeds[0].leftovers + g_maxPeds[1].leftovers);
                n = std::strlen(buf);
                // [sa] far people: pedrange= x the game's distances, farpeds= there / their cap, farcalls= calls / people made, unmarked= put-off removals not faded out
                std::snprintf(buf + n, sizeof(buf) - n, " pedrange=%.2f walk=%.2f farpeds=%d/%.1f farcalls=%u/%u countslate=%u unmarked=%u fadein=%u fadeout=%u", g_range.load(), g_walk,
                              g_farPeds.load(), g_farCap.load(), g_farCalls.load(), g_farMade.load(), g_countsLate.load(), g_unmarked.load(), g_fadeIn.load(), g_fadeOut.load());
                n = std::strlen(buf);
                // [sa] nearheld= calls that made nobody in view near the player; far cars: carrange= x the game's distances, farcars= there, farroads= looks for a road out there / found
                std::snprintf(buf + n, sizeof(buf) - n, " nearheld=%u carrange=%.2f farcars=%d farroads=%u/%u", g_nearHeld.load(), g_carRange.load(), g_farCars.load(), g_farLooks.load(), g_farRoads.load());
                n = std::strlen(buf);
                std::snprintf(buf + n, sizeof(buf) - n, " curvefix=%d rebased=%u genclamped=%u timer_ms=%u", g_curveFix ? 1 : 0, g_curveRebased.load(),
                              g_genClamped.load(), rd32(::gtasa::addr::kTimerMs));
                n = std::strlen(buf);
                std::snprintf(buf + n, sizeof(buf) - n, " los_defer=%d los_cut=%u los_cut_locked=%u heaplock=%d", g_losDefer ? 1 : 0, g_losCut.load(),
                              g_losCutLocked.load(), ::gtasa::drawdist::heapLockDepth());
                n = std::strlen(buf);
                std::snprintf(buf + n, sizeof(buf) - n, " cargen=%u/%u/%u/%u zonecars=%.2f,%.2f,%.2f,%.2f cap=%.1f", g_genMade.load(), g_genNoneCap.load(), g_genNoneCeil.load(),
                              g_genNoneOther.load(), rdf(kGp + 0x151Cu), rdf(kGp + 0x1520u),
                              rdf(kGp + 0x1524u), rdf(kGp + 0x1528u),
                              static_cast<float>(static_cast<int>(rd32(kMaxCars))) * g_carBase.load() * factor(g_carPct, kMinDensity, kMaxDensity));
                reply(buf);
            });
        }

        void addPopwatchCommand()
        {
            // popwatch [reset | log N | policy on|off] -> counters of spawns / despawns against the real view (sa_popspawn.cpp)
            ps2control::addCommand("popwatch", [](const std::string &args, ps2control::Reply reply) {
                char buf[4096];
                if (args.rfind("reset", 0) == 0)
                    spawn::resetStats();
                else if (args.rfind("log", 0) == 0)
                {
                    spawn::logLines(std::max(1, std::atoi(args.c_str() + 3)), buf, sizeof(buf));
                    reply(buf);
                    return;
                }
                else if (args.rfind("who", 0) == 0)
                {
                    std::string o = "ok CWorld::Remove callers (return address:count)";
                    std::lock_guard<std::mutex> lock(g_whoMu);
                    for (const auto &[ra, n] : g_who)
                    {
                        char t[48];
                        std::snprintf(t, sizeof(t), " %06x:%u", ra, n);
                        o += t;
                    }
                    if (args.find("reset") != std::string::npos)
                        g_who.clear();
                    return reply(o);
                }
                else if (args.rfind("cam", 0) == 0)
                {
                    // the scene's RwCamera: view window, offset, near / far (RenderWare 3 layout) - what the picture really shows
                    const uint32_t cam = drawdist::rwCamera();
                    std::string o = "ok rwcamera=" + std::to_string(cam);
                    for (uint32_t off = 0x50; off <= 0x80 && cam; off += 4)
                    {
                        char t[48];
                        std::snprintf(t, sizeof(t), " %02x:%g", off, rdf(cam + off));
                        o += t;
                    }
                    return reply(o);
                }
                else if (args.rfind("drive", 0) == 0)
                {
                    char file[512] = {};
                    float speed = 0;
                    if (args.find("stop") != std::string::npos)
                    {
                        spawn::driveStop();
                        return reply("ok stopped");
                    }
                    if (std::sscanf(args.c_str(), "drive %511s %f", file, &speed) != 2)
                        return reply("error usage: popwatch drive <route file> <m/s> | drive stop");
                    return reply(spawn::driveStart(file, speed));
                }
                else if (args.rfind("policy", 0) == 0)
                    spawn::setRealistic(args.find("off") == std::string::npos);
                spawn::statsLine(buf, sizeof(buf));
                reply(buf);
            });
        }
    }

    void setPedDensityPercent(int percent) { g_pedPct.store(std::clamp(percent, kMinDensity, kMaxDensity)); }
    void setCarDensityPercent(int percent) { g_carPct.store(std::clamp(percent, kMinDensity, kMaxDensity)); }
    void setSpawnDistancePercent(int percent) { g_distPct.store(std::clamp(percent, kMinDistance, kMaxDistance)); }

    void install(PS2Runtime &runtime)
    {
        gtasa::diag::health::add("population", "traffic / ped density, spawn distance (SA_POPULATION=0: off)",
                                 sa_env::defaultOn("SA_POPULATION"));
        // [sa] traffic cars turning round with a large CTimer (curveHook): installed with or without the density hooks
        g_ram = runtime.memory().getRDRAM();
        g_curveFix = sa_env::defaultOn("SA_CAR_CURVE_TIME");
        if (g_curveFix)
            hook(runtime, kFnCarCurveSetup, &curveHook, g_origCurve);
        if (sa_env::off("SA_POPULATION"))
        {
            std::fprintf(stderr, "[sa-population] off (SA_POPULATION=0)\n");
            g_ram = runtime.memory().getRDRAM();
            addDensityCommand(); // counts only
            return;
        }
        g_ram = runtime.memory().getRDRAM();
        spawn::init(g_ram, PS2_RAM_SIZE, &setGenValue);
        spawn::setLineTest(&lineTest);
        if (sa_env::off("SA_POP_GUARD"))
            g_guardOn.store(false);
        g_pedTries = sa_env::defaultOn("SA_PED_TRIES");
        g_pedZones = sa_env::defaultOn("SA_PED_ZONES");
        g_rangeOn = sa_env::defaultOn("SA_PED_RANGE");
        g_holdFade = sa_env::defaultOn("SA_PED_HOLD_FADE");
        g_copLimit = sa_env::defaultOn("SA_PED_COP_LIMIT");
        g_farFade = sa_env::defaultOn("SA_PED_FAR_FADE");
        g_nearOut = sa_env::defaultOn("SA_PED_NEAR_OUT");
        g_carRangeOn = sa_env::defaultOn("SA_CAR_RANGE") && hook(runtime, kFnCarCreationCoors, &carCoorsHook, g_origCoors);
        g_indoorPs2 = sa_env::defaultOn("SA_PED_INDOOR_PS2");
        g_pedPct.store(sa_env::intClamped("SA_PED_DENSITY", g_pedPct.load(), kMinDensity, kMaxDensity));
        g_carPct.store(sa_env::intClamped("SA_CAR_DENSITY", g_carPct.load(), kMinDensity, kMaxDensity));
        g_distPct.store(sa_env::intClamped("SA_SPAWN_DIST", g_distPct.load(), kMinDistance, kMaxDistance));
        const bool ok = hook(runtime, kFnAddToPopulation, &addPopHook, g_origAddPop) &&
                        hook(runtime, kFnGenerateOneCar, &genCarHook, g_origGenCar) &&
                        hook(runtime, kFnPopulationUpdate, &popUpdateHook, g_origPopUpdate) &&
                        hook(runtime, kFnManagePed, &managePedHook, g_origManagePed) &&
                        hook(runtime, kFnRemoveVehicle, &removeVehHook, g_origRemoveVeh) &&
                        hook(runtime, kFnVisCamera, &visCamHook, g_origVisCam) &&
                        hook(runtime, kFnCarGenRange, &carGenHook, g_origCarGen) &&
                        hook(runtime, kFnIsOnScreen, &onScreenHook, g_origOnScreen) &&
                        hook(runtime, kFnWorldRemove, &worldRemoveHook, g_origWorldRemove);
        g_on = true;
        std::fprintf(stderr, "[sa-population] %s: ped density %d%%, traffic density %d%%, spawn distance %d%%, pool guard %s\n",
                     ok ? "on" : "partly on", g_pedPct.load(), g_carPct.load(), g_distPct.load(), g_guardOn.load() ? "on" : "off");

        addDensityCommand();
        addPopwatchCommand();
    }

    void registerSettings()
    {
        using settings::Type;
        const std::vector<settings::Choice> density = {{"25%", 25},   {"50%", 50},   {"75%", 75},   {"100% (PS2)", 100},
                                                       {"125%", 125}, {"150%", 150}, {"175%", 175}, {"200%", 200},
                                                       {"250%", 250}, {"300%", 300}};
        const settings::Rows gamePopulation{"Game", "Population"}; // util/settings_rows.h
        gamePopulation.choice("game.traffic_density", "Traffic density",
                              "How many cars drive around. 100 % is the PS2.",
                              density, kDefaultCarDensity, "SA_CAR_DENSITY", [](int v) { setCarDensityPercent(v); });

        gamePopulation.choice("game.ped_density", "Pedestrian density",
                              "How many people walk around. 100 % is the PS2.",
                              density, kDefaultPedDensity, "SA_PED_DENSITY", [](int v) { setPedDensityPercent(v); });

        gamePopulation.choice("game.spawn_distance", "Spawn distance",
                              "How far away cars and people appear and disappear.",
                              {{"100% (PS2)", 100}, {"125%", 125}, {"150%", 150}, {"175%", 175}, {"200%", 200}},
                              kDefaultSpawnDistance, "SA_SPAWN_DIST", [](int v) { setSpawnDistancePercent(v); });

        // default 0: [sa] off for new installs; players with an sa.ini keep on
        settings::Spec s = gamePopulation.spec("game.realistic_spawning", "Realistic spawning",
                                               "Cars and people appear and vanish only out of sight.",
                                               Type::Toggle, 0, "SA_REALISTIC_SPAWN");
        s.legacyDefault = 1;
        s.onChange = [](int v) { spawn::setRealistic(v != 0); };
        settings::add(s);
    }
}
