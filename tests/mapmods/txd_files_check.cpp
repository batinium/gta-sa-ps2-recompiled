// [sa] Headless check of mapmods::Remapper::dropMissingTxds (src/game/sa_mapmods.cpp): IDE lines of a mod that name a texture
// dictionary the game has no file for; and placements that name a model by its key. Made-up names only. tools/mods_txdfile_check.py builds and runs it.
#include "game/sa_keygen.h"
#include "game/sa_mapmods.h"

#include <cstdio>

static int g_fail = 0;
#define CHECK(c, what) do { const bool ok = (c); std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); g_fail += !ok; } while (0)

int main()
{
    using Bytes = std::vector<uint8_t>;
    auto bytes = [](const std::string &s) { return Bytes(s.begin(), s.end()); };
    gtasa::mapmods::Remapper r;
    r.addDiscIde(bytes("objs\n10, house, houses, 100, 0\n11, Lamp, generic, 50, 0\nend\ntxdp\nroads, road_parent\nend\n"));

    size_t lines = 0;
    std::map<std::string, size_t> missing;
    auto run = [&](const std::string &ide) {
        missing.clear();
        lines = 0;
        const Bytes out = r.dropMissingTxds(bytes(ide), [](const std::string &t) { return t == "inimg" || t == "road_parent"; }, missing);
        for (const auto &[name, n] : missing)
            lines += n;
        return std::string(out.begin(), out.end());
    };
    CHECK(run("txdp\r\nsigns, PC_only\r\nhouses, inimg\r\nend\r\n") == "txdp\r\nhouses, inimg\r\nend\r\n" && missing.count("pc_only") && lines == 1,
          "txdp: a parent without a file goes, one an archive has stays");
    CHECK(run("txdp\nRoads, pc_only\nend\n") == "txdp\nRoads, road_parent\nend\n", "txdp: a dictionary with a disc parent gets it back");
    CHECK(run("objs\n10, HOUSE,  pc_only , 300, 4 # far\nend\n") == "objs\n10, HOUSE,  houses , 300, 4 # far\nend\n", "objs: a disc model keeps its disc dictionary, the rest of the line stays");
    CHECK(run("tobj\n12, newthing, pc_only, 300, 4, 6, 20\nend\n") == "tobj\n12, newthing, generic, 300, 4, 6, 20\nend\n", "tobj: a model the disc does not have gets `generic`");
    const std::string fine = "objs\n10, house, generic, 300, 4\n11, lamp, inimg, 50, 0\nend\n2dfx\n10, 1, 2, pc_only\nend\n";
    CHECK(run(fine) == fine && missing.empty(), "names the disc's IDE files use, names in an archive and other sections stay");
    run("txdp\na, one\nb, one\nc, two\nend\n");
    CHECK(missing.size() == 2 && missing["one"] == 2 && missing["two"] == 1, "each missing name with its number of lines");
    {
        char key[16];
        std::snprintf(key, sizeof key, "hash_%08x", gtasa::keygen::uppercaseKey("lamp"));
        const Bytes ipl = r.rewriteIpl("m", bytes("inst\n11, " + std::string(key) + ", 0, 1, 2, 3, 0, 0, 0, 1, -1\n11, hash_12345678, 0, 1, 2, 3, 0, 0, 0, 1, -1\nend\n"));
        const std::string t(ipl.begin(), ipl.end());
        CHECK(t.find(key) != std::string::npos && t.find("12345678") == std::string::npos, "ipl: hash_<name key> finds the model, an unknown key is left out");
    }
    {
        // whose pictures a model gets: its line's dictionary and that one's parents, the nearest first; each mod's own line for its own model
        gtasa::mapmods::Remapper m;
        m.addModIde("fix", bytes("objs\n10, House, Bridge, 100, 0\nend\ntxdp\nbridge, Bridge_More\nbridge_more, all\nend\n"));
        m.addModIde("other", bytes("objs\n77, house, elsewhere, 100, 0\nend\ntxdp\nall, bridge\nend\n"));
        std::unordered_map<std::string, std::string> of, parent;
        m.modDictionaries(of, parent);
        CHECK(of["house\nfix"] == "bridge" && of["house\nother"] == "elsewhere" && of["house"] == "elsewhere", "dictionaries: the line of the model's own mod, else the last one");
        const auto chain = gtasa::mapmods::Remapper::dictionaryChain(of["house\nfix"], [&](const std::string &t) { return parent.count(t) ? parent[t] : std::string(); });
        CHECK((chain == std::vector<std::string>{"bridge", "bridge_more", "all"}), "dictionaries: the parents follow, a ring of them ends");
    }
    std::printf(g_fail ? "%d failed\n" : "all ok\n", g_fail);
    return g_fail != 0;
}
