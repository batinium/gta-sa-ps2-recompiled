// [sa] See sa_net_watch.h.
#include "game/sa_net_watch.h"

#include "game/sa_net_crowd.h"
#include "game/sa_net_fight.h"
#include "game/sa_net_world.h"
#include "util/clock.h"
#include "util/strfmt.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <vector>

namespace gtasa::net::watch
{
    namespace
    {
        using namespace world;
        using sa_net::PlayerState;

        enum : uint16_t
        {
            kCharVisible = 0x0337, kCarVisible = 0x0338, kFreezeChar = 0x04D7, kFreezeCar = 0x0519, kCharTo = 0x00A1, kCarTo = 0x00AB, kLoadScene = 0x03CB, kGroundZ = 0x02CE,
            kNeedGround = 0x04E4, kCameraBack = 0x02EB, kCameraBehind = 0x0373, kCarInAir = 0x01F3, kCarInWater = 0x02BF, kCharInWater = 0x04AD, kAreaTaken = 0x0339, kClearArea = 0x0395,
        };
        constexpr float kAbove = 25.0f;        // metres over the one watched: out of the reach of pickups and of water
        constexpr float kFar = 150.0f;         // a jump this long: the streets there are loaded at once
        constexpr double kGroundMs = 6000.0, kNobodyMs = 5000.0;

        enum class Phase { Off, On, Back };
        std::atomic<Phase> g_phase{Phase::Off};
        std::atomic<bool> g_ghost{false}, g_getOut{false};
        std::string g_mod, g_streetsMod; // whose script asked
        int g_want = -1;     // whom it wants to watch
        int g_at = -1;       // who is watched
        int32_t g_ped = 0, g_car = 0; // this player's, as they were at the start; car 0: on foot
        uint8_t g_proofs[2] = {};     // the person's, the car's
        struct Spot
        {
            bool have = false;
            float pos[3] = {}, quat[4] = {0, 0, 0, 1};
        };
        Spot g_spot; // where this player comes back to: the last place where they stood on dry ground
        std::vector<Spot> g_before; // the ones before it, the newest first: a car of the street may stand at the last one by then
        double g_spotAgain = 0, g_moveAgain = 0, g_backAt = 0, g_groundAgain = 0, g_nobodySince = 0, g_landUntil = 0;
        bool g_ground = false; // the street at g_spot is there
        uint32_t g_world = 0;  // Around::world when it began
        uint32_t g_turn = 0;   // answers to an older question do not count
        // the camera
        struct Subject
        {
            uint32_t entity = 0;
            bool person = false, have = false;
            float pos[3] = {}, heading = 0;
        };
        Subject g_subject;
        bool g_camHave = false;
        float g_camHeading = 0, g_camPitch = 0, g_camAt[3] = {}, g_camFrom[3] = {}, g_camFloor = -1e9f;
        double g_camLast = 0;

        uint32_t me() { return rd32(a::kPlayersPed); }
        Spot spotOf(uint32_t entity) // upright, as it stands
        {
            Spot s;
            float q[4], r[3][3];
            readPose(entity, s.pos, q);
            quatToMatrix(q, r);
            const float half = std::atan2(-r[1][0], r[1][1]) * 0.5f;
            s.quat[2] = std::sin(half), s.quat[3] = std::cos(half), s.have = true;
            return s;
        }
        float spotHeading(const Spot &s) { return 2.0f * std::atan2(s.quat[2], s.quat[3]); }

        // a ghost drives about: where did it last stand on its wheels, not in the water
        void noteSpot(double now)
        {
            const uint32_t ped = me(), car = ped ? vehicleOf(ped) : 0, it = car ? car : ped;
            if (!it || now < g_spotAgain)
                return;
            g_spotAgain = now + 300.0;
            const Spot s = spotOf(it);
            if (!g_spot.have) // at the finish: better than nothing
                g_spot = s;
            float up[3], speed[3];
            readVec(rd32(it + n::kEntMatrix) + 0x20u, up), readVec(it + n::kMoveSpeed, speed);
            if (up[2] < 0.8f || std::fabs(speed[2]) * kSpeedUnit > 3.0f || (!car && !(rd32(ped + n::kPedFlags) & n::kPedOnGround)))
                return;
            const uint32_t turn = g_turn;
            const auto dry = [s, turn](const script::Result &r) {
                if (turn != g_turn || g_phase != Phase::Off || (r.ok && r.cond != 0))
                    return;
                if (g_spot.have && (g_before.empty() || metresApart(g_before[0].pos, s.pos) > 8.0f))
                    g_before.insert(g_before.begin(), g_spot);
                if (g_before.size() > 4)
                    g_before.pop_back();
                g_spot = s;
            };
            if (!car)
                return (void)script::call(kCharInWater, {i(scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, ped))}, dry);
            const int32_t h = scriptHandleOf(a::kVehPoolPtr, a::kVehPoolStride, car);
            script::call(kCarInAir, {i(h)}, [h, dry](const script::Result &r) {
                if (r.ok && r.cond == 0)
                    script::call(kCarInWater, {i(h)}, dry);
            });
        }

        void moveTo(const float pos[3]) { g_car ? run(kCarTo, {i(g_car), f(pos[0]), f(pos[1]), f(pos[2])}) : run(kCharTo, {i(g_ped), f(pos[0]), f(pos[1]), f(pos[2])}); }
        // every frame while away: touches nothing, is not hurt, does not move by itself
        void holdStill()
        {
            const float still[3] = {};
            for (const uint32_t e : {pedOf(g_ped), carOf(g_car)})
                if (e)
                {
                    setEntityFlag(e, n::kEntCollides, false), setEntityFlag(e, n::kEntVisible, false); // (who sits in a car is made visible again by the game)
                    sa_guest::wr8(e + a::kPhysProofs, static_cast<uint8_t>(sa_guest::rd8(e + a::kPhysProofs) | a::kPhysProofsAll));
                    writeVec(e + n::kMoveSpeed, still), writeVec(e + n::kTurnSpeed, still);
                }
        }
        void hide(bool on)
        {
            run(kCharVisible, {i(g_ped), i(!on)});
            run(kFreezeChar, {i(g_ped), i(on)});
            if (g_car)
                run(kCarVisible, {i(g_car), i(!on)}), run(kFreezeCar, {i(g_car), i(on)});
        }
        bool begin()
        {
            const uint32_t ped = me(), car = ped ? vehicleOf(ped) : 0;
            if (!ped || (car && rd32(car + n::kVehDriver) != ped) || (!car && rd32(ped + n::kPedFlags) & n::kPedInVehicle) || taskOf(ped, n::kEnterAsDriverVtbl) || taskOf(ped, n::kEnterAsPassengerVtbl))
                return false;
            g_ped = scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, ped), g_car = scriptHandleOf(a::kVehPoolPtr, a::kVehPoolStride, car);
            if (!g_ped || (car && !g_car))
                return false;
            g_proofs[0] = sa_guest::rd8(ped + a::kPhysProofs) & a::kPhysProofsAll;
            if (car)
            {
                g_proofs[1] = sa_guest::rd8(car + a::kPhysProofs) & a::kPhysProofsAll;
                if (rdf(car + n::kVehHealth) < 300.0f) // it would burn and blow up meanwhile
                    wrf(car + n::kVehHealth, 300.0f);
            }
            if (!g_spot.have)
                g_spot = spotOf(car ? car : ped);
            ++g_turn;
            g_at = -1, g_camHave = false, g_moveAgain = 0, g_phase = Phase::On;
            hide(true);
            return true;
        }
        void beginBack(double now)
        {
            ++g_turn;
            g_phase = Phase::Back, g_at = -1, g_backAt = now, g_groundAgain = 0, g_ground = false, g_camHave = false;
            g_subject = {};
            g_subject.have = true, g_subject.person = !g_car, g_subject.heading = spotHeading(g_spot);
            std::copy(g_spot.pos, g_spot.pos + 3, g_subject.pos);
            const float over[3] = {g_spot.pos[0], g_spot.pos[1], g_spot.pos[2] + kAbove};
            moveTo(over);
            run(kLoadScene, {f(g_spot.pos[0]), f(g_spot.pos[1]), f(g_spot.pos[2])});
        }
        // THE way back, whatever ended it: the car and the person are seen, solid and free again, at their place; the camera and the buttons are the game's
        void putBack()
        {
            const uint32_t ped = pedOf(g_ped), car = carOf(g_car);
            const float still[3] = {};
            float from[3];
            if (const uint32_t it = car ? car : ped; it && (entityPosition(it, from), metresApart(from, g_spot.pos) > 3.0f)) // at once, not by way of Back
                moveTo(g_spot.pos);
            if (car)
            {
                placeCar(car, g_spot.pos, still, g_spot.quat);
                setEntityFlag(car, n::kEntCollides, true);
                sa_guest::wr8(car + a::kPhysProofs, static_cast<uint8_t>((sa_guest::rd8(car + a::kPhysProofs) & ~a::kPhysProofsAll) | g_proofs[1]));
            }
            if (ped)
            {
                const bool foot = !(rd32(ped + n::kPedFlags) & n::kPedInVehicle);
                if (foot)
                    turnPerson(ped, spotHeading(g_spot)), placeEntity(ped, g_spot.pos, still);
                setEntityFlag(ped, n::kEntCollides, foot); // (who sits in a car touches nothing)
                sa_guest::wr8(ped + a::kPhysProofs, static_cast<uint8_t>((sa_guest::rd8(ped + a::kPhysProofs) & ~a::kPhysProofsAll) | g_proofs[0]));
                run(kCharVisible, {i(g_ped), i(1)}), run(kFreezeChar, {i(g_ped), i(0)});
                if (foot)
                    run(kClearTasks, {i(g_ped)});
            }
            if (car)
                run(kCarVisible, {i(g_car), i(1)}), run(kFreezeCar, {i(g_car), i(0)});
            run(kCameraBack, {}), run(kCameraBehind, {});
            ++g_turn;
            g_landUntil = sa_clock::nowMsF() + 1500.0;
            g_phase = Phase::Off, g_at = -1, g_ped = g_car = 0, g_subject = {}, g_camHave = false;
        }
        void askGround(const float pos[3], float above, std::function<void(float)> then)
        {
            const uint32_t turn = g_turn;
            script::call(kGroundZ, {f(pos[0]), f(pos[1]), f(pos[2] + above), Arg::out()}, [turn, then](const script::Result &r) {
                if (turn == g_turn && r.ok && !r.out.empty())
                    then(r.out[0].asFloat());
            });
        }
        bool canSee(const Around &at, int p) { return p >= 0 && p < sa_net::kMaxPlayers && at.seen[p] && at.others[p].area == 0 && !(at.others[p].flags & PlayerState::Watching); }
        void goAlong(const Around &at)
        {
            if (!canSee(at, g_want))
                return; // the script has a moment to choose somebody else
            const PlayerState &s = at.others[g_want];
            if (g_at != g_want)
                g_at = g_want, g_camHave = false, g_moveAgain = 0;
            g_subject = {at.shown[g_at], !(s.flags & PlayerState::InVehicle), true, {s.pos[0], s.pos[1], s.pos[2]}, s.heading};
            if (s.flags & PlayerState::InVehicle)
            {
                float r[3][3];
                quatToMatrix(s.quat, r);
                g_subject.heading = std::atan2(-r[1][0], r[1][1]);
            }
            const uint32_t mine = g_car ? carOf(g_car) : pedOf(g_ped);
            if (!mine || at.now < g_moveAgain)
                return;
            float from[3];
            const float to[3] = {s.pos[0], s.pos[1], s.pos[2] + kAbove};
            entityPosition(mine, from);
            const float apart = metresApart(from, to);
            if (apart > 4.0f)
            {
                g_moveAgain = at.now + 150.0;
                moveTo(to);
                if (apart > kFar)
                    run(kLoadScene, {f(s.pos[0]), f(s.pos[1]), f(s.pos[2])}), g_moveAgain = at.now + 500.0;
                askGround(g_camFrom, 3.0f, [](float z) { g_camFloor = z != 0.0f ? z : -1e9f; });
            }
        }
    }

    void ghost(const std::string &mod, bool on)
    {
        if (on && !g_ghost)
            g_spot = {}, g_before.clear(), g_spotAgain = 0, ++g_turn;
        g_mod = mod, g_ghost = on;
    }
    void look(const std::string &mod, int player) { g_mod = mod, g_want = player; }
    void streets(const std::string &mod, bool empty) { g_streetsMod = mod, crowd::emptyStreets(empty); }
    void letGo(const std::string &mod)
    {
        if (g_streetsMod == mod)
            crowd::emptyStreets(false);
        if (g_mod == mod)
            g_ghost = false, g_want = -1;
        fight::endOf(mod);
    }
    bool away() { return g_phase != Phase::Off; }
    bool ghosting() { return g_ghost || away(); }
    int watched() { return g_phase == Phase::On ? (g_at >= 0 ? g_at : g_want) : g_phase == Phase::Back ? -1 : -2; }
    bool wants() { return g_want >= 0 && g_phase == Phase::Off; }
    bool holdsPad() { return away(); }
    bool takesGetOut() { return ghosting(); }
    void noteGetOut(bool down) { g_getOut = down; }
    bool getOutDown() { return g_getOut; }

    void markOwn(PlayerState &s)
    {
        if (crowd::emptied())
            s.flags |= PlayerState::NoStreets;
        if (!ghosting())
            return;
        s.flags |= PlayerState::Through;
        if (!away())
            return;
        s.flags = static_cast<uint16_t>(PlayerState::Through | PlayerState::Watching | (s.flags & PlayerState::NoStreets));
        s.seat = s.ride = s.radio = s.taken = 0, s.model = s.carHealth = 0;
        std::fill(std::begin(s.vel), std::end(s.vel), 0.0f);
    }

    void frame(const Around &at)
    {
        if (!at.connected)
            g_ghost = false, g_want = -1, crowd::emptyStreets(false);
        if (g_spot.have && (away() || at.now < g_landUntil)) // a car up there would be flying, the game says how far and pays for it
            sa_guest::wr32(a::kPlayerAirMs, 0), writeVec(a::kPlayerAirFrom, g_spot.pos);
        if (g_phase == Phase::Off)
        {
            if (g_ghost && at.free)
                noteSpot(at.now);
            if (g_want < 0 || !at.free || !canSee(at, g_want) || !begin())
                return;
            g_world = at.world;
        }
        const uint32_t ped = pedOf(g_ped);
        const bool other = at.world != g_world && ped && sa_guest::rd8(ped + n::kEntFlags) & n::kEntVisible;
        g_world = at.world;
        if (!ped || ped != me() || other) // another game was loaded: all of this went with the old one
        {
            g_phase = Phase::Off, g_want = -1, g_ghost = false, g_ped = g_car = 0, ++g_turn;
            return;
        }
        holdStill();
        if (!(rdf(ped + n::kPedHealth) > 0.0f)) // something killed the player all the same: the game has to see them
            return g_want = -1, putBack();
        if (g_phase == Phase::On)
        {
            g_nobodySince = canSee(at, g_want) ? 0 : g_nobodySince ? g_nobodySince : at.now;
            if (g_want < 0 || !at.free || (g_nobodySince && at.now - g_nobodySince > kNobodyMs))
                return g_want = -1, beginBack(at.now);
            return goAlong(at);
        }
        if (g_ground || at.now - g_backAt > kGroundMs)
            return putBack();
        if (at.now < g_groundAgain)
            return;
        g_groundAgain = at.now + 100.0;
        run(kNeedGround, {f(g_spot.pos[0]), f(g_spot.pos[1])});
        askGround(g_spot.pos, 1.0f, [](float z) {
            if (z == 0.0f || std::fabs(z - g_spot.pos[2]) >= 4.0f)
                return;
            const float *p = g_spot.pos; // put into a car that came by meanwhile, both would be thrown into the air
            const uint32_t turn = g_turn;
            script::call(kAreaTaken, {f(p[0] - 3.0f), f(p[1] - 3.0f), f(p[2] - 1.0f), f(p[0] + 3.0f), f(p[1] + 3.0f), f(p[2] + 2.0f), i(0), i(1), i(1), i(0), i(0)}, [turn](const script::Result &r) {
                if (turn != g_turn || g_phase != Phase::Back)
                    return;
                if (r.ok && r.cond == 1 && !g_before.empty())
                {
                    g_spot = g_before[0], g_before.erase(g_before.begin());
                    std::copy(g_spot.pos, g_spot.pos + 3, g_subject.pos);
                    return;
                }
                if (r.ok && r.cond == 1)
                    run(kClearArea, {f(g_spot.pos[0]), f(g_spot.pos[1]), f(g_spot.pos[2]), f(5.0f), i(0)});
                g_ground = true;
            });
        });
    }

    bool camera(float src[3], float front[3], float up[3])
    {
        if (!away() || !g_subject.have)
            return false;
        const double now = sa_clock::nowMsF();
        const float dt = static_cast<float>(std::clamp((now - g_camLast) / 1000.0, 0.001, 0.1));
        g_camLast = now;
        float at[3] = {g_subject.pos[0], g_subject.pos[1], g_subject.pos[2]}, heading = g_subject.heading, pitch = 0;
        if (const uint32_t m = g_subject.entity ? rd32(g_subject.entity + n::kEntMatrix) : 0; sa_guest::inRam(m, 0x40u)) // as the picture shows it
        {
            float fwd[3];
            readVec(m + n::kMatrixPos, at), readVec(m + 0x10u, fwd);
            if (std::fabs(fwd[0]) + std::fabs(fwd[1]) > 0.3f)
                heading = std::atan2(-fwd[0], fwd[1]);
            pitch = g_subject.person ? 0.0f : std::clamp(std::asin(std::clamp(fwd[2], -1.0f, 1.0f)), -0.5f, 0.5f);
        }
        if (!g_camHave || metresApart(at, g_camAt) > 40.0f)
            g_camHave = true, g_camHeading = heading, g_camPitch = pitch, g_camFloor = -1e9f;
        const float part = 1.0f - std::exp(-4.0f * dt);
        g_camHeading = sa_net::Interpolator::wrapAngle(g_camHeading + sa_net::Interpolator::wrapAngle(heading - g_camHeading) * part);
        g_camPitch += (pitch - g_camPitch) * part;
        const float away = g_subject.person ? 4.0f : 7.0f, high = g_subject.person ? 1.2f : 2.4f, flat = std::cos(g_camPitch) * away;
        src[0] = at[0] + std::sin(g_camHeading) * flat, src[1] = at[1] - std::cos(g_camHeading) * flat;
        g_camFrom[0] = src[0], g_camFrom[1] = src[1], g_camFrom[2] = at[2] - std::sin(g_camPitch) * away;
        src[2] = std::fmax(at[2] - std::sin(g_camPitch) * away + high, g_camFloor + 0.7f);
        const float to[3] = {at[0], at[1], at[2] + (g_subject.person ? 0.5f : 0.8f)};
        float length = 0;
        for (int k = 0; k < 3; ++k)
            front[k] = to[k] - src[k], length += front[k] * front[k], g_camAt[k] = at[k];
        length = std::fmax(0.1f, std::sqrt(length));
        for (int k = 0; k < 3; ++k)
            front[k] /= length;
        const float side = std::fmax(0.01f, std::hypot(front[0], front[1])), right[3] = {front[1] / side, -front[0] / side, 0.0f};
        up[0] = right[1] * front[2] - right[2] * front[1], up[1] = right[2] * front[0] - right[0] * front[2], up[2] = right[0] * front[1] - right[1] * front[0];
        return true;
    }

    std::string report()
    {
        const uint32_t ped = me(), car = ped ? vehicleOf(ped) : 0;
        const auto bits = [](uint32_t e) { return e ? (sa_guest::rd8(e + n::kEntFlags) & n::kEntCollides ? 1 : 0) + (sa_guest::rd8(e + n::kEntFlags) & n::kEntVisible ? 2 : 0) : -1; };
        // watch=phase,who,ghost; mine: the person's and the car's "touches 1, is drawn 2" (-1: none); spot: where they come back to
        return sa_str::fmt<128>(" watch=%d,%d,%d mine=%d,%d spot=%.1f,%.1f,%.1f", static_cast<int>(g_phase.load()), watched(), g_ghost ? 1 : 0, bits(ped), bits(car), g_spot.pos[0], g_spot.pos[1], g_spot.pos[2]);
    }
}
