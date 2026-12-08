// [sa] Open sea to the far clip (sa_waterblocks.cpp).
#pragma once

class PS2Runtime;

namespace gtasa::waterblocks
{
    // Main thread, after the ELF is loaded: lifts the game's limit of 70 sea blocks on the map's border and outside it (the
    // open sea up to the horizon) and adds the `water` control command. SA_WATER_BLOCKS=0: the game's 70.
    void install(PS2Runtime &runtime);
}
