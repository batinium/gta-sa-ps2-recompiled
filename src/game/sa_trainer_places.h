// [sa] The trainer's teleport places: public map coordinates of GTA San Andreas locations (x, y, z in game units), grouped by
// region. Coordinates are from public map knowledge; `approx` marks the ones not yet checked in a run.
#pragma once

#include <vector>

namespace gtasa::trainer::places
{
    struct Place
    {
        const char *region;
        const char *name;
        float x, y, z; // z a little above the ground
        bool approx;
        int interior = 0; // interior id the place is in (0 = outside)
    };
    const std::vector<Place> &all();
}
