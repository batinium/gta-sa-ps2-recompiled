// [sa] Realistic spawning / despawning of traffic and pedestrians (sa_popspawn.cpp): a watcher that measures where the
// game's generators create and remove vehicles and peds relative to the real view, and the policy that keeps both out
// of sight. Called from the hooks in sa_population.cpp.
#pragma once

#include <cstdint>

namespace gtasa
{
namespace population
{
namespace spawn
{
    // Who is creating entities right now (what the pool diff around a hooked call is attributed to).
    enum class Source : int
    {
        None = 0,
        CarGen,   // CCarCtrl::GenerateOneRandomCar
        PedGen,   // CPopulation::AddToPopulation
    };

    // `setGen(v)` writes the game's GenerationDistMultiplier through the owner's bookkeeping (sa_population.cpp).
    void init(uint8_t *rdram, uint32_t ramSize, void (*setGen)(float));
    // [sa] The game's line-of-sight test (buildings only) from `from` to `to`: 1 clear, 0 blocked, -1 not available now (no hook of the
    // game thread running). sa_population.cpp provides it; the view test treats a target as hidden only when every ray is blocked.
    using LineTest = int (*)(const float from[3], const float to[3]);
    void setLineTest(LineTest fn);

    // F2 Game > Population > Realistic spawning (SA_REALISTIC_SPAWN=0 = the game's own tests), any thread.
    void setRealistic(bool on);
    bool realistic();

    // Once per game frame (CPopulation::Update): the world's entities against last frame's, camera data for this frame.
    // `genBase` is the game's own GenerationDistMultiplier (70 / FOV in degrees).
    void frame(float genBase);

    // Around a hooked creation call. begin() snapshots the pools, end() finds the new entities, judges them against the
    // view and (policy on) fixes the spawn: nothing is created in view - see judgeNew().
    void begin(Source s);
    // Returns the number of vehicles (cars) or peds that were created in view and must be taken back by the caller
    // (policy only; the game removes them with its own code at the next opportunity, see sa_popspawn.cpp).
    void end(Source s);

    // The game's own removal code is about to run / ran for an entity (kind 0 vehicle, 1 ped; by 1 = PossiblyRemoveVehicle,
    // 2 = ManagePed said remove): the watcher attributes the despawn to it.
    void removalBegin(int kind, uint32_t entity, int by);
    void removalEnd(int kind, uint32_t entity);

    // PossiblyRemoveVehicle(vehicle): true = skip the call (policy on, the vehicle is in view: removal deferred).
    bool deferVehicleRemoval(uint32_t vehicle);
    // CEntity::GetIsOnScreen(entity) called from `site` (return address): -1 = not ours, the game's answer stands; else
    // 0 / 1 = our answer (policy on; see the file comment). A rejected car spawn lowers the multiplier (setGen) until carGenRejected() is read.
    bool isJudgedSite(uint32_t returnAddress); // a GetIsOnScreen call site this module judges
    int onScreenOverride(uint32_t entity, uint32_t site, uint32_t gameAnswer);
    // After GenerateOneRandomCar returned: true (once) when a rejected spawn lowered the multiplier - the caller puts it back.
    bool carGenRejected();
    // GenerationDistMultiplier to use for the car generator / car removal calls: `cur`, or more so the game's 100..120 x band
    // (where a car in view may appear) starts beyond the distance vehicles are drawn (policy on, SA_SPAWN_AHEAD).
    float carBandMultiplier(float cur);

    // Test aid (`popwatch drive <route file: x y z per line> <m/s>` / `drive stop`): the player's vehicle follows a route at a
    // fixed speed (kinematic, loops), so measurements repeat. Returns a message ("ok ..." / "error ...").
    const char *driveStart(const char *routeFile, float speed);
    void driveStop();

    // Generation pacing: the game calls its generators once per frame (CPopulation::AddToPopulation once, GenerateOneRandomCar
    // twice), so at 60 / 120 fps (frame cap) it tried two / four times as often per game second as at the PS2's 30. With the
    // policy on each call must be paid for with game time (the reference 1/30 s step); false = skip this call.
    // channel 0 = peds, 1 = cars. Always true with the policy off.
    // `tries`: calls allowed per reference step (1 = one per 1/30 s; [sa] the ped channel passes the ped density, see sa_population.cpp).
    bool timeGate(int channel, float tries = 1.0f);

    // Peds created in view / next to the player / on another ped are queued here by frame(); the caller removes them with the
    // game's own CPopulation::RemovePed (0x1AC590). Returns how many were copied (at most n).
    int takePedKills(uint32_t *out, int n);
    // SA_PED_TAKEBACK=3: ManagePed's answer for a queued ped becomes "remove" (the game's own caller removes it)
    bool pedTakebackWanted(uint32_t ped);

    void resetStats();
    // One line for the `popwatch` control command.
    void statsLine(char *buf, int n);
    // Last events (newest last), one per line; `max` lines.
    void logLines(int max, char *buf, int n);
}
}
}
