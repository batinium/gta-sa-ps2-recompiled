// [sa] Changing data mods while playing (docs/MODS.md "Changing mods while playing"): after a rescan the loaders of the changed data files
// (handling.cfg, weapon.dat ...) run again on the live game, so the mod applies without a restart. The pure half (which files, failures,
// the setting) is sa_hotreload_kinds.h.
//
// How: the loaders are functions of the INIT.NM overlay, which is only in memory while the game starts. A reload lays the overlay over
// its place (the 94 KB the eight overlays share), calls the loader as one trainer step (the game thread, between two frames, so nothing
// else runs while the overlay is there) and puts back what was there. The loader opens its file by name like at start, and the mods
// layer serves the new bytes. Control channel: `hotreload [status]`, `hotreload run NAME [diff]`, `hotreload probe`, `hotreload fail NAME`.
// SA_MODS_HOTRELOAD_WORLD=0 / the setting mods.hot_reload_world: off (every data file asks for a restart, as before).
#pragma once

class PS2Runtime;

namespace gtasa::hotreload
{
    void install(PS2Runtime &runtime); // after trainer::install
    void registerSettings();           // mods.hot_reload_world (F2 > Gameplay > Mods)
}
