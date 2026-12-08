// [sa] Spawn guard (sa_spawnguard.cpp): CPopulation::AddPed never gets a ped type it makes no ped for, and CWorld::Add never
// files an entity pointer that is not one. Either used to end the game's main thread (a virtual call through a vtable read
// from address 1: "[guest-branch:missing-target] ... source=0x27def0"; seen with Misterix 3 on Android, game frame 5 of a new game).
#pragma once

class PS2Runtime;

namespace gtasa::spawnguard
{
    // Main thread, after the ELF is loaded. SA_SPAWN_GUARD=0: off (the game's own code runs as it is). `spawnguard` command.
    void install(PS2Runtime &runtime);
}
