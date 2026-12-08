// Command line check of the map-mod id remap on real files:
//   mapmods_test <disc data dir> <mod ide> <mod ipl> [out prefix]
// Build: clang++ -std=c++17 -o mapmods_test tools/tests/mapmods_test.cpp src/game/sa_mapmods.cpp
#include "../../src/game/sa_mapmods.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

static std::vector<uint8_t> rd(const fs::path &p)
{
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    gtasa::mapmods::Remapper r;
    for (auto &e : fs::recursive_directory_iterator(argv[1]))
        if (e.path().extension() == ".IDE" && e.path().filename() != "VEHICLES.IDE" && e.path().filename() != "PEDS.IDE")
            r.addDiscIde(rd(e.path()));
    r.addModIde("m", rd(argv[2]));
    r.assign(15080, nullptr);
    auto ide = r.rewriteIde("m", rd(argv[2]));
    auto ipl = r.rewriteIpl("m", rd(argv[3]));
    std::printf("ide lines %zu changed %zu dropped %zu | ipl lines %zu changed %zu dropped %zu | new %zu\n", r.ideLines, r.ideChanged,
                r.ideDropped, r.iplLines, r.iplChanged, r.iplPlaceholder, r.newModels().size());
    for (auto &n : r.notes)
        std::printf("%s\n", n.c_str());
    if (argc > 4)
    {
        std::ofstream(std::string(argv[4]) + ".ide", std::ios::binary).write(reinterpret_cast<char *>(ide.data()), static_cast<std::streamsize>(ide.size()));
        std::ofstream(std::string(argv[4]) + ".ipl", std::ios::binary).write(reinterpret_cast<char *>(ipl.data()), static_cast<std::streamsize>(ipl.size()));
    }
    return 0;
}
