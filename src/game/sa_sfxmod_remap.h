// [sa] Sound mods: the PC GENRL sound a mod file names -> the console's sound (docs/MODS.md "Sounds", PS2RECOMP_PATCHES.md).
// Header-only standard C++ (no game, no SDL) so tools/sfxmod_remap_check.py can test it.
#pragma once

#include <array>
#include <cstddef>
#include <iterator> // std::size
#include <string_view>

#include "util/str.h" // isOneOf

namespace sa::sfxremap
{
    // Where the PC's GENRL numbering differs from the console's. Found offline by decoding every sound of the PC's
    // audio/SFX/GENRL and of the disc's AUDIO/SFX/GENRL01.PAK and aligning each bank in order by length and loudness
    // envelope; every other GENRL bank maps one to one (the same count, each sound matched at its own number). Values are
    // the 1-based console sound for PC sound_M (index M - 1), 0: the console has no such sound. Only numbers, no game data.
    struct Bank
    {
        int bank;            // 0-based GENRL bank (PC Bank_N - 1)
        int count;           // PC sounds listed
        const int *console;  // [count]
    };

    // PC Bank_053 (31 sounds, the console 26): the console has one sound in front, lacks PC 9, 21-23, 30 and 31
    inline constexpr int kBank053[] = {2,  3,  4,  5,  6,  7,  8,  9,  0,  10, 11, 12, 13, 14, 15, 16,
                                       17, 18, 19, 20, 0,  0,  0,  21, 22, 23, 24, 25, 26, 0,  0};
    // PC Bank_068 (14 sounds, the console 12): the console lacks PC 13 and 14
    inline constexpr int kBank068[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0, 0};
    // PC Bank_132 (45 sounds on both): PC 20 and 21 are the other way round on the console
    inline constexpr int kBank132[] = {1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 21, 20, 22, 23,
                                       24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45};
    // PC Bank_137, weapons (89 sounds, the console 85): the console lacks PC 55 and 79-81, so PC 56-78 are one lower there
    // and PC 82-89 four lower
    inline constexpr int kBank137[] = {1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23,
                                       24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46,
                                       47, 48, 49, 50, 51, 52, 53, 54, 0,  55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68,
                                       69, 70, 71, 72, 73, 74, 75, 76, 77, 0,  0,  0,  78, 79, 80, 81, 82, 83, 84, 85};

    inline constexpr std::array<Bank, 4> kBanks = {{
        {52, int(std::size(kBank053)), kBank053},
        {67, int(std::size(kBank068)), kBank068},
        {131, int(std::size(kBank132)), kBank132},
        {136, int(std::size(kBank137)), kBank137},
    }};

    // the console's 0-based sound for 0-based GENRL `bank` and PC sound `pcSound`; -1: the console has no such sound.
    // Banks not listed (and numbers past a listed bank's end) map one to one.
    inline int consoleSound(int bank, int pcSound)
    {
        for (const Bank &b : kBanks)
            if (b.bank == bank)
                return pcSound >= 0 && pcSound < b.count ? b.console[pcSound] - 1 : pcSound;
        return pcSound;
    }

    // the console's sound packs by their folder names (PAKFILES.DAT)
    inline constexpr const char *kPaks[] = {"feet", "genrl", "pain_a", "script", "spc_ea", "spc_fa", "spc_ga", "spc_na", "spc_pa"};

    // Outside a Bank_N folder: does the file's name (lower case, no extension) say "bank and sound"? Only one made of nothing but a pack's
    // name, these words, numbers and separators does (`bank_033_sound_005`, `genrl_096_001`, `33-5`). A mod's own voice files (`x2a001`, 411
    // of them in one mod) were taken for bank 2 sound 1 and played in place of the game's sounds.
    inline bool isBankFileName(std::string_view stem)
    {
        size_t at = 0;
        for (const std::string_view pak : kPaks)
            if (stem.substr(0, pak.size()) == pak)
                at = pak.size();
        std::string_view rest = stem.substr(at);
        while (!rest.empty())
        {
            const auto letter = [](char c) { return !((c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == ' ' || c == '(' || c == ')'); };
            size_t n = 0;
            while (n < rest.size() && letter(rest[n]))
                ++n;
            if (n && !sa_util::isOneOf(rest.substr(0, n), {"bank", "sound", "snd", "sfx"}))
                return false;
            rest.remove_prefix(n ? n : 1);
        }
        return true;
    }
}
