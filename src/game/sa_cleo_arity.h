// [sa] Operand lists of the game's script commands, read from the loaded game code (sa_cleo_arity.cpp).
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

namespace gtasa::cleo
{
    struct CommandInfo
    {
        // one letter per operand, in order: n value, c ped, v vehicle, j object, m model, s text, N output, w variable read and written
        std::string kinds;
        bool cond = false;    // sets the condition flag
        bool special = false; // reads the instruction pointer itself (lists of values, jumps): not checked by the table
        bool error = false;   // the analysis did not finish
        bool nullSafe = false; // takes handles and copes with a handle that is no longer valid (the pool lookup's null is checked)
        bool handled = false;
    };
    // Every command 0x0000-0x0A49 the game handles. `ram`: the guest memory (PS2_RAM_SIZE) with the program loaded. Empty when the
    // program is not the expected build. Runs in well under a second; reads only.
    std::unordered_map<uint16_t, CommandInfo> analyseCommands(const uint8_t *ram);
}
