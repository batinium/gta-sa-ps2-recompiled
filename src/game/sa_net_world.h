// [sa] What sa_net.cpp (the other players) and sa_net_crowd.cpp (the streets' cars and people) share: looking up people and cars by their
// script handle, rotations, and one-line script commands. Game thread.
#pragma once

#include "util/quat.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_script.h"
#include "game/sa_trainer_lists.h"
#include "game/sa_wideids.h"
#include "net/interp.h"
#include "net/protocol.h"
#include "net/things.h"

#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace gtasa::net::world
{
    namespace a = ::gtasa::addr;
    namespace n = ::gtasa::addr::net;
    using sa_guest::rd32;
    using sa_guest::rdf;
    using sa_guest::wrf;
    using script::Arg;

    constexpr float kSpeedUnit = 50.0f;        // the game's speeds are metres per 1/50 s
    constexpr float kCarHealthFloor = 400.0f;  // below 250 the game sets a car on fire; only the game it belongs to may decide that
    constexpr float kBodiesMeet = 0.45f, kBodiesApart = 0.85f; // two people who stand next to each other are about 0.7 m apart
    constexpr int kPedTypeCivilian = 4;
    constexpr int kReactsToNothing = 65542;    // the decision maker the disc's missions give to people who must not mind what happens

    // the script commands used; opcode numbers as on PC, the operands checked in hidden runs
    enum : uint16_t
    {
        kCreateChar = 0x009A, kCreateCharInCar = 0x0129, kCreatePassenger = 0x01C8, kDeleteChar = 0x009B, kCharProofs = 0x02AB, kCharHealth = 0x0223,
        kGiveWeapon = 0x01B2, kSetWeapon = 0x01B9, kGoTo = 0x05D3, kStandStill = 0x05BA, kJump = 0x05BC,
        kCreateCar = 0x00A5, kDeleteCar = 0x00A6, kCarColour = 0x0229, kCarProofs = 0x02AC, kLockDoors = 0x020A,
        kRequestModel = 0x0247, kModelLoaded = 0x0248, kModelDone = 0x0249,
        kWarpPassenger = 0x0430, kWarpOut = 0x0362, kSetTime = 0x00C0, kBlipForCoord = 0x018A, kRemoveBlip = 0x0164, kBlipColour = 0x0165,
        kBlipDisplay = 0x018B, kPedDone = 0x01C2, kCarDone = 0x01C3, kDriveBy = 0x0713, kAimAt = 0x0667, kShootAt = 0x0668, kCrouch = 0x04EB, kSetHeading = 0x0173, kExplodeCar = 0x020B, kClearTasks = 0x0687,
        kCharHurtBy = 0x051A, kCarHurtBy = 0x051C, kCharHurtForget = 0x054E, kCarHurtForget = 0x054F, kHeadShots = 0x0446, kDamageChar = 0x0851, kCharCollision = 0x0619, kBehaviour = 0x060B, kAccuracy = 0x02E2, kSetRadio = 0x041E,
    };

    // the address of a live person's / vehicle's data; 0 when the handle is gone
    inline uint32_t entityOf(uint32_t poolPtr, uint32_t stride, int32_t handle)
    {
        const uint32_t h = static_cast<uint32_t>(handle);
        if (!handle || !script::liveHandle(poolPtr, h))
            return 0;
        const uint32_t e = rd32(rd32(poolPtr)) + (h >> 8) * stride;
        return sa_guest::inRam(e, stride) && sa_guest::inRam(rd32(e + n::kEntMatrix), 0x40u) ? e : 0;
    }
    inline uint32_t pedOf(int32_t handle) { return entityOf(a::kPedPoolPtr, n::kPedPoolStride, handle); }
    inline uint32_t carOf(int32_t handle) { return entityOf(a::kVehPoolPtr, a::kVehPoolStride, handle); }
    // the running task of a person with this vtable; 0: none
    inline uint32_t taskOf(uint32_t ped, uint32_t vtable)
    {
        const uint32_t intel = ped ? rd32(ped + a::kPedIntelligence) : 0;
        for (uint32_t k = 0; intel && k < n::kIntelTaskCount; ++k)
            if (const uint32_t t = rd32(intel + n::kIntelTasks + 4 * k); sa_guest::inRam(t, 0x44u) && rd32(t) == vtable)
                return t;
        return 0;
    }
    // fn(address, script handle) for everything that lives in a pool
    template <class Fn>
    void eachOf(uint32_t poolPtr, uint32_t stride, Fn fn)
    {
        const uint32_t pool = rd32(poolPtr), first = rd32(pool), flags = rd32(pool + 4), size = std::min(rd32(pool + 8), 2000u);
        for (uint32_t s = 0; s < size; ++s)
            if (const uint32_t f = static_cast<uint32_t>(sa_guest::rd8(flags + s)); !(f & 0x80u))
                fn(first + s * stride, static_cast<int32_t>(s << 8 | f));
    }
    // the script handle of a person / car; 0: not in the pool
    inline int32_t scriptHandleOf(uint32_t poolPtr, uint32_t stride, uint32_t entity)
    {
        const uint32_t pool = rd32(poolPtr), first = rd32(pool);
        if (!entity || entity < first || (entity - first) % stride)
            return 0;
        const uint32_t slot = (entity - first) / stride;
        const int32_t h = static_cast<int32_t>(slot << 8 | sa_guest::rd8(rd32(pool + 4) + slot));
        return entityOf(poolPtr, stride, h) == entity ? h : 0;
    }
    inline void readVec(uint32_t at, float out[3])
    {
        for (uint32_t i = 0; i < 3; ++i)
            out[i] = rdf(at + 4 * i);
    }
    inline float metresApart(const float x[3], const float y[3]) { return std::hypot(x[0] - y[0], x[1] - y[1], x[2] - y[2]); }
    inline void writeVec(uint32_t at, const float v[3], float scale = 1.0f)
    {
        for (uint32_t i = 0; i < 3; ++i)
            wrf(at + 4 * i, v[i] * scale);
    }
    inline void entityPosition(uint32_t entity, float out[3])
    {
        const uint32_t m = rd32(entity + n::kEntMatrix);
        readVec(m ? m + n::kMatrixPos : entity + n::kEntPos, out);
    }

    using sa_util::matrixToQuat;
    using sa_util::quatToMatrix;

    // a ghost car can be made of it: the trains run on their track's own logic and cannot be made alone
    inline bool plainVehicle(int model)
    {
        for (const int train : {449, 537, 538, 569, 570, 590})
            if (model == train)
                return false;
        return model >= sa_net::kFirstVehicle && model <= sa_net::kLastVehicle;
    }

    // a pedestrian of the disc, who every player's game has (not the slots the story's characters are loaded into)
    inline bool knownPerson(int model)
    {
        static const std::vector<bool> known = [] {
            std::vector<bool> k(sa_net::kFirstVehicle);
            for (const auto &i : trainer::lists::peds())
                if (i.id > 0 && i.id < sa_net::kFirstVehicle && (i.id < 290 || i.id > 299))
                    k[static_cast<size_t>(i.id)] = true;
            return k;
        }();
        return model > 0 && model < sa_net::kFirstVehicle && known[static_cast<size_t>(model)];
    }

    inline Arg i(int32_t v) { return Arg::integer(v); }
    inline Arg paintOf(uint8_t colour) { return i(std::min<int32_t>(colour, static_cast<int32_t>(wideids::kCarColsCapacity) - 1)); } // the game looks it up in a table without asking whether it is there
    inline Arg f(float v) { return Arg::real(v); }
    // one script command whose answer nobody needs
    // false: the game's command list is full, nothing was asked
    inline bool tryRun(uint16_t op, std::vector<Arg> args) { return script::call(op, std::move(args), [](const script::Result &) {}); }
    inline void run(uint16_t op, std::vector<Arg> args) { tryRun(op, std::move(args)); }

    // a model to show somebody with; false: too many are on their way. Every one goes through here (sa_net::things::ModelsWanted)
    inline sa_net::things::ModelsWanted g_modelsWanted;
    inline bool askForModel(int model) { return g_modelsWanted.want(model) && tryRun(kRequestModel, {Arg::integer(model)}); }
    inline void modelUsed(int model) { g_modelsWanted.done(model), run(kModelDone, {Arg::integer(model)}); }

    // SET_CHAR_HEALTH 0 only queues the death as an event: somebody whom a car has just knocked over lived on until back on their feet (1.8 s)
    inline void killPerson(int32_t ped) { run(kDamageChar, {i(ped), i(5000), i(0)}); }

    // n::kEntCollides, n::kEntVisible of a person or a car
    inline void setEntityFlag(uint32_t entity, uint8_t bit, bool on)
    {
        const uint8_t flags = sa_guest::rd8(entity + n::kEntFlags);
        sa_guest::wr8(entity + n::kEntFlags, static_cast<uint8_t>(on ? flags | bit : flags & ~bit));
    }

    // a person's or car's rotation and place, read and written
    inline void readPose(uint32_t entity, float pos[3], float quat[4])
    {
        const uint32_t m = rd32(entity + n::kEntMatrix);
        float r[3][3];
        for (uint32_t k = 0; k < 3; ++k)
            readVec(m + 0x10u * k, r[k]);
        matrixToQuat(r, quat);
        readVec(m + n::kMatrixPos, pos);
    }
    inline void placeEntity(uint32_t entity, const float pos[3], const float vel[3])
    {
        writeVec(rd32(entity + n::kEntMatrix) + n::kMatrixPos, pos);
        writeVec(entity + n::kMoveSpeed, vel, 1.0f / kSpeedUnit);
    }
    // where a person faces: from the body (a script that turns somebody leaves the heading field alone), from the field when they lie
    inline float facingOf(uint32_t ped)
    {
        float fwd[3];
        readVec(rd32(ped + n::kEntMatrix) + 0x10u, fwd);
        const bool lying = std::fabs(fwd[0]) + std::fabs(fwd[1]) < 0.3f;
        return sa_net::Interpolator::wrapAngle(lying ? rdf(ped + n::kPedHeading) : std::atan2(-fwd[0], fwd[1]));
    }
    // A person who stands does not follow the heading field: the body is turned too. (The picture of somebody who does not move at all
    // still shows the old way, until kSetHeading.)
    inline void turnPerson(uint32_t ped, float heading)
    {
        const float c = std::cos(heading), s = std::sin(heading), right[3] = {c, s, 0}, fwd[3] = {-s, c, 0}, up[3] = {0, 0, 1};
        const uint32_t m = rd32(ped + n::kEntMatrix);
        writeVec(m, right), writeVec(m + 0x10u, fwd), writeVec(m + 0x20u, up);
        wrf(ped + n::kPedHeading, heading);
        wrf(ped + n::kPedTargetHeading, heading);
    }
    // the car this person sits in, 0: none
    inline uint32_t vehicleOf(uint32_t ped)
    {
        const uint32_t car = rd32(ped + n::kPedFlags) & n::kPedInVehicle ? rd32(ped + n::kPedVehicle) : 0;
        return sa_guest::inRam(car, a::kVehPoolStride) && sa_guest::inRam(rd32(car + n::kEntMatrix), 0x40u) ? car : 0;
    }
    // out of the car, onto the street beside it
    inline void putBeside(uint32_t ped, uint32_t car)
    {
        const uint32_t m = rd32(car + n::kEntMatrix);
        run(kWarpOut, {i(scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, ped)), f(rdf(m + 0x30u) + 2.2f * rdf(m)), f(rdf(m + 0x34u) + 2.2f * rdf(m + 4u)), f(rdf(m + 0x38u) + 0.3f)});
    }
    inline void placeCar(uint32_t car, const float pos[3], const float vel[3], const float quat[4])
    {
        float r[3][3];
        quatToMatrix(quat, r);
        const uint32_t m = rd32(car + n::kEntMatrix);
        for (uint32_t k = 0; k < 3; ++k)
            writeVec(m + 0x10u * k, r[k]);
        placeEntity(car, pos, vel);
        const float still[3] = {};
        writeVec(car + n::kTurnSpeed, still);
    }

    // metres a second -> the game's number for it: 0 stands, 4 walk, 6 run, 7 sprint
    constexpr float kWalksFrom = 0.5f;
    inline int gaitFor(float speed) { return speed < kWalksFrom ? 0 : speed < 3.0f ? 4 : speed < 7.5f ? 6 : 7; }

    // what keeps a copy's legs moving: the walk, run, sprint or stand that fits how it is moved, given anew now and then
    struct Gait
    {
        int now = 0; // gaitFor(); -1: something else, the next one is new
        float angle = 0;
        double until = 0;
        void fit(int32_t ped, const float pos[3], const float vel[3], double ms)
        {
            const float speed = std::hypot(vel[0], vel[1]);
            const int gait = gaitFor(speed);
            const float to = std::atan2(vel[1], vel[0]);
            float turn = std::fabs(to - angle);
            turn = std::fmin(turn, 2 * sa_net::kPi - turn);
            if (gait == now && (gait == 0 || (ms < until && turn < 0.35f)))
                return;
            now = gait, angle = to, until = ms + 2000.0;
            if (gait == 0)
                return run(kStandStill, {i(ped), i(-1)});
            const float ahead = 40.0f / speed; // a goal it does not reach before the next task
            run(kGoTo, {i(ped), f(pos[0] + vel[0] * ahead), f(pos[1] + vel[1] * ahead), f(pos[2]), i(gait), i(-1)});
        }
    };
}
