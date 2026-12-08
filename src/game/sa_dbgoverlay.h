// [sa] The F3 debug overlay: F3 cycles pages, off -> Perf (the runtime's frame-time panel) -> Target -> Info -> Boxes -> off.
//
//   Target  the ped / vehicle / object under the crosshair (the aim crosshair in free aim, else the middle of the picture):
//           model name and id, where the model comes from (disc, a mod, "replaced by <mod>"), position, health.
//   Info    the player (position, heading, interior, speed), the entity pools against their limits, the active mods, the
//           running CLEO / Lua scripts, the model memory.
//   Boxes   3D boxes and short labels over the peds and vehicles near the camera.
//
// Phones and pads have no F3: Settings (F2) > Expert > Debug overlay picks the page, and the overlay's footer says so
// (ui::prompts). Control commands for hidden runs: `dbg f3 [off|perf|target|info|boxes|N]` (no argument = the F3 press),
// `dbg state` (the text of the current page as the frame drew it), `dbg only ADDR` (target picking limited to one entity).
// Everything read from the game goes through its RAM (any thread); drawing happens on the Dear ImGui foreground list.
#pragma once

#include <cstdint>
#include <string>

namespace gtasa::dbgoverlay
{
    enum class Page
    {
        Off = 0,
        Perf,
        Target,
        Info,
        Boxes,
        Count,
    };

    // What is known about a vehicle / object (the Target page shows these; peds use aimbar::describePed).
    struct VehicleInfo
    {
        bool valid = false;
        uint32_t veh = 0;     // guest address of the CVehicle
        int model = -1;       // model id (+0x22)
        std::string name;     // the disc's name, or the mod's ("" = unknown)
        std::string source;   // "disc", "replaced by <mod>" or "<mod>" (a new model of a mod)
        float health = 0.0f;  // 0..1000
        float distance = 0.0f; // from the player, metres
        float speedKmh = 0.0f;
        uint32_t driver = 0;  // the driver's CPed address (0 = none)
    };
    struct ObjectInfo
    {
        bool valid = false;
        uint32_t obj = 0;     // guest address of the CObject
        int model = -1;
        std::string name;     // "" = unknown (the disc's object names are not kept in RAM)
        std::string source;
        float distance = 0.0f;
    };
    // Facts of the CVehicle / CObject at guest address `addr` (false: not a live entity of that pool). Any thread.
    bool describeVehicle(uint32_t addr, VehicleInfo &out);
    bool describeObject(uint32_t addr, ObjectInfo &out);

    Page page();
    void setPage(Page p); // main thread; turns the perf panel on for Perf only
    void cycle();         // the F3 press

    // Main thread, at start-up: the `dbg` command, the F3 hook of the perf overlay.
    void install();
    // Settings > Expert > Debug > Debug overlay (a page selector for the devices without F3; never saved).
    void registerSettings();
    // Main thread, once per host frame inside the Dear ImGui frame. `menuOpen`: a menu holds the input (nothing drawn then).
    void frame(bool menuOpen);
}
