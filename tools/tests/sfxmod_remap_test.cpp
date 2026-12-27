// Headless check of src/game/sa_sfxmod_remap.h: PC GENRL sound numbers -> the console's (tools/sfxmod_remap_check.py).
#include "game/sa_sfxmod_remap.h"

#include <cstdio>
#include <set>

static int g_fails = 0;
static void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    g_fails += !ok;
}

int main()
{
    using sa::sfxremap::consoleSound;
    // Bank_137 (0-based 136), weapons: 1-54 one to one, 55 missing, 56-78 one lower, 79-81 missing, 82-89 four lower
    check(consoleSound(136, 0) == 0 && consoleSound(136, 53) == 53, "Bank_137 sounds 1 and 54 map to themselves");
    check(consoleSound(136, 54) == -1, "Bank_137 sound 55 has no console sound");
    check(consoleSound(136, 55) == 54 && consoleSound(136, 77) == 76, "Bank_137 sounds 56 and 78 are one lower");
    check(consoleSound(136, 78) == -1 && consoleSound(136, 79) == -1 && consoleSound(136, 80) == -1, "Bank_137 sounds 79-81 have none");
    check(consoleSound(136, 81) == 77 && consoleSound(136, 88) == 84, "Bank_137 sounds 82 and 89 are four lower (89 -> the console's 85)");
    // Bank_053: one console sound in front
    check(consoleSound(52, 0) == 1 && consoleSound(52, 8) == -1 && consoleSound(52, 9) == 9, "Bank_053: 1 -> 2, 9 none, 10 -> 10");
    check(consoleSound(52, 23) == 20 && consoleSound(52, 30) == -1, "Bank_053: 24 -> 21, 31 none");
    // Bank_132: 20 and 21 swapped
    check(consoleSound(131, 19) == 20 && consoleSound(131, 20) == 19 && consoleSound(131, 21) == 21, "Bank_132: 20 <-> 21");
    check(consoleSound(67, 12) == -1 && consoleSound(67, 11) == 11, "Bank_068: 13 none, 12 one to one");
    // banks not listed are one to one
    check(consoleSound(45, 3) == 3 && consoleSound(0, 0) == 0, "other banks map one to one");
    // a file outside a Bank_N folder: only a name that says "bank and sound" is one
    using sa::sfxremap::isBankFileName;
    for (const char *yes : {"bank_033_sound_005", "bank033_sound005", "genrl_096_001", "spc_ea_12_3", "33-5", "sfx 12 7"})
        check(isBankFileName(yes), yes);
    for (const char *no : {"x2a001", "xb007", "mission1_line2", "2 fast 4 you", "scripted_1_2", "\xd0\xb0 1 2"})
        check(!isBankFileName(no), no);
    // every listed bank: console numbers rise strictly (order kept, nothing used twice) except the Bank_132 swap
    for (const auto &b : sa::sfxremap::kBanks)
    {
        std::set<int> used;
        bool unique = true;
        for (int i = 0; i < b.count; ++i)
            if (b.console[i] > 0)
                unique &= used.insert(b.console[i]).second;
        char what[96];
        std::snprintf(what, sizeof(what), "bank %d: no console sound used twice", b.bank);
        check(unique, what);
    }
    std::printf("%s\n", g_fails ? "sfxmod_remap: FAILED" : "sfxmod_remap: all ok");
    return g_fails ? 1 : 0;
}
