// [sa] The trainer's teleport places: public map coordinates of GTA San Andreas locations (x, y, z in game units), grouped by
// region. Coordinates are from public map knowledge; `approx` marks the ones not yet checked in a run.
#pragma once

#include <cstdint>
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
    // [sa] School radar traces use the same classification for save labels and trainer destinations.
    enum class School { None, Driving, Bike, Boat };
    inline School schoolOfTrace(uint8_t sprite, float x, float y)
    {
        return sprite != 36 ? School::None : x > 0.0f ? School::Bike : y > 1500.0f ? School::Boat : School::Driving;
    }
    const Place &drivingSchoolInterior();
    // Live school markers are available once the game adds their blips. Flight uses the airstrip's existing place.
    std::vector<Place> schoolPlaces();
}
