// [sa] Command line around src/game/sa_mod_datafiles.cpp for tools/datafiles_check.py: runs the merge of one data file.
//   datafiles_cli DISCPATH BASEFILE OUTFILE [--disc DIR] [--veh FILE] [--weapfree N] [--anims a,b,..] [--split-weap] [--newweap MODEL:MODID:ID,..] [--weaptypes] [MODNAME=FILE ...]
// [sa] WEAPIDE: --weapfree / --anims set merge::Context weaponFree / animBlocks; --split-weap first moves each mod file's `weap`
// records out as sa_mods.cpp does for a mod's new IDE file (merge::splitSection), the merge then gets only those (*.ide paths).
// Prints "label=... changed=N added=N conflicts=N misfits=N guarded=N" and one line per note ("note: ..." / "guard: ..."), "share: MOD changed added misfits" per mod.
#include "game/sa_mod_datafiles.h"
#include "game/sa_mods_merge.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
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
    std::vector<std::string> handlings[2], newPeds;
    int own = 0;
    bool splitWeap = false;
    std::vector<std::pair<std::string, std::pair<int, int>>> newWeap;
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
        else if (a == "--handlings" && i + 1 < argc) // [sa] names,names: the disc's, and those of the vehicles mods add
        {
            const std::string l = argv[++i];
            size_t from = 0;
            for (size_t to = 0; to != std::string::npos; from = to + 1)
            {
                to = l.find(',', from);
                handlings[own].push_back(l.substr(from, to == std::string::npos ? to : to - from));
            }
            (own ? ctx.newHandling : ctx.handlingNames) = &handlings[own];
            own = 1;
        }
        else if (a == "--newpeds" && i + 1 < argc)
        {
            newPeds.push_back(argv[++i]);
            ctx.newPeds = &newPeds;
        }
        else if (a == "--newcars") // [sa] vehicles.ide: every vehicle the disc does not have is accepted
            ctx.newVehicle = [](std::vector<std::string> &, std::string &) { return true; };
        else if (a == "--split-weap")
            splitWeap = true;
        else if (a == "--newweap" && i + 1 < argc) // MODEL:MODID:ID[,...]: the mods' new weapon models and the ids they got
        {
            for (const char *c = argv[++i]; *c;)
            {
                char name[32] = {};
                int from = 0, to = 0, used = 0;
                if (std::sscanf(c, "%31[^:]:%d:%d%n", name, &from, &to, &used) != 3)
                    break;
                newWeap.push_back({name, {from, to}});
                c += used + (c[used] == ',');
            }
            ctx.newWeapon = [&newWeap](const std::string &, std::vector<std::string> &f, std::string &why) {
                for (const auto &[name, ids] : newWeap)
                    if (name == f[1])
                    {
                        if (f[0] != std::to_string(ids.second))
                            why = "id " + f[0] + " -> " + std::to_string(ids.second), f[0] = std::to_string(ids.second);
                        return true;
                    }
                why = "no model file";
                return false;
            };
            ctx.weaponModel = [&newWeap](const std::string &, int id) {
                for (const auto &[name, ids] : newWeap)
                    if (ids.first == id)
                        return ids.second;
                return id >= 321 && id <= 372 ? id : -1; // the disc's weapon models
            };
        }
        else if (a == "--weaptypes") // weapon.dat lines with a name of their own are kept
            ctx.newWeaponType = [](const std::string &, const std::string &, const std::string &, std::string &) { return true; };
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
            merge::splitSection(b, "weap", keep, weap, n);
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
    if (!viaDatafiles && kind != merge::Kind::CarMods && kind != merge::Kind::Ide && kind != merge::Kind::Handling && kind != merge::Kind::Weapon) // [sa] carmods.dat / *.ide: the line-based merge (sa_mods_merge.cpp) and its guards
    {
        std::printf("not handled\n");
        return 1;
    }
    const merge::Result r = viaDatafiles ? datafiles::run(path, base, srcs, ctx) : merge::run(kind, base, srcs, ctx);
    std::ofstream(argv[3], std::ios::binary).write(reinterpret_cast<const char *>(r.bytes.data()), static_cast<std::streamsize>(r.bytes.size()));
    std::printf("label=%s changed=%zu added=%zu conflicts=%zu misfits=%zu guarded=%zu\n", viaDatafiles ? datafiles::label(path) : kind == merge::Kind::Ide ? "ide" : kind == merge::Kind::Weapon ? "weapon.dat" : "carmods.dat", r.changed, r.added, r.conflicts, r.misfits, r.guarded);
    for (size_t i = 0; i < r.shares.size(); ++i) // each mod's own part
        std::printf("share: %s %zu %zu %zu\n", names[i].c_str(), r.shares[i].changed, r.shares[i].added, r.shares[i].misfits);
    for (const std::string &n : splits)
        std::printf("%s\n", n.c_str());
    for (const std::string &n : r.notes)
        std::printf("note: %s\n", n.c_str());
    for (const std::string &n : r.guardNotes)
        std::printf("guard: %s\n", n.c_str());
    return 0;
}
