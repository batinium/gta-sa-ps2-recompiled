// [sa] Tuning garage: modify the car the player sits in (parts, wheels, colours, paintjob, nitro, hydraulics, stereo) the way
// the game's own mod shops do, with an orbit camera around the car that turns to the part being chosen.
//
// Everything is the game's own data and code: the parts a model accepts are its model info's upgrade list (carmods.dat, the
// list script command 06E5 reads), a part's slot comes from its model info flags (as 06E6 decides it), parts are added and
// removed with CVehicle::AddVehicleUpgrade / RemoveVehicleUpgrade (the functions behind 06E7 / 06E8, linked left / right parts
// included), colours are the vehicle's four colour bytes (0229 writes the first two), the paintjob goes through the function
// behind 06ED. The changes live in the vehicle itself, so the car keeps them after the garage is left.
//
// While a session is active: the car is frozen (script command 0519), the game gets an idle pad (sa_controls asks
// inputActive()), and the trainer's camera hook replaces the view with the orbit camera (cameraOverride). Leaving restores
// the follow camera behind the car and unfreezes it. SA_TUNING=0 turns the feature off.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gtasa::tuning
{
    void install(); // main thread, from the trainer's install (control command `tuning`)
    bool available();

    // ---- session (main / control thread) ----
    bool begin(std::string *why = nullptr); // the player must sit in a car; false + reason otherwise
    void end();
    bool active();
    uint32_t vehicle();      // guest pointer of the car being tuned (0 = none)
    int model();             // its model id (-1 = none)
    void frame();            // once per host frame: ends the session when the car is gone / left

    // camera zones the orbit camera turns to
    enum Zone { ZoneOverview = 0, ZoneFront, ZoneRear, ZoneSideLeft, ZoneSideRight, ZoneTop, ZoneWheel, ZoneRearQuarter, ZoneCount };
    void focus(int zone);                                // smooth turn to the zone's view (the user's orbit offset is dropped)
    void orbit(float dyawDeg, float dpitchDeg, float dzoom); // the user's change, on top of the zone
    void resetView();
    // [sa] docs/UX_MENUS.md: where the car goes across the screen (NDC, 0 = the middle, 0.3 = right of it): the middle of what the
    // trainer's panel leaves free (0 under a phone's bottom sheet); -1 = the fixed shift of before. Any thread.
    void setFrameShift(float ndc);
    int currentZone();

    // ---- parts (any thread; read-only guest RAM) ----
    // slot types as the game's GET_VEHICLE_MOD_TYPE: 0 hood, 1 vents, 2 spoiler, 3 sideskirts, 4 front bullbar, 5 rear bullbar,
    // 6 lights, 7 roof, 8 nitro, 9 hydraulics, 10 stereo, 11 other, 12 wheels, 13 exhaust, 14 front bumper, 15 rear bumper, 16 misc
    enum { SlotWheels = 12, SlotNitro = 8, SlotHydraulics = 9, SlotStereo = 10, SlotCount = 17 };
    int partSlot(int partId);               // -1: not a vehicle part
    const char *partName(int partId);       // "Alien", "X-Flow", "Shadow" ... (the slot is not part of it)
    const char *slotName(int slot);
    int slotZone(int slot);
    std::vector<int> partsFor(int model);   // the model's own list (no wheels: see wheels()), in the game's order
    const std::vector<int> &wheels();       // every wheel part
    bool takesWheels(int model);            // a car with four wheels (not a bike, boat, plane, train)
    int fitted(uint32_t veh, int slot);     // the part in that slot, -1 none
    std::vector<int> fittedAll(uint32_t veh);

    // ---- changes (queued on the game thread; the toast tells the result) ----
    void addPart(int partId);
    void removePart(int partId);
    void removeAll();
    int colour(uint32_t veh, int slot);     // slot 0-3; -1 when unknown
    void setColour(int slot, int index);    // 0-126
    uint32_t paletteRgba(int index);        // the game's car colour table (0xAABBGGRR as stored)
    int paintjobCount(int model);
    int paintjob(uint32_t veh);             // -1 none
    void setPaintjob(int index);            // -1 removes it

    // ---- extras on the current car (or the car the player sits in when no session runs) ----
    void repair();
    void flipUpright();
    void setNitroCharges(int n);            // 1-10, gives the car nitro (as a nitro part does)
    int nitroCharges(uint32_t veh);
    void setLights(int mode);               // 0 as the game wants, 1 off, 2 on (FORCE_CAR_LIGHTS)
    void setDoorsLocked(bool locked);
    bool doorsLocked(uint32_t veh);
    int lights(uint32_t veh);               // the forced mode: 0 none, 1 off, 2 on
    uint32_t playerVehicle();               // the car the player sits in, 0 = none
    float vehicleHealth(uint32_t veh);
    int vehicleModel(uint32_t veh);         // -1 for 0

    // ---- hooks ----
    bool inputActive(); // sa_controls: the game gets an idle pad, the pad's right stick / L2 / R2 and the mouse go to the camera
    void padInput(float rx, float ry, bool l2, bool r2);
    void mouseInput(float dx, float dyUp);
    void keysInput(float yaw, float pitch, float zoom); // -1..1 rates from the keyboard (A/D, W/S, Q/E), main thread
    // game thread, after the game's own camera ran (trainer camera hook): the orbit camera's source / front / up, false = keep the game's
    bool cameraOverride(float src[3], float front[3], float up[3]);
    bool hideHud();
    void setHideHud(bool on);
}
