// [sa] Vehicle features for PC-format cars the host drawer draws (sa_moddraw.cpp; docs/MODS.md "Vehicle features"):
// a moving steering wheel, working brake / reverse / tail / head lights, turn signals, emergency lights and light glow,
// all driven by the game's own vehicle state. SA_VEHFEAT=0: none of it (the cars drawn as before).
//
// The drawer draws a car's parts with the matrices the game gave the console model; it does not know which vehicle
// object a draw belongs to. carFor() finds it: the vehicle pool is read when the game has drawn a frame (vehicleFrame: position, axes, steering, pedals,
// gear, flags, damage), and the chassis' camera depth row (the window matrix' w output: the camera's forward axis in
// the car's space and the car's distance along it) is compared with the same row each vehicle makes with the game
// camera. Doors, bonnet, boot, bumpers, wheels (steer, spin, suspension) and damaged / knocked-off parts already follow
// the console model's own frames, so the drawer needs no state for them.
#pragma once

#include <cstdint>
#include <memory>

class PS2Runtime;

namespace sa::vehfeat
{
    // what the drawer needs of one vehicle at the time of its draw
    struct Car
    {
        uint32_t addr = 0;     // the CVehicle (guest address)
        int16_t model = -1;
        float steer = 0.0f;    // front wheel angle (rad, + = left)
        bool brake = false;    // brake lamps lit: as the game's own cars (pedal, handbrake off, a driver; traffic holds the pedal while stopped)
        bool reverse = false;  // reverse gear / reversing
        bool lights = false;   // the game's lights-on flag (night, tunnels, bad weather)
        bool siren = false;    // siren / alarm on
        bool taxiLight = false; // a taxi's roof sign lit (free for hire)
        bool player = false;   // driven by the player
        bool blinkLeft = false, blinkRight = false; // turn signal lamps lit at this instant
        int signal = 0;        // the turn signal: 0 off, 1 left, 2 right, 3 hazard lights
        bool lightBroken[4] = {false, false, false, false}; // damage: 0 front left, 1 front right, 2 rear right, 3 rear left
        int paintjob = 0;       // sa::paintjobs::indexOf
        float sirenTime = 0.0f; // seconds (the flash patterns' clock)
    };

    enum Feature
    {
        F_STEER,      // steering wheel turns with the front wheels
        F_LIGHTS,     // brake / reverse / tail / head lamps lit by the game state
        F_INDICATORS, // turn signals (player keys, automatic for traffic)
        F_SIRENS,     // emergency light bars flash while the siren is on
        F_GLOW,       // a glow sprite on lit brake / reverse / indicator / siren lamps
        F_FOG,        // fog lamps with the headlights (off by default)
        F_COUNT
    };
    bool on(Feature f); // any thread; false for everything when SA_VEHFEAT=0

    // Game thread, when a frame is drawn: every vehicle and the camera as they are now, for all draws of
    // that chain, however late they are made. ram: guest RAM.
    struct Frame;
    std::shared_ptr<const Frame> vehicleFrame(const uint8_t *ram);

    // Processing thread, at a car's chassis draw. drawn, queued: the two captures of the chain being drawn, the car is looked for
    // in both (one may be null); wrow: the chassis' window matrix w output for the
    // model's root frame (x, y, z coefficients and the constant). false: no vehicle matches (another pass, a model
    // drawn outside the world, the pool not readable).
    // wantModel >= 0 (the model id of the chassis being drawn): only a vehicle of that model matches (two cars of equal depth side by
    // side no longer swap their colours / lights / damage); SA_VEHFEAT_MODELCHECK=0: any model, as before.
    bool carFor(const Frame *drawn, const Frame *queued, const double wrow[4], Car &out, int wantModel = -1);
    uint64_t modelRejects(); // vehicles skipped because their model was not the chassis' (diagnostic)

    // main thread
    void registerSettings(); // F2 Game > Vehicle features; Keyboard & mouse > Turn signals
    void install(PS2Runtime &runtime); // the `vehfeat` control command
}
