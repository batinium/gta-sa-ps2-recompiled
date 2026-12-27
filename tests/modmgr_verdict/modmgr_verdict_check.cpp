// Checks the Mod Bay verdict (src/game/sa_modmgr_verdict.cpp) on canned loader reports: a Misterix-like total conversion, a car mod,
// a sound mod, a map mod, an .asi-only mod, a weapon pack, and the edge cases (off, overridden, other game, script stops).
// No game, no disc, no files: the verdict is a pure function of a ModReport.
#include "game/sa_modmgr_verdict.h"

#include <algorithm>
#include <cstdio>

using namespace gtasa::modmgr;
using Disc = gtasa::mods::ModDisc;
using FS = Disc::FileStatus;

static int g_fail = 0;
#define CHECK(c)                                                          \
    do                                                                    \
    {                                                                     \
        if (!(c))                                                         \
        {                                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);      \
            ++g_fail;                                                     \
        }                                                                 \
    } while (0)

static std::string extOf(const std::string &rel)
{
    const size_t p = rel.rfind('.');
    std::string e = p == std::string::npos ? "" : rel.substr(p);
    for (char &c : e)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e;
}
static void add(Disc::ModReport &m, const std::string &rel, FS st, const std::string &target = "", const std::string &detail = "", const std::string &by = "")
{
    Disc::FileReport f;
    f.rel = rel, f.ext = extOf(rel), f.status = st, f.target = target, f.detail = detail, f.by = by;
    m.entries.push_back(f);
    if (st == FS::Loaded || st == FS::Merged || st == FS::Script)
        ++m.files;
}
static Disc::ModReport mod(const std::string &name)
{
    Disc::ModReport m;
    m.name = name;
    return m;
}
static bool hasGroup(const Verdict &v, WhyGroup g, const char *part = nullptr, bool harmless = false)
{
    for (const Why &w : v.why)
        if (w.group == g && (!part || w.text.find(part) != std::string::npos) && (!harmless || w.harmless))
            return true;
    return false;
}
static bool hasKind(const Verdict &v, const char *k) { return std::find(v.kinds.begin(), v.kinds.end(), k) != v.kinds.end(); }
static void dump(const char *name, const Verdict &v)
{
    std::printf("%-22s %-22s | %s\n", name, v.chip.c_str(), v.headline.c_str());
    for (const Why &w : v.why)
        std::printf("    [%s%s] %s %s\n", groupTitle(w.group), w.harmless ? ", harmless" : "", w.text.c_str(), whyExamples(w).c_str());
}
// the mod's verdict, printed under `name` (the log the check shows)
static Verdict judged(const char *name, const Disc::ModReport &m, const Extras &ex = Extras())
{
    const Verdict v = judgeMod(m, ex);
    dump(name, v);
    return v;
}

static Extras scripts(std::initializer_list<ScriptFact> facts)
{
    Extras ex;
    ex.scripts = facts;
    return ex;
}
static const char *const kCleo = "CLEO script: runs through the CLEO layer (see cleo list)";

static Disc::ModReport misterix()
{
    Disc::ModReport m = mod("Misterix 3");
    add(m, "data/main.scm", FS::Loaded, "DATA/SCRIPT/MAIN.SCM");
    add(m, "data/maps/misterix.ide", FS::Merged, "DATA/MAPS/MISTERIX.IDE", "merged into DATA/MAPS/MISTERIX.IDE (ide): 40 lines changed, 0 added");
    add(m, "data/maps/misterix.ipl", FS::Merged, "DATA/MAPS/MISTERIX.IPL", "merged into DATA/MAPS/MISTERIX.IPL (ipl): 12 lines changed, 0 added");
    add(m, "data/maps/stream0.ipl", FS::Skipped, "", "binary IPL with PC model ids (no names to translate them): left out, the disc's stream stays");
    add(m, "data/maps/stream1.ipl", FS::Skipped, "", "binary IPL with PC model ids (no names to translate them): left out, the disc's stream stays");
    for (int i = 0; i < 30; ++i)
        add(m, "cleo/script" + std::to_string(i) + ".cs", FS::Script, "", "CLEO script: runs through the CLEO layer (see cleo list)");
    add(m, "models/a.dff", FS::Loaded, "gta3.img/a.dff");
    add(m, "models/a.txd", FS::Loaded, "gta3.img/a.txd");
    add(m, "models/loading_screens_backup/a.dff", FS::Duplicate, "", "duplicate in the same mod, kept models/a.dff");
    add(m, "SilentPatchSA.asi", FS::Unsupported, "", "PC plug-in (native code for the PC game): not used here");
    add(m, "readme.txt", FS::Unmatched, "", "matches no file of the disc");
    m.hasScripts = true;
    return m;
}

int main()
{
    // 0. a texture pack: its archives are read in place, a small one is unpacked and its files count, a whole-game one is left out
    {
        Disc::ModReport m = mod("Map textures");
        add(m, "models/tex_a.img", FS::Loaded, "", "texture archive: 628 dictionaries replace the disc's textures by name, read from the archive");
        add(m, "models/gta_int.img", FS::Unsupported, "", "IMG archive of 2 entries: unpacked into _unpacked_gta_int/ (2 files), they are matched like loose files");
        add(m, "models/_unpacked_gta_int/a.dff", FS::Loaded, "gta_int.img/a.dff");
        Verdict v = judged("texture pack", m);
        CHECK(v.kind == VerdictKind::Works && v.leftOut == 0 && v.status.why == "all_used");
        CHECK(hasGroup(v, WhyGroup::Note, "used one by one", true) && !hasGroup(v, WhyGroup::NotSupported));
        add(m, "models/gta3.img", FS::Unsupported, "", "whole-game IMG with 13557 entries (a vanilla copy would replace everything): not unpacked; mod.ini img_full=1 unpacks it, or switch it off");
        v = judged("texture pack + gta3.img", m);
        CHECK(v.kind == VerdictKind::Partly && v.leftOut == 1 && v.status.why == "archive_left" && v.status.name == "gta3.img");
        CHECK(hasGroup(v, WhyGroup::NotSupported, "whole-game IMG"));
    }
    // 1. Misterix-like: the player took the script access away
    {
        Disc::ModReport m = misterix();
        const Verdict w = judged("misterix (main menu)", m); // no script has started yet
        CHECK(w.kind == VerdictKind::NotTried && w.status.why == "scripts_wait");
        m.scriptAccess = false;
        const Extras stops = scripts({{"script0.cs", ScriptFact::Runs, ""}, {"script1.cs", ScriptFact::NeedsAccess, "writes global variable at byte 40: script access is off for this mod (revoked)"}});
        const Verdict v = judged("misterix (revoked)", m, stops);
        CHECK(v.kind == VerdictKind::NeedsAccess && v.chip == "SCRIPT ACCESS OFF" && v.status.name == "script1.cs");
        CHECK(hasGroup(v, WhyGroup::NeedsOk, "script access"));
        CHECK(hasGroup(v, WhyGroup::NotSupported, "PC plug-ins", true));
        CHECK(hasGroup(v, WhyGroup::Note, "same file twice", true));
        CHECK(hasGroup(v, WhyGroup::LeftOut, "binary IPL", true));
        CHECK(hasKind(v, "scripts") && hasKind(v, "models") && hasKind(v, "map"));
        m.scriptAccess = true;
        const Verdict a = judged("misterix (on)", m, scripts({{"script0.cs", ScriptFact::Runs, ""}, {"script1.cs", ScriptFact::Runs, ""}}));
        CHECK(a.kind == VerdictKind::Works && a.status.why == "plugin_left" && a.status.name == "SilentPatchSA.asi");
        CHECK(a.leftOut == 0); // nothing harmless counts
        CHECK(hasGroup(a, WhyGroup::Note, "total conversion", true));
        CHECK(!hasGroup(a, WhyGroup::NeedsOk));
    }
    // 1b. an .img read in place is not "left out" and not "not run"; one with nothing used still is
    {
        Disc::ModReport m = mod("archive");
        add(m, "models/gta3.img", FS::Unsupported, "", "IMG archive of 10 entries: 9 used (read from the archive), 1 the same as the disc's left out; mod.ini ignorefiles or switching the mod off turns it off");
        add(m, "a.dff", FS::Loaded, "gta3.img/a.dff");
        const Verdict v = judged("archive read in place", m);
        CHECK(v.leftOut == 0);
        CHECK(!hasGroup(v, WhyGroup::NotSupported));
        add(m, "models/gta_int.img", FS::Unsupported, "", "IMG archive of 10 entries: 0 used (read from the archive), 10 the same as the disc's left out");
        CHECK(judged("archive with nothing used", m).leftOut == 1);
    }
    // 2. a car mod: PC models drawn by the host, a readme
    {
        Disc::ModReport m = mod("Peugeot 405");
        add(m, "nebula.dff", FS::PcFormat, "host model drawer", "PC-format model: loaded by the host drawer");
        add(m, "nebula.txd", FS::PcFormat, "host model drawer", "PC-format texture dictionary: loaded by the host drawer");
        add(m, "readme.txt", FS::Unmatched, "", "matches no file of the disc");
        add(m, "preview.png", FS::Unmatched, "", "matches no file of the disc");
        const Verdict v = judged("car", m);
        CHECK(v.kind == VerdictKind::Works && v.chip == "WORKS");
        CHECK(v.applied == 2 && v.leftOut == 0);
        CHECK(hasKind(v, "models") && !hasKind(v, "sounds"));
    }
    // 3. a sound mod
    {
        Disc::ModReport m = mod("Real Weapon Sounds");
        for (int i = 0; i < 85; ++i)
            add(m, "Bank_046/s" + std::to_string(i) + ".wav", FS::Loaded, "AUDIO/SFX/GENRL");
        const Verdict v = judged("sounds", m);
        CHECK(v.kind == VerdictKind::Works);
        CHECK(hasKind(v, "sounds"));
        CHECK(v.applied == 85);
    }
    // 4. a map mod: remapped ids, binary IPLs left out, new objects
    {
        Disc::ModReport m = mod("Stunt map");
        add(m, "data/maps/lae.ide", FS::Merged, "DATA/MAPS/LA/LAE.IDE", "merged into DATA/MAPS/LA/LAE.IDE (ide): 3 lines changed, 120 added");
        add(m, "data/maps/lae.ipl", FS::Merged, "DATA/MAPS/LA/LAE.IPL", "merged into ...");
        add(m, "data/maps/lae_stream0.ipl", FS::Skipped, "", "binary IPL with PC model ids (no names to translate them): left out, the disc's stream stays");
        add(m, "models/ramp.dff", FS::Loaded, "MODELS/MODADD.IMG/ramp.dff", "new model entry in MODELS/MODADD.IMG (control command newids lists it)");
        const Verdict v = judged("map", m);
        CHECK(v.kind == VerdictKind::Works);
        CHECK(v.leftOut == 0);
        CHECK(hasKind(v, "map") && hasKind(v, "models"));
        CHECK(hasGroup(v, WhyGroup::Note, "remapped", true));
        CHECK(hasGroup(v, WhyGroup::Note, "new models", true));
    }
    // 5. only an .asi
    {
        Disc::ModReport m = mod("GPS no Radar");
        add(m, "SA_GPS.asi", FS::Unsupported, "", "PC plug-in (native code for the PC game): not used here, and not needed");
        add(m, "SA_GPS.ini", FS::Unmatched, "", "matches no file of the disc");
        const Verdict v = judged("asi only", m);
        CHECK(v.kind == VerdictKind::NotSupported && v.chip == "NOT SUPPORTED");
        CHECK(v.headline.find("PC plug-ins") != std::string::npos);
        CHECK(hasGroup(v, WhyGroup::NotSupported, "native PC code"));
        CHECK(v.applied == 0);
    }
    // 6. a weapon pack: models fine, loose pictures it ships are no loss
    {
        Disc::ModReport m = mod("Weapon pack");
        add(m, "models/ak47.dff", FS::Loaded, "gta3.img/ak47.dff");
        add(m, "models/ak47.txd", FS::Loaded, "gta3.img/ak47.txd");
        add(m, "data/weapon.dat", FS::Merged, "DATA/WEAPON.DAT", "merged into DATA/WEAPON.DAT (dat): 5 lines changed");
        for (int i = 0; i < 3; ++i)
            add(m, "hud/icon" + std::to_string(i) + ".png", FS::Planned, "", "loose texture (replaces a named texture of a dictionary): planned, not loaded yet");
        const Verdict v = judged("weapon pack", m);
        CHECK(v.kind == VerdictKind::Works);
        CHECK(v.applied == 3 && v.leftOut == 0);
        CHECK(hasGroup(v, WhyGroup::Note, "pictures", true));
        // groups are ordered Applied first, Good to know last
        CHECK(v.why.front().group == WhyGroup::Applied);
    }
    // 7. edge cases
    {
        Disc::ModReport off = mod("Off mod");
        off.enabled = false, off.reason = "modmanager.ini";
        add(off, "a.dff", FS::Disabled);
        CHECK(judgeMod(off).kind == VerdictKind::Off);

        Disc::ModReport lost = mod("Lost");
        add(lost, "a.dff", FS::Overridden, "gta3.img/a.dff", "replaced by Other (higher priority)", "Other");
        const Verdict lv = judged("overridden", lost);
        CHECK(lv.kind == VerdictKind::Replaced && lv.status.why == "all_replaced" && lv.status.name == "Other");

        // 34 of 40 files replaced by other mods: load order, not a fault
        Disc::ModReport some = mod("Some replaced");
        for (int i = 0; i < 40; ++i)
            add(some, "t" + std::to_string(i) + ".txd", i < 34 ? FS::Overridden : FS::Loaded, "gta3.img", "", i < 34 ? "Other" : "");
        const Verdict sv = judged("some overridden", some);
        CHECK(sv.kind == VerdictKind::Works && sv.leftOut == 0 && sv.status.why == "some_replaced" && sv.status.n == 34 && sv.status.name == "Other");

        Disc::ModReport other = mod("Another game");
        add(other, "models/x.dff", FS::Unmatched, "", "no file or archive entry of that name on the disc (a model id the PS2 game does not have?)");
        add(other, "models/y.dff", FS::Unmatched, "", "no file or archive entry of that name on the disc (a model id the PS2 game does not have?)");
        const Verdict ov = judged("other game", other);
        CHECK(ov.kind == VerdictKind::NotSupported);
        CHECK(ov.status.why == "no_match" && hasGroup(ov, WhyGroup::LeftOut, "no file or archive entry"));

        Disc::ModReport rar = mod("Archive inside");
        add(rar, "models.rar", FS::Unsupported, "", "an archive inside a mod: unpack it first");
        const Verdict rv = judged("archive", rar);
        CHECK(rv.kind == VerdictKind::NotSupported);

        // a script that stops: at once at something only the PC has, later by a fault, beside a model, beside another script
        Disc::ModReport gg = mod("Gravity Gun");
        add(gg, "cleo/gravity.cs", FS::Script, "", kCleo);
        const ScriptFact early{"gravity.cs", ScriptFact::Cannot, "0A8D refused: reads PC memory"}, late{"gravity.cs", ScriptFact::Stopped, "division by zero"};
        CHECK(judgeMod(gg).status.why == "scripts_wait");
        CHECK(judged("script that can't run", gg, scripts({early})).status.why == "scripts_cannot" && judgeMod(gg, scripts({early})).kind == VerdictKind::NotSupported);
        CHECK(judged("script that stops later", gg, scripts({late})).status.why == "script_late" && judgeMod(gg, scripts({late})).kind == VerdictKind::Partly);
        CHECK(judged("script that runs", gg, scripts({{"gravity.cs", ScriptFact::Runs, ""}})).kind == VerdictKind::Works);
        CHECK(judgeMod(gg, scripts({{"gravity.cs", ScriptFact::Runs, ""}, early})).kind == VerdictKind::NotSupported); // two threads of one file: the worst counts
        gg.hasScripts = true;
        CHECK(judgeMod(gg, scripts({{"gravity.cs", ScriptFact::Runs, ""}})).kind == VerdictKind::Works);
        gg.scriptAccess = false;
        CHECK(judgeMod(gg, scripts({{"gravity.cs", ScriptFact::NeedsAccess, "writes global variable"}})).kind == VerdictKind::NeedsAccess);
        gg.scriptAccess = true;
        add(gg, "models/gun.dff", FS::Loaded, "gta3.img/gun.dff");
        const Verdict gv = judged("gravity gun", gg, scripts({early}));
        CHECK(gv.kind == VerdictKind::Partly && gv.status.why == "scripts_some" && hasGroup(gv, WhyGroup::NotSupported, "PC memory"));
        Disc::ModReport pick = mod("Started by hand");
        add(pick, "cleo/a.csi", FS::Script, "", "CLEO script: started on request (the CLEO tab)");
        CHECK(judgeMod(pick).kind == VerdictKind::NotTried && judgeMod(pick).status.why == "on_request");
        CHECK(judgeMod(pick, scripts({{"a.csi", ScriptFact::Runs, ""}})).kind == VerdictKind::Works);
        Disc::ModReport lua = mod("Lua mod");
        add(lua, "scripts/main.lua", FS::Script, "", "Lua script");
        Extras lx;
        CHECK(judgeMod(lua, lx).kind == VerdictKind::NotTried);
        lx.lua = Extras::LuaRuns;
        CHECK(judgeMod(lua, lx).kind == VerdictKind::Works);
        lx.lua = Extras::LuaStopped, lx.luaWhy = "main.lua:3: syntax error";
        CHECK(judgeMod(lua, lx).kind == VerdictKind::Partly && judgeMod(lua, lx).status.why == "script_late");

        // sounds the game has no reader for; a readme and a picture; a picture no texture has the name of
        Disc::ModReport flac = mod("Flac sounds");
        add(flac, "a.flac", FS::Unmatched, "", "matches no file of the disc"), add(flac, "readme.txt", FS::Unmatched);
        CHECK(judged("unknown sounds", flac).kind == VerdictKind::NotSupported && judgeMod(flac).status.why == "unknown_format" && judgeMod(flac).status.name == "a.flac");
        Disc::ModReport doc = mod("Readme only");
        add(doc, "readme.txt", FS::Unmatched), add(doc, "leiame.txt", FS::Unmatched), add(doc, "image.png", FS::Loaded, "", "loose texture");
        Extras dx;
        dx.spareImages.insert("image.png");
        CHECK(judged("readme only", doc, dx).kind == VerdictKind::NoFiles);
        // an .asi beside models that work
        Disc::ModReport both = mod("Asi and models");
        add(both, "a.dff", FS::Loaded, "gta3.img/a.dff"), add(both, "ImgLimitAdjuster.asi", FS::Unsupported, "", "PC plug-in");
        CHECK(judged("asi + models", both).kind == VerdictKind::Works && judgeMod(both).status.why == "plugin_left");
        // 1 in 20: a few refused models are a note, many are a part that is missing; spare texture dictionaries only count when they are most of it
        Disc::ModReport few = mod("Few left");
        for (int i = 0; i < 100; ++i)
            add(few, "m" + std::to_string(i) + ".dff", i < 5 ? FS::Unmatched : FS::Loaded);
        CHECK(judgeMod(few).kind == VerdictKind::Works && judgeMod(few).status.why == "few_left");
        add(few, "x.dff", FS::Unmatched);
        CHECK(judgeMod(few).kind == VerdictKind::Partly && judgeMod(few).status.why == "files_left");
        Disc::ModReport need = both;
        need.missing.push_back("Base Pack");
        CHECK(judged("needs a mod", need).kind == VerdictKind::Partly && judgeMod(need).status.why == "needs_mod");

        // files another PC plug-in reads itself (a story mod's voices, props, scenes): none is the game's
        Disc::ModReport story = mod("Plug-in with its own sounds");
        add(story, "Story.asi", FS::Unsupported, "", "PC plug-in"), add(story, "Story/anim/a.anim", FS::Unmatched, "", "matches no file of the disc");
        for (int i = 0; i < 40; ++i)
            add(story, "Story/voice/X2A0" + std::to_string(i) + ".wav", FS::Skipped, "", "sound file outside a Bank_N folder");
        CHECK(judged("plug-in + own sounds", story).kind == VerdictKind::NotSupported && judgeMod(story).applied == 0);

        // a data file none of whose lines fit, beside a plug-in's own files: nothing of the mod is in use
        const char *const kNone = "merged into STREAM.INI (data file): 0 lines changed, 0 added, 2 misfit lines NOT applied (the PS2 game cannot take them; see the guard lines)";
        Disc::ModReport shaders = mod("Shader plug-in's files");
        add(shaders, "stream.ini", FS::Merged, "STREAM.INI", kNone), add(shaders, "models/details.txd", FS::Unmatched), add(shaders, "data/cycle.dat", FS::Unmatched);
        CHECK(judged("no line fits", shaders).kind == VerdictKind::NotSupported && judgeMod(shaders).applied == 0);
        // the PC's stock file (one PC-only line) beside three data files that work: no loss to speak of
        Disc::ModReport stock = mod("Three data files and a stock one");
        for (const char *f : {"surface.dat", "surfaud.dat", "surfinfo.dat"})
            add(stock, f, FS::Merged, f, "merged into DATA (data file): 24 lines changed, 0 added");
        add(stock, "procobj.dat", FS::Merged, "DATA/PROCOBJ.DAT", "merged into DATA/PROCOBJ.DAT (data file): 0 lines changed, 0 added, 1 misfit lines NOT applied (the PS2 game cannot take them; see the guard lines)");
        CHECK(judged("a stock data file", stock).kind == VerdictKind::Works && judgeMod(stock).leftOut == 1);
        // the disc's own file shipped again beside models that work: no loss
        Disc::ModReport same = mod("Ships the disc's file");
        add(same, "a.dff", FS::Loaded), add(same, "data/ped.dat", FS::Merged, "DATA/PED.DAT", "merged into DATA/PED.DAT (data file): 0 lines changed, 0 added");
        CHECK(judged("the disc's file again", same).kind == VerdictKind::Works && judgeMod(same).leftOut == 0 && judgeMod(same).applied == 1);
        // 10 lines changed is not "0 lines changed"
        Disc::ModReport ten = mod("Ten lines");
        add(ten, "data/ped.dat", FS::Merged, "DATA/PED.DAT", "merged into DATA/PED.DAT (data file): 10 lines changed, 0 added");
        CHECK(judgeMod(ten).kind == VerdictKind::Works);

        // a whole kind of its content that is not used is missed, however many other files work; one that another mod replaces is not
        Disc::ModReport films = mod("Conversion with movies");
        for (int i = 0; i < 150; ++i)
            add(films, "models/m" + std::to_string(i) + ".dff", FS::Loaded);
        CHECK(judgeMod(films).status.why == "all_used");
        add(films, "movies/logo.mpg", FS::Unmatched, "", "matches no file of the disc");
        CHECK(judged("movies left out", films).kind == VerdictKind::Partly && judgeMod(films).status.why == "files_left" && judgeMod(films).status.name == "logo.mpg");
        Disc::ModReport voices = mod("Models, and sounds nothing plays");
        for (int i = 0; i < 100; ++i)
            add(voices, "m" + std::to_string(i) + ".dff", FS::Loaded);
        add(voices, "a.wav", FS::Skipped);
        CHECK(judgeMod(voices).kind == VerdictKind::Partly);
        add(voices, "Bank_001/sound_001.wav", FS::Overridden, "", "", "Other");
        CHECK(judgeMod(voices).kind == VerdictKind::Works);

        // a mod of many scenes that its first script starts one by one: those that wait are no loss, one with a command that is missing is
        Disc::ModReport scenes = mod("Many scenes");
        add(scenes, "cleo/root.cs", FS::Script, "", kCleo);
        for (int i = 0; i < 60; ++i)
            add(scenes, "cleo/s/scene" + std::to_string(i) + ".cs", FS::Script, "", kCleo);
        add(scenes, "cleo/s/mission.cm", FS::Unsupported, "", "CLEO script: compiled for the PC game"), add(scenes, "spare.dff", FS::Unmatched), add(scenes, "used.dff", FS::Loaded);
        const Extras awake = scripts({{"root.cs", ScriptFact::Runs, ""}});
        CHECK(judged("scenes that wait", scenes, awake).kind == VerdictKind::Works && judgeMod(scenes, awake).leftOut == 1);
        add(scenes, "cleo/s/beach.cs", FS::Script, "", std::string(kCleo) + ". Needs commands this version does not have: X (the script stops at the first one it meets)");
        CHECK(judged("a scene that can't run", scenes, awake).kind == VerdictKind::Partly && judgeMod(scenes, awake).status.name == "beach.cs");
        CHECK(judgeMod(scenes, scripts({{"root.cs", ScriptFact::Runs, ""}, {"beach.cs", ScriptFact::Runs, ""}})).kind == VerdictKind::Works); // it ran: what the game saw counts

        // a refused file counts
        Disc::ModReport ref = mod("Big script");
        add(ref, "data/main.scm", FS::Skipped, "DATA/SCRIPT/MAIN.SCM", "not applied, the disc's file stays: over the PS2 script limits");
        add(ref, "models/a.dff", FS::Loaded, "gta3.img/a.dff");
        CHECK(judgeMod(ref).kind == VerdictKind::Partly);

        // a settings page for another mod's ini (examples/mods/settings-for-ini): no game file, settings declared: it works; none declared: not
        Disc::ModReport page = mod("Settings for an ini mod");
        add(page, "GlowMod.ini", FS::Unmatched, "", "matches no file of the disc");
        add(page, "settings.json", FS::Unmatched, "", "matches no file of the disc");
        Extras pageEx;
        pageEx.settings = 3;
        CHECK(judgeMod(page, pageEx).kind == VerdictKind::Works);
        CHECK(judgeMod(page, pageEx).status.why == "settings_only");
        CHECK(judgeMod(page).kind == VerdictKind::NotSupported);
        page.enabled = false;
        CHECK(judgeMod(page, pageEx).kind == VerdictKind::Off);

        // a working car mod with a PC installer package and an archive of screenshots left inside: nothing is left out
        Disc::ModReport extra = mod("Heli with extras");
        add(extra, "hunter.dff", FS::Loaded, "gta3.img/hunter.dff");
        add(extra, "HunterReplacement.ggm", FS::Unmatched, "", "matches no file of the disc");
        add(extra, "images.rar", FS::Unsupported, "", "archive, not unpacked");
        CHECK(judgeMod(extra).chip == "WORKS");
        CHECK(hasGroup(judgeMod(extra), WhyGroup::Note, "archive inside", true));
        // an archive and nothing else is still not supported
        Disc::ModReport packed = mod("Still packed");
        add(packed, "mod.rar", FS::Unsupported, "", "archive, not unpacked");
        CHECK(judgeMod(packed).kind == VerdictKind::NotSupported);

        CHECK(judgeMod(packed).status.why == "packed");

        // the file the launcher reads: what is written is what is read
        namespace ms = core::modstatus;
        ms::Record rec;
        rec.status = {ms::Chip::Partly, "files_left", 4, "a b.dff"};
        rec.print = "1-2-3", rec.scripts = true;
        const ms::Records back = ms::parseRecords("; a note\n" + ms::recordText("My Mod", rec));
        CHECK(back.size() == 1 && back.count("my mod") && back.at("my mod").status == rec.status && back.at("my mod").print == rec.print && back.at("my mod").scripts && !back.at("my mod").access);
        for (const ms::ChipText &t : ms::kChips)
            CHECK(ms::chipForKey(t.key) == t.chip);

        // deterministic
        const Verdict a = judgeMod(misterix()), b = judgeMod(misterix());
        CHECK(a.chip == b.chip && a.headline == b.headline && a.why.size() == b.why.size() && a.kinds == b.kinds);
    }
    std::printf(g_fail ? "modmgr_verdict_check: %d FAILED\n" : "modmgr_verdict_check: all ok\n", g_fail);
    return g_fail ? 1 : 0;
}
