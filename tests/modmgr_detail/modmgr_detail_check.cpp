// Checks what a mod changes (src/game/sa_modmgr_detail.cpp) on canned loader reports: a car mod with a conflict, a map + data mod, a
// script mod (Lua and CLEO), a sound mod, an .asi-only mod, a weapon mod, and the edge cases (off, overridden, unmatched).
// No game, no disc, no files: the detail is a pure function of a ModReport and the conflicts.
#include "game/sa_modmgr_detail.h"

#include <cstdio>
#include <filesystem>

using namespace gtasa::modmgr::detail;
using Disc = gtasa::mods::ModDisc;
using FS = Disc::FileStatus;

static int g_fail = 0;
#define CHECK(c)                                                     \
    do                                                               \
    {                                                                \
        if (!(c))                                                    \
        {                                                            \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                \
        }                                                            \
    } while (0)

static void addFile(Disc::ModReport &m, const std::string &rel, FS st, const std::string &target = "", const std::string &detail = "", const std::string &by = "")
{
    Disc::FileReport f;
    f.rel = rel, f.ext = std::filesystem::path(rel).extension().string(), f.status = st, f.target = target, f.detail = detail, f.by = by;
    m.entries.push_back(f);
}
static Disc::ModReport modReport(const std::string &name)
{
    Disc::ModReport m;
    m.name = name;
    return m;
}
static bool resolveCanned(Named &out, const std::string &leaf) // the resolver of the game: two cars, one gun
{
    std::string s = leaf.substr(0, leaf.rfind('.'));
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s == "cadrona")
        return out = {"vehicle", "Cadrona", 527}, true;
    if (s == "infernus")
        return out = {"vehicle", "Infernus", 411}, true;
    if (s == "ak47")
        return out = {"weapon", "AK-47", 30}, true;
    return false;
}
static const Resolver kResolve = [](const std::string &leaf, Named &out) { return resolveCanned(out, leaf); };

static const Group *group(const ModDetail &d, Kind k)
{
    for (const Group &g : d.groups)
        if (g.kind == k)
            return &g;
    return nullptr;
}

int main()
{
    // a car mod: two cars (dff + txd each), the second one also in a second mod that wins
    {
        Disc::ModReport m = modReport("HDCars");
        addFile(m, "models/cadrona.dff", FS::Loaded, "gta3.img/cadrona.dff");
        addFile(m, "models/cadrona.txd", FS::Loaded, "gta3.img/cadrona.txd");
        addFile(m, "models/infernus.dff", FS::Overridden, "gta3.img/infernus.dff", "", "BetterCars");
        addFile(m, "readme.txt", FS::Unmatched);
        Disc::Conflict cf;
        cf.target = "gta3.img/infernus.dff", cf.winner = "BetterCars", cf.losers = {"HDCars"};
        const ModDetail d = buildDetail(m, {cf}, kResolve);
        const Group *v = group(d, Kind::Vehicle);
        CHECK(v && v->items.size() == 2);
        CHECK(v && v->items[0].name == "Cadrona" && v->items[0].what == "model, textures");
        CHECK(v && v->items[0].replaces.find("replaces the game's cadrona.dff") == 0 && v->items[0].replaces.find("vehicle 527") != std::string::npos);
        CHECK(v && v->items[0].state == State::Applied && v->items[0].rivals.empty());
        CHECK(v && v->items[1].name == "Infernus" && v->items[1].state == State::Loses);
        CHECK(v && v->items[1].rivals.size() == 1 && v->items[1].rivals[0] == "BetterCars" && !v->items[1].wins);
        CHECK(d.loses == 1 && d.wins == 0 && d.conflicts.size() == 1 && d.conflicts[0].winner == "BetterCars");
        CHECK(d.summary == "2 vehicles");
        CHECK(!group(d, Kind::Other)); // the readme is not a change
    }
    // a map + data mod: handling merged, an IDE, a new model
    {
        Disc::ModReport m = modReport("MapAndData");
        addFile(m, "data/handling.cfg", FS::Merged, "DATA/HANDLING.CFG");
        addFile(m, "data/maps/town/town.ipl", FS::Loaded, "DATA/MAPS/TOWN/TOWN.IPL");
        addFile(m, "data/maps/town/town.ide", FS::Merged, "DATA/MAPS/TOWN/TOWN.IDE");
        addFile(m, "models/newcar.dff", FS::Loaded, "MODELS/MODADD.IMG/newcar.dff");
        const ModDetail d = buildDetail(m, {}, kResolve);
        const Group *dt = group(d, Kind::Data), *mp = group(d, Kind::Map);
        CHECK(dt && dt->items.size() == 1 && dt->items[0].merged && dt->items[0].replaces == "replaces the game's file DATA/HANDLING.CFG");
        CHECK(mp && mp->items.size() == 2);
        CHECK(d.summary.find("1 data file") != std::string::npos && d.summary.find("2 map files") != std::string::npos);
        CHECK(replacesText("MODELS/MODADD.IMG/newcar.dff", "").find("adds a new model") == 0);
    }
    // scripts: Lua and CLEO, plus PC code that is not a defect
    {
        Disc::ModReport m = modReport("Scripts");
        addFile(m, "scripts/hello.lua", FS::Script);
        addFile(m, "cleo/trainer.cs", FS::Script);
        addFile(m, "cleo/other.csi", FS::Script);
        addFile(m, "plugin.asi", FS::Unsupported, "", "PC plug-in");
        addFile(m, "cleo/data.ini", FS::Unsupported, "", "CLEO folder data");
        const ModDetail d = buildDetail(m, {}, kResolve);
        CHECK(group(d, Kind::Lua) && group(d, Kind::Lua)->items.size() == 1);
        CHECK(group(d, Kind::Cleo) && group(d, Kind::Cleo)->items.size() == 2);
        CHECK(group(d, Kind::PcPlugin) && d.pcOnly == 2 && d.notUsed == 0);
        CHECK(d.summary == "2 CLEO scripts, 1 Lua script" || d.summary == "1 Lua script, 2 CLEO scripts");
        CHECK(d.summary.find("plug-in") == std::string::npos);
    }
    // a weapon + a sound mod; the mod is off
    {
        Disc::ModReport m = modReport("Guns");
        m.enabled = false;
        addFile(m, "models/ak47.dff", FS::Disabled, "gta3.img/ak47.dff");
        addFile(m, "audio/sfx/shot.wav", FS::Disabled, "AUDIO/SFX/SHOT.WAV");
        const ModDetail d = buildDetail(m, {}, kResolve);
        CHECK(group(d, Kind::Weapon) && group(d, Kind::Weapon)->items[0].name == "AK-47" && group(d, Kind::Weapon)->items[0].state == State::Off);
        CHECK(group(d, Kind::Sound));
        CHECK(d.summary == "1 weapon, 1 sound");
    }
    // unmatched / skipped files are listed as not used and left out of the summary; a unresolved model keeps its file name
    {
        Disc::ModReport m = modReport("Odd");
        addFile(m, "models/zzzzcar.dff", FS::Unmatched);
        addFile(m, "models/cadrona.dff", FS::Skipped, "gta3.img/cadrona.dff", "too big");
        addFile(m, "textures/hud.txd", FS::Loaded, "gta3.img/hud.txd");
        const ModDetail d = buildDetail(m, {}, kResolve);
        CHECK(d.notUsed == 2);
        CHECK(d.summary == "1 texture");
        const Group *v = group(d, Kind::Vehicle);
        CHECK(v && v->items.size() == 1 && v->items[0].note == "too big");
    }
    // a conflict the mod wins, and a merged one (nobody loses)
    {
        Disc::ModReport m = modReport("Winner");
        addFile(m, "models/cadrona.dff", FS::Loaded, "gta3.img/cadrona.dff");
        addFile(m, "data/handling.cfg", FS::Merged, "DATA/HANDLING.CFG");
        Disc::Conflict a, b;
        a.target = "gta3.img/cadrona.dff", a.winner = "Winner", a.losers = {"Old", "Older"};
        b.target = "DATA/HANDLING.CFG", b.winner = "Winner", b.losers = {"Old"}, b.merged = true;
        const ModDetail d = buildDetail(m, {a, b}, kResolve);
        CHECK(d.wins == 1 && d.loses == 0 && d.conflicts.size() == 2);
        const Group *v = group(d, Kind::Vehicle);
        CHECK(v && v->items[0].wins && v->items[0].rivals.size() == 2 && v->items[0].state == State::Applied);
    }
    CHECK(std::string(kindNoun(Kind::Ped, 1)) == "ped" && std::string(kindNoun(Kind::Ped, 3)) == "peds");
    CHECK(summaryOf(ModDetail()).empty());
    std::printf(g_fail ? "modmgr_detail: %d failed\n" : "modmgr_detail: all ok\n", g_fail);
    return g_fail ? 1 : 0;
}
