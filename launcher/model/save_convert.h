// Conversion between the PC game's save files (GTASAsf*.b, v1.0 US) and the PS2 save this game loads, in plain C++17 and
// the standard library, so every platform's launcher shares it (the Saves page's import and export call it).
//
// Both are the game's own block list in a 202,752 byte file (28 "BLOCK"-tagged blocks, the byte-sum checksum in the last
// four bytes), but the version word, the main script's global variable space, the script threads, the pools and several
// other blocks have another layout (docs/SAVES.md "PC saves"). The rule of this file: a save is only written when every
// block is converted or replaced by something the game reads the same way. A block that cannot be verified is a reason to
// REFUSE, never to guess: a save the game silently misreads is worse than none. Today the story state (the main script's
// globals and threads) cannot be mapped faithfully, so both directions refuse and say why; the report lists what the save
// holds so the Saves page can show it. `inspectSave` and the checksum helpers are complete and used by the tests.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace launcher::saveconvert
{
    constexpr uint32_t kSaveSize = 202752;
    constexpr int kBlocks = 28;
    constexpr uint32_t kVersionPs2Usa = 0x641DDC4Cu; // SLUS-20946 v1.03: the one this game loads
    constexpr uint32_t kVersionPcV10 = 0x35DA8175u;  // PC 1.0 US (GTASAsf*.b)

    enum class Kind
    {
        NotASave, // wrong size or no BLOCK tag
        Ps2Usa,
        PcV10,
        Other // right shape, another version word (another release, PC 2.0, PS2 PAL)
    };

    struct Info
    {
        Kind kind = Kind::NotASave;
        uint32_t version = 0;
        std::string title;        // the last mission passed, as the header holds it
        bool checksumOk = false;  // the last four bytes equal the sum of all the bytes before them
        int blocks = 0;           // BLOCK tags found, counted up to kBlocks + 1 (a game save has kBlocks, then stale buffer)
        uint32_t globalSpace = 0; // size of the main script's global variable space (tells the main.scm build of the save)
    };

    struct Report
    {
        bool ok = false;
        std::string message;              // one sentence for the Saves page: what happened or why not
        std::vector<std::string> kept;    // what the converted save carries over (or what was recognised)
        std::vector<std::string> dropped; // what it leaves out (or what blocked the conversion)
    };

    Info inspectSave(const std::vector<uint8_t> &save);
    // The checksum the game stores in the last four bytes: the sum of every byte before them.
    uint32_t checksum(const std::vector<uint8_t> &save);
    // Sets the last four bytes to checksum(). false if the buffer is not kSaveSize long.
    bool fixChecksum(std::vector<uint8_t> &save);

    // A PC (v1.0 US) save -> a PS2 save this game loads. false = refused, `out` empty, the report says why.
    bool pcToPs2(const std::vector<uint8_t> &pc, std::vector<uint8_t> &out, Report &report);
    // A PS2 save of this game -> a PC v1.0 save. false = refused (same rule).
    bool ps2ToPc(const std::vector<uint8_t> &ps2, std::vector<uint8_t> &out, Report &report);
}
