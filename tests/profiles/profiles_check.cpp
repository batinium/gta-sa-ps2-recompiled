// Desktop check of src/settings/profiles (migration, backups, profiles, export / import, unknown keys). No game, no SDL.
#include "settings/profiles.h"
#include "settings/settings.h"
#include "../test_files.h"
#include "util/file_io.h"
#include "util/str.h" // contains

#include <cstdio>
#include <fstream>
#include <sstream>
#include <tuple>

namespace fs = std::filesystem;
namespace P = settings::profiles;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

using sa_util::contains; // part occurs in the text (src/util/str.h)

static P::Roots fresh(const char *name)
{
    fs::path base = fs::temp_directory_path() / (std::string("sa_profiles_check_") + name);
    fs::remove_all(base);
    P::Roots r{base / "home", base / "home" / "data"};
    fs::create_directories(r.data);
    return r;
}

static void testFilter()
{
    CHECK(P::isPersonalKey("iso", "x.iso"));
    CHECK(P::isPersonalKey("mods_dir", "x"));
    CHECK(P::isPersonalKey("window.x", "5"));
    for (const char *k : {"net.code", "net.joincode", "net.address", "net.name"})
        CHECK(P::isPersonalKey(k, "ABCD2345"));
    CHECK(P::isPersonalKey("whatever", "/Users/someone/foo"));
    CHECK(P::isPersonalKey("whatever", "C:\\Users\\a"));
    CHECK(!P::isPersonalKey("display.aspect", "2"));
    CHECK(!P::isPersonalKey("controls.keymap", "1"));
    const std::string f = P::filterIni("# c\ndisplay.aspect=2\niso=/Users/me/sa.iso\nwindow.w=1280\ncontrols.jump=44\n");
    CHECK(f == "display.aspect=2\ncontrols.jump=44\n");
}

static void testMerge()
{
    const std::string cur = "# my notes\niso=/Users/me/sa.iso\ndisplay.aspect=1\nfuture.key=7\nold.setting=3\n";
    const std::string inc = "display.aspect=2\naudio.vol=5\niso=/evil/path.iso\n";
    const std::string m = P::mergeIni(cur, inc);
    CHECK(contains(m, "# my notes\n"));
    CHECK(contains(m, "iso=/Users/me/sa.iso\n"));
    CHECK(!contains(m, "evil"));
    CHECK(contains(m, "display.aspect=2\n"));
    CHECK(contains(m, "audio.vol=5\n"));
    CHECK(contains(m, "future.key=7\n"));
    CHECK(contains(m, "old.setting=3\n")); // unknown, no reset asked: kept
    const std::string m2 = P::mergeIni(cur, inc, [](const std::string &k) { return k == "old.setting"; });
    CHECK(!contains(m2, "old.setting"));   // known to the build and absent from the profile: default again
    CHECK(contains(m2, "future.key=7\n")); // unknown to the build: kept
}

static void testSetKeys()
{
    // the launcher's own file: its keys change, a path of its own stays writable, every other line is kept
    const std::string t = P::setKeys("# mine\ntheme=dark\nmystery=42\napk=/old.apk\ntheme=light\n", {{"theme", "light"}, {"apk", "/new.apk"}, {"check_updates", "0"}});
    CHECK(contains(t, "# mine\n") && contains(t, "mystery=42\n") && contains(t, "apk=/new.apk\n") && contains(t, "check_updates=0\n"));
    CHECK(contains(t, "theme=light\n") && !contains(t, "theme=dark") && !contains(t, "/old.apk"));
    size_t n = 0, pos = 0;
    while ((pos = t.find("theme=", pos)) != std::string::npos) ++n, ++pos;
    CHECK(n == 1); // a repeated key is written once
}

static void testSetupDefaultsFile()
{
    const std::string marked = "defaults.version=6\niso.vcs=/disc.iso\ngame.language=2\ndisplay.renderer=1\ndisplay.upscaler=10\n";
    const auto files = {
        std::make_tuple(std::string{}, true, true, -1),
        std::make_tuple(std::string{"# setup\niso=/disc.iso\n"}, true, true, -1),
        std::make_tuple(marked, true, false, -1),
        std::make_tuple(std::string{"defaults.version=6\niso.lcs=/disc.iso\n"}, true, false, -1),
        std::make_tuple(std::string{"iso.vcs=/disc.iso\n"}, false, false, 0),
        std::make_tuple(std::string{"display.renderer=1\n"}, false, false, 0),
        std::make_tuple(std::string{"defaults.version=6\niso.=/disc.iso\n"}, false, false, 6),
        std::make_tuple(std::string{"defaults.version=2\niso=/disc.iso\n"}, false, false, 2),
        std::make_tuple(marked + "defaults.first_pick=computer\n", false, false, 6),
        std::make_tuple(marked + "defaults.stories=1\n", false, false, 6),
        std::make_tuple(marked + "look.card=0\n", false, false, 6),
        std::make_tuple(marked + "controls.pad_layout=0\ncontrols.jump=44\n", false, false, 6),
        std::make_tuple(marked + "custom.future_setting=0\n", false, false, 6),
        std::make_tuple(marked + "controls.jump=44\ndefaults.version=7\n", false, false, -1),
    };
    for (const auto &[ini, fresh, mark, legacy] : files)
    {
        const auto file = P::classifyDefaults(P::parseIni(ini));
        CHECK(file.firstInstall() == fresh);
        CHECK(P::needsDefaultsMark(ini) == mark);
        CHECK(file.legacyVersion() == legacy);
    }
}

static void testMigration()
{
    std::vector<P::Step> steps;
    P::Step s1;
    s1.from = 1;
    s1.renames = {{"display.scale", "display.aspect"}, {"a.old", "a.new"}};
    s1.removes = {"gone.key"};
    steps.push_back(P::Step{0, {}, {}});
    steps.push_back(s1);
    P::Roots r = fresh("migrate");
    sa_test::writeFile(r.settings / "sa.ini", "# hi\niso=/x.iso\ndisplay.scale=3\na.old=1\na.new=9\ngone.key=5\nunknown.future=42\n");
    sa_test::writeFile(r.data / "touch_controls.json", "{\"v\":1}");
    // first start of a build that has versioned settings: adopted at schema 1 (steps from 0 do nothing)
    P::Report a = P::startup(r, "0.1.0", steps, 1);
    CHECK(a.firstRun && !a.migrated);
    CHECK(!a.backup.empty() && fs::exists(a.backup / "sa.ini"));
    CHECK(sa_util::readFile(r.settings / "sa.ini").find("display.scale=3") != std::string::npos);
    // same version again: nothing happens, no new backup
    const size_t nb = P::listBackups(r).size();
    P::Report b = P::startup(r, "0.1.0", steps, 1);
    CHECK(!b.firstRun && !b.updated && !b.migrated && b.backup.empty());
    CHECK(P::listBackups(r).size() == nb);
    // update to schema 2: backup, rename, remove-as-comment, unknown kept, pre-existing new key wins
    P::Report c = P::startup(r, "0.2.0", steps, 2);
    CHECK(c.updated && c.migrated && !c.backup.empty());
    const std::string t = sa_util::readFile(r.settings / "sa.ini");
    CHECK(contains(t, "display.aspect=3\n"));
    CHECK(!contains(t, "\ndisplay.scale"));
    CHECK(contains(t, "a.new=9\n"));
    CHECK(contains(t, "# kept from before schema 2 (a.new is set): a.old=1"));
    CHECK(contains(t, "# removed in schema 2: gone.key=5"));
    CHECK(contains(t, "unknown.future=42\n"));
    CHECK(contains(t, "# hi\n"));
    CHECK(contains(t, "iso=/x.iso\n"));
    CHECK(sa_util::readFile(c.backup / "sa.ini").find("gone.key=5\n") != std::string::npos); // the backup is the old file
    CHECK(sa_util::readFile(r.data / "touch_controls.json") == "{\"v\":1}");
    // downgrade: a build that knows schema 1 meets schema 2 settings: nothing touched
    const std::string before = sa_util::readFile(r.settings / "sa.ini");
    P::Report d = P::startup(r, "0.1.0", steps, 1);
    CHECK(d.downgrade && !d.migrated);
    CHECK(sa_util::readFile(r.settings / "sa.ini") == before);
    P::Report d2 = P::startup(r, "0.1.0", steps, 1); // and a second start does not back up again
    CHECK(d2.downgrade && d2.backup.empty());
    // a failed state is never "reset": a garbage meta file is treated as none, sa.ini stays
    sa_test::writeFile(r.settings / "settings-meta.json", "not json {");
    P::Report e = P::startup(r, "0.3.0", steps, 2);
    CHECK(e.firstRun);
    CHECK(sa_util::readFile(r.settings / "sa.ini") == before);
}

static void testUpdateSameSchema()
{
    P::Roots r = fresh("update");
    sa_test::writeFile(r.settings / "sa.ini", "display.aspect=2\n");
    P::startup(r, "1.0.0");
    P::Report u = P::startup(r, "1.1.0");
    CHECK(u.updated && !u.migrated && !u.backup.empty());
    CHECK(sa_util::readFile(r.settings / "sa.ini") == "display.aspect=2\n");
}

static void testSharedFiles()
{
    // a launcher at 0.2.0 and a game still at 0.1.0 take turns: one backup (the update), none after
    P::Roots r = fresh("shared");
    sa_test::writeFile(r.settings / "sa.ini", "a=1\n");
    P::startup(r, "0.1.0");
    P::Report l = P::startup(r, "0.2.0");
    CHECK(l.updated && !l.backup.empty());
    const size_t n = P::listBackups(r).size();
    for (int i = 0; i < 4; ++i)
    {
        CHECK(P::startup(r, "0.1.0").backup.empty());
        CHECK(P::startup(r, "0.2.0").backup.empty());
    }
    CHECK(P::listBackups(r).size() == n);
    CHECK(P::startup(r, "0.10.0").updated); // numeric, not text, order
}

static void testBackupsPrune()
{
    P::Roots r = fresh("prune");
    sa_test::writeFile(r.settings / "sa.ini", "a=1\n");
    for (int i = 0; i < 15; ++i)
        P::makeBackup(r, "t" + std::to_string(i), 10);
    CHECK((int)P::listBackups(r).size() == 10);
    sa_test::writeFile(r.settings / "sa.ini", "a=2\n");
    const std::string name = P::listBackups(r).front();
    std::string err;
    CHECK(P::restoreBackup(r, name, err));
    CHECK(sa_util::readFile(r.settings / "sa.ini") == "a=1\n");
    CHECK(!P::restoreBackup(r, "../x", err));
}

static void testProfiles()
{
    P::Roots r = fresh("profiles");
    sa_test::writeFile(r.settings / "sa.ini", "display.aspect=2\ncontrols.jump=44\niso=/Users/me/sa.iso\nmods_dir=/Users/me/mods\nwindow.x=10\nunknown.k=1\n");
    sa_test::writeFile(r.settings / "trainer.ini", "god=1\n");
    sa_test::writeFile(r.data / "touch_controls.json", "{\"layout\":\"Compact\"}");
    std::string err;
    CHECK(!P::save(r, "!!!", "0.1.0", err));
    CHECK(P::save(r, "My Pad", "0.1.0", err));
    auto l = P::list(r);
    CHECK(l.size() == 1 && l[0].name == "My Pad" && l[0].slug == "my-pad" && l[0].active);
    const std::string stored = sa_util::readFile(r.settings / "profiles" / "my-pad.json");
    CHECK(!contains(stored, "Users"));
    CHECK(!contains(stored, "window.x"));
    CHECK(contains(stored, "display.aspect=2"));
    CHECK(contains(stored, "controls.jump=44"));
    CHECK(contains(stored, "Compact"));
    // change settings, load the profile back
    sa_test::writeFile(r.settings / "sa.ini", "display.aspect=1\ncontrols.jump=10\niso=/Users/me/sa.iso\nextra.known=5\nunknown.k=1\n");
    sa_test::writeFile(r.data / "touch_controls.json", "{\"layout\":\"Large\"}");
    CHECK(P::load(r, "my pad", err, [](const std::string &k) { return k == "extra.known"; }));
    const std::string t = sa_util::readFile(r.settings / "sa.ini");
    CHECK(contains(t, "display.aspect=2\n") && contains(t, "controls.jump=44\n"));
    CHECK(contains(t, "iso=/Users/me/sa.iso\n")); // the player's own disc stays
    CHECK(!contains(t, "extra.known"));            // default again
    CHECK(contains(t, "unknown.k=1\n"));
    CHECK(sa_util::readFile(r.data / "touch_controls.json") == "{\"layout\":\"Compact\"}");
    CHECK(P::listBackups(r).size() >= 1);      // a backup before the load
    // default, rename, delete
    CHECK(P::setDefault(r, "My Pad", err) && P::defaultName(r) == "My Pad");
    CHECK(P::rename(r, "My Pad", "Gamepad", err));
    CHECK(P::defaultName(r) == "Gamepad" && P::activeName(r) == "Gamepad");
    CHECK(!P::rename(r, "nope", "x", err));
    CHECK(P::save(r, "Second", "0.1.0", err));
    CHECK(!P::rename(r, "Second", "gamepad", err)); // taken
    CHECK(P::remove(r, "Second", err));
    CHECK(!P::remove(r, "Second", err));
    CHECK(P::list(r).size() == 1);
    CHECK(contains(P::summary(r), "default: Gamepad"));
}

static void testExportImport()
{
    P::Roots a = fresh("export_a"), b = fresh("export_b");
    sa_test::writeFile(a.settings / "sa.ini", "display.aspect=3\ncontrols.fire=5\ntrainer.drive_in=0\niso=/Users/me/x.iso\n");
    sa_test::writeFile(a.data / "touch_controls.json", "{\"hand\":\"left\",\"n\":[1,2,3]}");
    std::string err, used;
    CHECK(P::save(a, "Travel", "0.1.0", err));
    const fs::path file = a.settings / "out" / "travel.json";
    CHECK(P::exportTo(a, "Travel", file, err));
    const std::string text = sa_util::readFile(file);
    CHECK(!contains(text, "Users") && !contains(text, "iso"));
    CHECK(P::importFrom(b, file, used, err) && used == "Travel");
    CHECK(P::importFrom(b, file, used, err) && used == "Travel 2"); // a taken name gets a number
    // round trip: loading the import on b gives a's settings
    sa_test::writeFile(b.settings / "sa.ini", "iso=/b/own.iso\nzzz=1\n");
    CHECK(P::load(b, "Travel", err));
    const std::string t = sa_util::readFile(b.settings / "sa.ini");
    CHECK(contains(t, "display.aspect=3\n") && contains(t, "controls.fire=5\n") && contains(t, "trainer.drive_in=0\n"));
    CHECK(contains(t, "iso=/b/own.iso\n") && contains(t, "zzz=1\n"));
    CHECK(sa_util::readFile(b.data / "touch_controls.json") == "{\"hand\":\"left\",\"n\":[1,2,3]}");
    // bad files
    sa_test::writeFile(a.settings / "bad.json", "{not json");
    CHECK(!P::importFrom(b, a.settings / "bad.json", used, err));
    sa_test::writeFile(a.settings / "other.json", "{\"format\":\"something-else\",\"files\":{}}");
    CHECK(!P::importFrom(b, a.settings / "other.json", used, err));
    sa_test::writeFile(a.settings / "newer.json", "{\"format\":\"sa-recomp-profile\",\"version\":99,\"name\":\"x\",\"files\":{\"sa.ini\":\"a=1\"}}");
    CHECK(!P::importFrom(b, a.settings / "newer.json", used, err) && contains(err, "newer"));
    // a hand-made file carrying a path: dropped on import
    sa_test::writeFile(a.settings / "dirty.json", "{\"format\":\"sa-recomp-profile\",\"version\":1,\"name\":\"Dirty\",\"files\":{\"sa.ini\":\"iso=/Users/x/a.iso\\ndisplay.aspect=1\\n\",\"evil.sh\":\"rm -rf\"}}");
    CHECK(P::importFrom(b, a.settings / "dirty.json", used, err));
    CHECK(!contains(sa_util::readFile(b.settings / "profiles" / "dirty.json"), "Users"));
    CHECK(!contains(sa_util::readFile(b.settings / "profiles" / "dirty.json"), "evil.sh"));
}

static void testDefaultOnReinstall()
{
    P::Roots r = fresh("reinstall");
    sa_test::writeFile(r.settings / "sa.ini", "display.aspect=3\n");
    std::string err;
    P::startup(r, "0.1.0");
    CHECK(P::save(r, "Mine", "0.1.0", err));
    CHECK(P::setDefault(r, "Mine", err));
    // a reinstall that kept the profiles but lost sa.ini and the meta file
    fs::remove(r.settings / "sa.ini");
    fs::remove(r.settings / "settings-meta.json");
    P::Report rep = P::startup(r, "0.2.0");
    CHECK(rep.firstRun && rep.appliedDefault);
    CHECK(contains(sa_util::readFile(r.settings / "sa.ini"), "display.aspect=3\n"));
    // the same, where the new install's launcher already wrote the disc's path: it stays, the profile fills the rest
    fs::remove(r.settings / "sa.ini");
    fs::remove(r.settings / "settings-meta.json");
    sa_test::writeFile(r.settings / "sa.ini", "iso=/Users/me/sa.iso\n");
    P::Report rep2 = P::startup(r, "0.3.0");
    CHECK(rep2.appliedDefault);
    const std::string t2 = sa_util::readFile(r.settings / "sa.ini");
    CHECK(contains(t2, "iso=/Users/me/sa.iso\n") && contains(t2, "display.aspect=3\n"));
    // but a sa.ini with real settings is never replaced by the default
    fs::remove(r.settings / "settings-meta.json");
    sa_test::writeFile(r.settings / "sa.ini", "display.aspect=1\n");
    CHECK(!P::startup(r, "0.3.0").appliedDefault);
    CHECK(sa_util::readFile(r.settings / "sa.ini") == "display.aspect=1\n");
}

// the registry side: reload() after a profile was loaded, transient rows, unknown keys of sa.ini surviving a save
static void testRegistryReload()
{
    P::Roots r = fresh("registry");
    sa_test::writeFile(r.settings / "sa.ini", "# keep me\ndefaults.version=6\nfuture.key=9\ndisplay.aspect=2\naudio.vol=7\nfps.old_name=0\n");
    int liveCalls = 0, lastAspect = -1;
    settings::Spec a;
    a.key = "display.aspect", a.page = "Display", a.type = settings::Type::Integer, a.min = 0, a.max = 5, a.defaultValue = 1;
    a.onChange = [&](int v) { ++liveCalls, lastAspect = v; };
    settings::add(a);
    settings::Spec v;
    v.key = "audio.vol", v.page = "Sound", v.type = settings::Type::Integer, v.min = 0, v.max = 10, v.defaultValue = 5;
    settings::add(v);
    settings::Spec t;
    t.key = "profiles.selected", t.page = "Profiles", t.type = settings::Type::Choice, t.choices = {{"(none)", 0}}, t.transient = true;
    settings::add(t);
    settings::Spec renamed;
    renamed.key = "fps.new_name", renamed.page = "Display", renamed.type = settings::Type::Toggle, renamed.defaultValue = 1, renamed.alias = "fps.old_name";
    settings::add(renamed);
    settings::Spec pad;
    pad.key = "controls.pad_layout", pad.page = "Controls", pad.type = settings::Type::Choice;
    pad.choices = {{"Classic", 0}, {"Modern", 1}}, pad.defaultValue = 1, pad.legacyDefault = 0, pad.changedIn = 7;
    settings::add(pad);
    settings::load(r.settings / "sa.ini");
    CHECK(settings::value("controls.pad_layout") == 0); // an older file omitted the old default
    CHECK(settings::set("controls.pad_layout", 1));
    CHECK(settings::set("controls.pad_layout", 0));
    CHECK(contains(sa_util::readFile(r.settings / "sa.ini"), "controls.pad_layout=0")); // explicit Classic survives the new default
    CHECK(settings::value("fps.new_name") == 0); // read under its older key
    CHECK(settings::set("fps.new_name", 1)); // the default, which needs no line: the old line must not decide the next start
    CHECK(!contains(sa_util::readFile(r.settings / "sa.ini"), "fps.old_name"));
    CHECK(settings::value("display.aspect") == 2 && settings::value("audio.vol") == 7);
    settings::setChoices("profiles.selected", {{"(none)", 0}, {"A", 1}});
    CHECK(settings::set("profiles.selected", 1));
    CHECK(settings::set("audio.vol", 3)); // a save: unknown keys, comments and the transient row's absence
    std::string ini = sa_util::readFile(r.settings / "sa.ini");
    CHECK(contains(ini, "# keep me\n") && contains(ini, "future.key=9\n") && contains(ini, "audio.vol=3\n"));
    CHECK(!contains(ini, "profiles.selected"));
    // a profile: audio.vol is absent from it (default), the aspect differs
    std::string err;
    sa_test::writeFile(r.settings / "profile_src.ini", "display.aspect=4\n");
    CHECK(P::save(r, "tmp", "0.1.0", err));
    sa_test::writeFile(r.settings / "sa.ini", "# keep me\nfuture.key=9\ndisplay.aspect=2\naudio.vol=3\n");
    P::Roots only{r.settings, r.data};
    // build a profile by hand: aspect 4, vol absent
    sa_test::writeFile(r.settings / "hand.json", "{\"format\":\"sa-recomp-profile\",\"version\":1,\"name\":\"Hand\",\"files\":{\"sa.ini\":\"display.aspect=4\\n\"}}");
    std::string used;
    CHECK(P::importFrom(only, r.settings / "hand.json", used, err));
    auto known = [](const std::string &k) { return k == "display.aspect" || k == "audio.vol"; };
    CHECK(P::load(only, "Hand", err, known));
    liveCalls = 0;
    settings::reload();
    CHECK(settings::value("display.aspect") == 4 && settings::value("audio.vol") == 5); // vol back to its default
    CHECK(liveCalls == 1 && lastAspect == 4);                                          // only what changed is applied
    CHECK(settings::value("profiles.selected") == 1);                                 // the menu's own row is kept
    ini = sa_util::readFile(r.settings / "sa.ini");
    CHECK(contains(ini, "future.key=9\n") && contains(ini, "# keep me\n") && !contains(ini, "audio.vol"));
}

int main()
{
    testRegistryReload();
    testSetupDefaultsFile();
    testFilter();
    testMerge();
    testSetKeys();
    testMigration();
    testUpdateSameSchema();
    testSharedFiles();
    testBackupsPrune();
    testProfiles();
    testExportImport();
    testDefaultOnReinstall();
    if (g_fail)
    {
        std::printf("profiles_check: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("profiles_check: all passed\n");
    return 0;
}
