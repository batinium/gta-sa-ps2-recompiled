// [sa] Command line around src/game/sa_mod_datafiles.cpp for tools/datafiles_check.py: runs the merge of one data file.
//   datafiles_cli DISCPATH BASEFILE OUTFILE [--disc DIR] [--veh FILE] [--weapfree N] [--anims a,b,..] [--split-weap] [MODNAME=FILE ...]
// [sa] WEAPIDE: --weapfree / --anims set merge::Context weaponFree / animBlocks; --split-weap first moves each mod file's `weap`
// records out as sa_mods.cpp does for a mod's new IDE file (merge::splitWeapLines), the merge then gets only those (*.ide paths).
// Prints "label=... changed=N added=N conflicts=N misfits=N guarded=N" and one line per note ("note: ..." / "guard: ...").
#include "game/sa_mod_datafiles.h"
#include "game/sa_mods_merge.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

static std::vector<uint8_t> slurp(const std::string &path, bool &ok)
{
    std::ifstream in(path, std::ios::binary);
    ok = static_cast<bool>(in);
    return ok ? std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {}) : std::vector<uint8_t>();
}

int main(int argc, char **argv)
{
    using namespace gtasa::mods;
    if (argc < 4)
    {
        std::fprintf(stderr, "usage: datafiles_cli DISCPATH BASEFILE OUTFILE [--disc DIR] [--veh FILE] [MOD=FILE ...]\n");
        return 2;
    }
    const std::string path = argv[1];
    bool ok = false;
    const std::vector<uint8_t> base = slurp(argv[2], ok);
    if (!ok)
        return 2;
    merge::Context ctx;
    ctx.discPath = path;
    std::string discDir;
    std::vector<std::string> vehicles;
    std::vector<std::vector<uint8_t>> bodies;
    std::vector<std::string> names;
    std::vector<std::string> anims;
    bool splitWeap = false;
    std::vector<std::string> splits;
    for (int i = 4; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--disc" && i + 1 < argc)
            discDir = argv[++i];
        else if (a == "--veh" && i + 1 < argc)
        {
            std::ifstream in(argv[++i]);
            for (std::string l; std::getline(in, l);)
                if (!l.empty())
                    vehicles.push_back(l);
        }
        else if (a == "--weapfree" && i + 1 < argc)
            ctx.weaponFree = std::atoi(argv[++i]);
        else if (a == "--anims" && i + 1 < argc)
        {
            std::string cur;
            for (const char *c = argv[++i];; ++c)
                if (*c == ',' || *c == 0)
                {
                    if (!cur.empty())
                        anims.push_back(cur);
                    cur.clear();
                    if (!*c)
                        break;
                }
                else
                    cur.push_back(*c);
        }
        else if (a == "--split-weap")
            splitWeap = true;
        else if (const size_t eq = a.find('='); eq != std::string::npos)
        {
            names.push_back(a.substr(0, eq));
            bodies.push_back(slurp(a.substr(eq + 1), ok));
            if (!ok)
                return 2;
        }
    }
    if (!vehicles.empty())
        ctx.vehicles = &vehicles;
    if (!anims.empty())
        ctx.animBlocks = &anims;
    if (splitWeap)
        for (auto &b : bodies)
        {
            std::vector<uint8_t> keep, weap;
            size_t n = 0;
            merge::splitWeapLines(b, keep, weap, n);
            splits.push_back("split: " + std::to_string(n) + " weap lines, " + std::to_string(keep.size()) + " bytes kept");
            b = weap;
        }
    if (!discDir.empty())
        ctx.readDisc = [discDir](const std::string &p, std::vector<uint8_t> &out) {
            bool good = false;
            out = slurp(discDir + "/" + p, good);
            return good;
        };
    std::vector<merge::Source> srcs;
    for (size_t i = 0; i < names.size(); ++i)
        srcs.push_back({names[i], &bodies[i]});
    const bool viaDatafiles = datafiles::handles(path);
    const merge::Kind kind = merge::kindOf(path);
    if (!viaDatafiles && kind != merge::Kind::CarMods && kind != merge::Kind::Ide) // [sa] carmods.dat / *.ide: the line-based merge (sa_mods_merge.cpp) and its guards
    {
        std::printf("not handled\n");
        return 1;
    }
    const merge::Result r = viaDatafiles ? datafiles::run(path, base, srcs, ctx) : merge::run(kind, base, srcs, ctx);
    std::ofstream(argv[3], std::ios::binary).write(reinterpret_cast<const char *>(r.bytes.data()), static_cast<std::streamsize>(r.bytes.size()));
    std::printf("label=%s changed=%zu added=%zu conflicts=%zu misfits=%zu guarded=%zu\n", viaDatafiles ? datafiles::label(path) : kind == merge::Kind::Ide ? "ide" : "carmods.dat", r.changed, r.added, r.conflicts, r.misfits, r.guarded);
    for (const std::string &n : splits)
        std::printf("%s\n", n.c_str());
    for (const std::string &n : r.notes)
        std::printf("note: %s\n", n.c_str());
    for (const std::string &n : r.guardNotes)
        std::printf("guard: %s\n", n.c_str());
    return 0;
}
