// [sa] CARS10 live entry moves: a gta3.img entry that a mod makes bigger than the disc's entry AFTER boot (a car mod turned on
// in the Mod Bay: its CARLOGIC stand-in, sa_carlogic.h, carries the PC file's collision mesh and outgrows the disc DFF by a few
// sectors) was served cut to the entry's old size ("TRUNCATED ... restart to apply"): the game read a cut stand-in. The game
// read the archive directory once at boot into CStreamingInfo (+8: size << 20 | sector), so the disc layer (sa_mods.cpp) now
// places such an entry behind the archive as at boot (the archives always get their window there) and this module points the
// game's CStreamingInfo words at the new place, on the game thread (an entry the game is reading right now waits a frame).
// Limit: the game streams an entry into its streaming buffer, sized at boot from the biggest directory entry (CStreaming
// ms_streamingBufferSize, half the buffer after the init): an entry bigger than the whole buffer stays cut, with the reason in
// the log. Switch: SA_MODS_LIVEMOVE=0 (no window reserved at boot, cut as before).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

class PS2Runtime;

namespace sa::imgmove
{
    bool liveMoveOn(); // SA_MODS_LIVEMOVE (default on)

    // one CStreamingInfo position word of gta3.img (size << 20 | sector from the archive start) and where it goes now
    struct Move
    {
        std::string name; // entry name, for the log
        uint32_t from = 0, to = 0;
    };

    // The game can be pointed at new places: the trainer's game-thread hook is there and the streaming buffer exists.
    bool canRetarget();
    // The biggest entry (sectors) the game's streaming buffer takes; 0 = not known yet (no guest RAM / before the init).
    uint32_t bufferSectors();
    // Queued; applied on the game thread at the next frame where none of the group's ids is being read (all or nothing).
    void queueMoves(std::vector<Move> moves);

    std::string statusFields(); // " livemove=on livemove_buffer= livemove_queued= livemove_done= livemove_waiting= livemove_infos= livemove_missing=" (`mods list`)
    void installChains(PS2Runtime &runtime); // [sa] IMGCHAIN: cut "next on the disc" links to entries not right behind (SA_IMG_CHAIN=0: off)
    void install();             // main thread, before runtime.run(): the game-thread frame callback (mods::install)
}
