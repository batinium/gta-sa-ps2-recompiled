// [sa] Traffic and pedestrian density, spawn distance (sa_population.cpp).
#pragma once

class PS2Runtime;

namespace gtasa::population
{
    // Main thread, after the ELF is loaded: hooks the ped / car generators and adds the `density` control command.
    // SA_POPULATION=0: nothing is hooked (the PS2's own density and distances).
    void install(PS2Runtime &runtime);
    // F2 Game > Population: game.ped_density (SA_PED_DENSITY), game.traffic_density (SA_CAR_DENSITY),
    // game.spawn_distance (SA_SPAWN_DIST); percent, 100 = the PS2's values; game.realistic_spawning (SA_REALISTIC_SPAWN).
    void registerSettings();

    // Any thread; used from the next generator call.
    void setPedDensityPercent(int percent);
    void setCarDensityPercent(int percent);
    void setSpawnDistancePercent(int percent);

    constexpr int kMinDensity = 25;
    constexpr int kMaxDensity = 300;
    constexpr int kMinDistance = 100;
    constexpr int kMaxDistance = 200;
    // defaults (every fix on; 100 / 100 / 100 = the PS2)
    constexpr int kDefaultPedDensity = 150;
    constexpr int kDefaultCarDensity = 175;
    constexpr int kDefaultSpawnDistance = 125;
}
