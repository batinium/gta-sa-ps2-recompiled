// [sa] "Mod places": where the enabled mods put things, for quick testing (docs/TRAINER.md, Mod places).
//   1. Map mods: the text IPL `inst` lines the mods layer kept (sa_mapmods.h) are grouped into AREAS per mod: sorted, then a fixed
//      leader rule (a placement within 150 m of an area's first placement joins it), at most 12 areas per mod (the busiest; the
//      rest are counted). Each area has a spot at a real placement near its centre, a name from a coarse table of the map's
//      cities and districts, and an extent. The same input gives the same list.
//   2. Script spawns: creation commands (CREATE_CHAR 009A, CREATE_CAR 00A5, CREATE_OBJECT 0107 / 029B) run by CLEO scripts and Lua
//      mod scripts are logged with the script's name, the model and the position (newest first, 200 at most, near-identical
//      ones counted once). What is NOT seen: things main.scm creates, or CLEO "inside car" / "random char" variants (no position).
//   [sa] The Mod places page is grouped: one row per mod (display name), in a fixed order (display name, case-insensitive, then
//   folder name); Enter opens the mod's group: its map areas (as computed above) then what its scripts spawned (sorted by script, kind,
//   model, position: the same set always lists the same way). SA_MODPLACES_GROUPS=0 restores the one flat list.
// Both are shown on the trainer's Teleport > Mod places page and by the `modplaces` control command. SA_MODPLACES=0 turns it off.
#pragma once

#include "game/sa_trainer_world.h"

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace gtasa::modplaces
{
    bool enabled();

    struct Area
    {
        std::string mod, name;     // name: "Los Santos" ... or "x, y"
        float x = 0, y = 0, z = 0; // where Teleport goes (z includes a margin; the safe teleport settles on the ground)
        float cx = 0, cy = 0;      // centre of the area's placements
        int count = 0;             // placements in the area
        float extent = 0;          // metres, the larger side of the placements' bounding box
    };
    struct ModAreas
    {
        std::string mod, title; // folder name, display name (mod.ini name=, else the folder name)
        std::vector<Area> areas;
        size_t placed = 0;      // outdoor placements kept
        size_t interior = 0;    // kept placements inside interiors (not listed)
        size_t leftOut = 0;     // lines with a model the game has no slot for
        size_t binaryFiles = 0; // binary IPL files (no model names: left out)
        size_t moreSpots = 0, morePlacements = 0; // spots beyond the 12 listed
    };

    // pure rule, no game: areas of one mod's outdoor placements
    ModAreas computeAreas(const std::string &mod, const std::vector<std::array<float, 3>> &pts);
    std::string districtName(float x, float y);

    struct Spawn
    {
        unsigned seq = 0;
        std::string who; // "mod/script.cs 'NAME'" or "lua/mod"
        char kind = 'c'; // c ped, v vehicle, j object
        int model = 0;
        float x = 0, y = 0, z = 0;
        double t = 0; // seconds since the game started, of the latest creation
        int times = 1;
    };
    // called by the CLEO interpreter and the Lua layer when a script creates something at x y z (game thread)
    void recordSpawn(const std::string &who, char kind, int model, float x, float y, float z);
    std::vector<Spawn> spawns(); // newest first
    std::string modelName(char kind, int model);

    // what the trainer gives this module (set by trainer::install)
    struct Hooks
    {
        std::function<void(float x, float y, float z, int interior, const std::string &label, std::function<void(const std::string &)> reply)> teleport;
        std::function<void(const std::string &)> toast;
    };
    void install(Hooks hooks); // registers the `modplaces` control command
    // the panel's pages (rows in the world module's row shape; sa_trainer_world.cpp routes them)
    enum Page { kList = 0, kArea, kSpawn, kGroup };
    void buildPage(int page, int arg, std::vector<trainer::world::Row> &rows);
    const char *pageTitle(int page);
    size_t summaryCount(); // areas + spawns, for the row's value
    // the map marker: a waypoint blip (radar sprite 41) at x y, the one the pause menu map shows (replaces this module's last one)
    void setWaypoint(float x, float y, float z, std::function<void(const std::string &)> reply = nullptr);
}
