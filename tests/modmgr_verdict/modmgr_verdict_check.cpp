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
static Verdict judged(const char *name, const Disc::ModReport &m)
{
    const Verdict v = judgeMod(m);
    dump(name, v);
    return v;
}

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
    m.wants.push_back("cleo_globals");
    return m;
}

int main()
{
    // 1. Misterix-like: scripts held until allowed
    {
        Disc::ModReport m = misterix();
        const Verdict v = judged("misterix (not allowed)", m);
        CHECK(v.kind == VerdictKind::NeedsPermission);
        CHECK(v.chip == "NEEDS PERMISSION");
        CHECK(hasGroup(v, WhyGroup::NeedsOk, "script access"));
        CHECK(hasGroup(v, WhyGroup::NotSupported, "PC plug-ins", true));
        CHECK(hasGroup(v, WhyGroup::Note, "same file twice", true));
        CHECK(hasGroup(v, WhyGroup::LeftOut, "binary IPL", true));
        CHECK(hasKind(v, "scripts") && hasKind(v, "models") && hasKind(v, "map"));
        CHECK(v.leftOut == 0); // nothing harmless counts
        m.allowed.push_back("cleo_globals");
        const Verdict a = judged("misterix (allowed)", m);
        CHECK(a.kind == VerdictKind::Check); // total conversion + remapped ids: worth a look, not a defect
        CHECK(hasGroup(a, WhyGroup::Note, "total conversion", true));
        CHECK(!hasGroup(a, WhyGroup::NeedsOk));
        // the CLEO line carries the count and 3 example names
        for (const Why &w : v.why)
            if (w.group == WhyGroup::NeedsOk)
            {
                CHECK(w.count == 30);
                CHECK(w.examples.size() == 3);
            }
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
        CHECK(v.kind == VerdictKind::Check);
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
    // 6. a weapon pack: models fine, loose .png icons are planned
    {
        Disc::ModReport m = mod("Weapon pack");
        add(m, "models/ak47.dff", FS::Loaded, "gta3.img/ak47.dff");
        add(m, "models/ak47.txd", FS::Loaded, "gta3.img/ak47.txd");
        add(m, "data/weapon.dat", FS::Merged, "DATA/WEAPON.DAT", "merged into DATA/WEAPON.DAT (dat): 5 lines changed");
        for (int i = 0; i < 3; ++i)
            add(m, "hud/icon" + std::to_string(i) + ".png", FS::Planned, "", "loose texture (replaces a named texture of a dictionary): planned, not loaded yet");
        const Verdict v = judged("weapon pack", m);
        CHECK(v.kind == VerdictKind::Partly);
        CHECK(v.chip == "PARTLY: 3 LEFT OUT");
        CHECK(v.applied == 3 && v.leftOut == 3);
        CHECK(hasGroup(v, WhyGroup::LeftOut, "loose texture"));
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
        CHECK(lv.kind == VerdictKind::Check);

        Disc::ModReport other = mod("Another game");
        add(other, "models/x.dff", FS::Unmatched, "", "no file or archive entry of that name on the disc (a model id the PS2 game does not have?)");
        add(other, "models/y.dff", FS::Unmatched, "", "no file or archive entry of that name on the disc (a model id the PS2 game does not have?)");
        const Verdict ov = judged("other game", other);
        CHECK(ov.kind == VerdictKind::NotSupported);
        CHECK(hasGroup(ov, WhyGroup::NotSupported, "another game"));

        Disc::ModReport rar = mod("Archive inside");
        add(rar, "models.rar", FS::Unsupported, "", "an archive inside a mod: unpack it first");
        const Verdict rv = judged("archive", rar);
        CHECK(rv.kind == VerdictKind::NotSupported);

        // a CLEO mod whose scripts stopped on PC memory (the running game's words) and one model: partly
        Disc::ModReport gg = mod("Gravity Gun");
        add(gg, "cleo/gravity.cs", FS::Script, "", "CLEO script: runs through the CLEO layer (see cleo list)");
        add(gg, "models/gun.dff", FS::Loaded, "gta3.img/gun.dff");
        gg.wants.push_back("cleo_globals"), gg.allowed.push_back("cleo_globals");
        Extras ex;
        ex.cleoStopped.push_back("gravity.cs: reads PC executable address 0A8D");
        const Verdict gv = judgeMod(gg, ex);
        dump("gravity gun", gv);
        CHECK(gv.kind == VerdictKind::Partly);
        CHECK(hasGroup(gv, WhyGroup::NotSupported, "memory addresses"));
        CHECK(judgeMod(gg).kind == VerdictKind::Works); // without the game's words it is what the loader knows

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
        CHECK(judgeMod(page, pageEx).chip == "SETTINGS ONLY");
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

        // deterministic
        const Verdict a = judgeMod(misterix()), b = judgeMod(misterix());
        CHECK(a.chip == b.chip && a.headline == b.headline && a.why.size() == b.why.size() && a.kinds == b.kinds);
    }
    std::printf(g_fail ? "modmgr_verdict_check: %d FAILED\n" : "modmgr_verdict_check: all ok\n", g_fail);
    return g_fail ? 1 : 0;
}
