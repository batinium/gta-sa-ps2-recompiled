// [sa] Spoken mission lines of CLEO scripts: the PC's number -> the console's (docs/CLEO.md). The two discs number the same lines
// differently; a PC number asked for a line that never loads. The table is made by tools/cleo_lines_map.py. Header only: cleo_scm_check.py.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>

namespace gtasa::cleolines
{
    struct Run
    {
        uint16_t pc, count, console;
    };
    inline constexpr Run kRuns[] = {
#include "game/sa_cleo_lines.inc"
    };
    constexpr uint32_t kFirstLine = 2000u; // below: the sound effects of 097A and the like, the same on both

    // 0: the game's scripts never ask for this line, so nobody knows its console number (the game then plays nothing and does not wait)
    inline uint32_t consoleLine(uint32_t pc)
    {
        if (pc < kFirstLine || pc > 0xFFFFu)
            return pc;
        const Run *after = std::upper_bound(std::begin(kRuns), std::end(kRuns), pc, [](uint32_t v, const Run &x) { return v < x.pc; });
        if (after == std::begin(kRuns))
            return 0;
        const Run &r = after[-1];
        return pc - r.pc < r.count ? r.console + (pc - r.pc) : 0;
    }
    // the numbers a main.scm loads lines by (03CF with a number written out) say whose it is: most of them are known as the PC's or as
    // the console's. The game's own answer is false (every number is the console's), a PC game's and what mods made of it is true
    inline bool pcNumbers(const uint8_t *d, size_t n)
    {
        size_t pc = 0, console = 0;
        for (size_t i = 0; i + 10 <= n; ++i)
        {
            if (d[i] != 0xCF || d[i + 1] != 0x03) // LOAD_MISSION_AUDIO slot line
                continue;
            const size_t at = i + (d[i + 2] == 4 ? 4u : d[i + 2] == 2 || d[i + 2] == 3 ? 5u : n);
            if (at + 5 > n)
                continue;
            const uint32_t v = d[at] == 5 ? d[at + 1] | d[at + 2] << 8 : d[at] == 1 ? d[at + 1] | d[at + 2] << 8 | d[at + 3] << 16 | uint32_t(d[at + 4]) << 24 : 0u;
            if (v < kFirstLine || v > 0xFFFFu)
                continue;
            pc += consoleLine(v) != 0;
            console += std::any_of(std::begin(kRuns), std::end(kRuns), [v](const Run &r) { return v >= r.console && v - r.console < r.count; });
        }
        return pc > console;
    }
    // a line of a conversation: below 0 it is a spoken mission line, from 0 on something every person can say (no mission line)
    inline uint32_t consoleReply(uint32_t line)
    {
        const int32_t v = static_cast<int32_t>(line);
        return v < 0 && v > -0x10000 ? 0u - consoleLine(0u - line) : line;
    }
    // the operands of a command that are such numbers: bit i = operand i
    constexpr uint32_t lineOperands(uint16_t id)
    {
        return id == 0x03CF ? 1u << 1 : id == 0x0A18 ? 7u << 3 : id == 0x0A3C ? 1u << 1 : 0u;
    }
}
