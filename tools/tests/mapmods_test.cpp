// Command line check of the map-mod id remap on real files:
//   mapmods_test <disc data dir> <mod ide> <mod ipl> [out prefix]
// Build: clang++ -std=c++17 -o mapmods_test tools/tests/mapmods_test.cpp src/game/sa_mapmods.cpp
#include "../../src/game/sa_mapmods.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

static std::vector<uint8_t> rd(const fs::path &p)
{
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

// no arguments: a section line with a comment behind it ("inst // built by ...") is a section: the mod's ids become the PS2's
static int sectionComment(const char *inst, const char *end, const char *what)
{
    auto b = [](const char *s) { return std::vector<uint8_t>(s, s + std::strlen(s)); };
    gtasa::mapmods::Remapper r;
    r.addDiscIde(b("objs\n12742, cs_landbit, cs_town, 200, 0\n700, tree, trees, 200, 0\nend\n"));
    const auto ide = b("objs // new things\n12742, carspaces, road, 120, 4 // paint\nend\n");
    r.addModIde("m", ide);
    r.assign(15080, [](const std::string &, const std::string &) { return false; }); // no model: its placements are left out
    const std::string src = std::string(inst) + "\n12742, carspaces, 0, 1, 2, 3, 0, 0, 0, 1, -1 //here\n"
                            "615, tree, 0, 4, 5, 6, 0, 0, 0, 1, -1\n" + end + "\n";
    const auto out = r.rewriteIpl("m", b(src.c_str()));
    const std::string text(out.begin(), out.end());
    const bool ok = text.find("carspaces") == std::string::npos && text.find("700, tree") != std::string::npos && r.rewriteIde("m", ide).size() < ide.size();
    std::printf("%s: %s\n%s", what, ok ? "ok" : "FAILED", ok ? "" : text.c_str());
    return ok ? 0 : 1;
}

// no arguments: a binary stream IPL gets the PS2 ids by name, its LOD index follows the text IPL's rewrite, an unknown id is left out
static int binaryStream()
{
    using R = gtasa::mapmods::Remapper;
    auto b = [](const char *s) { return std::vector<uint8_t>(s, s + std::strlen(s)); };
    R r;
    r.addDiscIde(b("objs\n700, tree, trees, 200, 0\n701, lodtree, trees, 900, 0\nend\n"));
    r.addModIde("m", b("objs\n5000, tree, trees, 200, 0\n5001, lodtree, trees, 900, 0\n5002, gone, trees, 99, 0\nend\n"));
    r.assign(15080, [](const std::string &, const std::string &) { return false; });
    // text IPL: line 0 = a model without a slot (dropped), line 1 = the LOD
    std::vector<int> map;
    const auto text = r.rewriteIpl("m", b("inst\n5002, gone, 0, 1, 1, 1, 0, 0, 0, 1, -1\n5001, lodtree, 0, 10, 10, 0, 0, 0, 0, 1, -1\nend\n"), &map);
    std::vector<R::BinInst> in(3);
    in[0].id = 5000, in[0].lod = 1, in[0].pos[0] = 12; // tree with LOD text line 1 -> served index 0
    in[1].id = 9999;                                   // no IDE line names it
    in[2].id = 5000, in[2].lod = 1, in[2].pos[0] = 5000; // LOD too far away: none
    std::vector<R::BinInst> back;
    size_t cars = 9;
    const bool read = R::readBinaryIpl(R::writeBinaryIpl(in), back, &cars) && back.size() == 3 && cars == 0;
    const auto pos = R::instPositions(text);
    R::BinStats st;
    const auto out = r.translateBinary(r.pcNames("m"), back, &map, &pos, st);
    // the disc's files: A around x 0..10, B around x 100..300; a placement at 5 goes to A, at 200 to B, at 1000 (no box) to the nearest, B
    std::vector<std::vector<R::BinInst>> disc(2, std::vector<R::BinInst>(2));
    disc[0][0].pos[0] = 0, disc[0][1].pos[0] = 10, disc[1][0].pos[0] = 100, disc[1][1].pos[0] = 300;
    std::vector<R::BinInst> mine(3);
    mine[0].pos[0] = 200, mine[1].pos[0] = 5, mine[2].pos[0] = 1000;
    size_t outside = 0;
    const auto parts = R::splitLikeDisc(mine, disc, outside);
    const bool split = parts.size() == 2 && parts[0].size() == 1 && parts[0][0].pos[0] == 5 && parts[1].size() == 2 && parts[1][0].pos[0] == 200 && outside == 1;
    const bool ok = split && read && out.size() == 2 && out[0].id == 700 && out[0].lod == 0 && out[1].lod == -1 && st.unknownId == 1 && st.lodKept == 1 && st.lodLost == 1;
    std::printf("binary stream IPL: %s\n", ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc == 1)
        return sectionComment("inst // Built by somebody, and friends", "end", "section with a comment") |
               sectionComment("inst,,,,,,,,,,", "end,,,,", "section lines with trailing commas") | binaryStream();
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
