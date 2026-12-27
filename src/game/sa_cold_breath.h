// [sa] Breath in the cold (sa_cold_breath.cpp): a small puff of the game's own "exhale" effect at the mouth of the player and
// of the people near them, every few seconds, outdoors. What the PC plug-in Cold Steam (SA Snow Conversion) does, as a game
// setting, since plug-ins never run here. Graphics > Advanced > Mods: graphics.cold_breath (SA_COLD_BREATH=0|1, default off).
#pragma once

namespace gtasa::coldbreath
{
    void registerSettings();
    // after the trainer (its frame callback and script::call): the frame work and the `breath [0|1|now]` control command
    void install();
}
