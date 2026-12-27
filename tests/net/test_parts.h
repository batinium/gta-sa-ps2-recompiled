// [bully] Shared by the programs in tests/net: a check that ends the program, and the match rules read from their folder.
#pragma once

#include "util/file_io.h"

#include <cstdio>
#include <cstdlib>
#include <string>

inline unsigned g_seed = 0; // of the round being played: printed when something breaks, 0 = the test has none
inline void must(bool ok, const char *what)
{
    if (ok)
        return;
    std::fprintf(stderr, "BROKEN: %s (seed %u)\n", what, g_seed);
    std::abort();
}

// One file of src/core/net/rules, as core.cmake builds it in. Read before main(): the folder of the source tree is in MATCH_ROOT
inline const char *ruleText(int i, const char *name)
{
    static std::string texts[6];
    const char *root = std::getenv("MATCH_ROOT");
    if (!sa_util::readFile(std::string(root ? root : ".") + "/src/core/net/rules/" + name + ".lua", texts[i]))
        std::exit(2);
    return texts[i].c_str();
}
#define TEST_RULE_FILES {{"host", ruleText(0, "host")}, {"race", ruleText(1, "race")}, {"fight", ruleText(2, "fight")}, {"track", ruleText(3, "track")}, {"way", ruleText(4, "way")}, {"calm", ruleText(5, "calm")}, {nullptr, nullptr}}
