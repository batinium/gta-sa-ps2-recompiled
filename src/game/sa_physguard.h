// [sa] Physics sanity guard (sa_physguard.cpp): vehicles, peds and objects with a position, speed or matrix that is not a
// number or far out of range are brought back to sane values before the game files them into the world's sector lists,
// and the sector lists the collision code walks are checked for a loop (a game thread that never finishes its frame).
#pragma once

class PS2Runtime;

namespace gtasa::physguard
{
    // Main thread, after the ELF is loaded and after the trainer (it uses its game-thread frame callback and job queue).
    // SA_PHYS_BOUNDS=0: bounding rectangles as the game takes them;
    // SA_PHYS_GUARD=0: off (the game's own behaviour); SA_PHYS_LOOP_GUARD=0: no sector list check. `physguard` command.
    void install(PS2Runtime &runtime);
}
