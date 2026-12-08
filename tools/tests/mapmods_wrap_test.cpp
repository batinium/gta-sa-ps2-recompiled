// Synthetic check of the wide-id wrap-around in Remapper::assign (no game files needed):
//   tail ids 15080..15335 first, then the free disc slots from 612, refuse only when all are used.
// Build + run: tools/tests/mapmods_wrap_test.sh  (or: clang++ -std=c++17 -DSA_ID_EXTRA=256 -o /tmp/mwt tools/tests/mapmods_wrap_test.cpp src/game/sa_mapmods.cpp && /tmp/mwt)
// With SA_WIDE_IDS=0 in the environment the old order (mod's own id / cursor from 612) is checked instead.
#include "../../src/game/sa_mapmods.h"
#include "../../src/util/env.h" // sa_env::defaultOn

#include <cstdio>
#include <cstdlib>
#include <string>

int main()
{
    const bool wide = sa_env::defaultOn("SA_WIDE_IDS");
    const int slots = 15336;
    std::vector<bool> reserved(static_cast<size_t>(slots), false);
    for (int i = 612; i < 15080; ++i)
        reserved[static_cast<size_t>(i)] = true;
    for (int i : {700, 800, 900, 1000, 1100}) // 5 free disc slots
        reserved[static_cast<size_t>(i)] = false;
    const int total = 256 + 5 + 7; // 7 more than there are free ids
    std::string ide = "objs\n";
    for (int i = 0; i < total; ++i)
        ide += std::to_string(20000 + i) + ", wrapobj" + std::to_string(i) + ", wraptxd, 100, 0\n";
    ide += "end\n";
    gtasa::mapmods::Remapper r;
    r.addModIde("m", std::vector<uint8_t>(ide.begin(), ide.end()));
    r.assign(slots, nullptr, &reserved);
    size_t refused = 0;
    for (auto &n : r.notes)
        if (n.find("no free model slot") != std::string::npos)
            ++refused;
    const size_t placed = r.newModels().size();
    int tail = 0, disc = 0;
    for (auto &m : r.newModels())
        (m.id >= 15080 ? tail : disc)++;
    std::printf("wide=%d placed %zu (tail %d, disc %d) refused %zu\n", wide, placed, tail, disc, refused);
    const size_t wantPlaced = 261, wantRefused = 7; // the same totals both ways; only the ORDER differs
    bool ok = placed == wantPlaced && refused == wantRefused;
    if (wide)
        ok = ok && tail == 256 && disc == 5 && r.newModels()[0].id == 15080 && r.newModels()[256].id == 700; // tail first, then the disc slots in order
    else
        ok = ok && r.newModels()[0].id == 700 && r.newModels()[5].id == 15080; // old order: free disc slots, then the tail
    std::printf(ok ? "PASS\n" : "FAIL\n");
    return ok ? 0 : 1;
}
