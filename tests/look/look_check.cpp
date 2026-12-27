// The Look choice (src/settings/look.cpp, look_registry.cpp on the real src/settings/settings.cpp): no game, no window.
//   look_check                     the rules and the launcher's sa.ini side
//   look_check registry NAME INI   one start of the game's side on the file INI (a process each: settings::load decides once)
// tools/look_check.py builds and runs all of them; exits non-zero on a failure.
#include "settings/look_registry.h"
#include "settings/profiles.h"
#include "settings/settings.h"
#include "test_files.h"
#include "util/settings_rows.h"

#include <cstdio>
#include <string>

using namespace settings;
using look::Values;

namespace
{
    int g_failed = 0;

    void check(bool ok, const std::string &what)
    {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        g_failed += ok ? 0 : 1;
    }

    // The tables as the docs state them (docs/SETTINGS.md "Look"), written out here on purpose: a change of look.cpp must fail
    const Values kPs2Table = {{"graphics.motion_blur", 1}, {"graphics.heat_haze", 1}, {"graphics.glow", 1}, {"graphics.film_grain", 1},
                              {"graphics.dither", 1}, {"display.aniso", 0}, {"display.msaa", 1}, {"graphics.lod_distance", 100}, {"graphics.view_distance", 100},
                              {"graphics.foliage_distance", 100}, {"graphics.light_distance", 100}, {"graphics.distant_lights", 0}};
    const Values kComputer = {{"graphics.motion_blur", 0}, {"graphics.heat_haze", 1}, {"graphics.glow", 1}, {"graphics.film_grain", 1},
                              {"graphics.dither", 2}, {"display.aniso", 8}, {"display.msaa", 1}, {"graphics.lod_distance", 125}, {"graphics.view_distance", 125},
                              {"graphics.foliage_distance", 100}, {"graphics.light_distance", 300}, {"graphics.distant_lights", 0}};

    Values with(Values v, const Values &changes)
    {
        for (const auto &[k, x] : changes)
            v[k] = x;
        return v;
    }
    const Values kOff = {{"graphics.motion_blur", 0}, {"graphics.heat_haze", 0}, {"graphics.glow", 0}, {"graphics.film_grain", 0}};

    // choose() on a pair of values, as the game and the launcher do
    struct Player
    {
        Values now, own;
        look::Machine m;
        look::Locked locked;
        look::Look look() const { return look::lookOf(now, m, locked); }
        void choose(look::Look to)
        {
            const look::Change c = look::changesFor(to, now, own, m, locked);
            own = look::parseOwn(look::ownText(c.own)); // through sa.ini's text
            now = with(now, c.set);
        }
    };

    void rulesCheck()
    {
        const look::Machine laptop{false, false}, desktop{false, true}, phone{true, false};
        check(look::lookTable().size() == kPs2Table.size(), "a look touches exactly the settings of its table");
        for (const auto &[k, v] : kPs2Table)
            check(look::partOfLook(k), "table: " + k);
        for (const char *k : {"display.aspect", "display.hud", "display.scale", "display.render_pct", "display.upscaler", "display.frame_cap", "display.vsync",
                              "game.traffic_density", "audio.volume"})
            check(!look::partOfLook(k), std::string("not part of a look: ") + k);

        Player p{kComputer, {}, laptop, {}};
        check(p.look() == look::kOwn, "the first-install defaults of a computer are My own");
        p.choose(look::kPs2);
        check(p.now == kPs2Table && p.look() == look::kPs2, "PS2 sets exactly its table");
        p.choose(look::kPcLike);
        check(p.now == with(with(kComputer, kOff), {{"display.aniso", 8}}) && p.look() == look::kPcLike,
              "PC-like sets exactly its table (no separate card: edge smoothing as the player has it)");
        p.choose(look::kOwn);
        check(p.now == kComputer && p.look() == look::kOwn, "My own comes back after both looks");

        p = {kComputer, {}, desktop, {}};
        p.choose(look::kPcLike);
        check(p.now.at("display.msaa") == 4, "PC-like: 4x edge smoothing with a separate graphics card");
        p.now["display.msaa"] = 8;
        check(p.look() == look::kPcLike, "8x is still PC-like");

        const Values phoneDefaults = with(kComputer, {{"display.aniso", 0}, {"graphics.lod_distance", 100}, {"graphics.view_distance", 100}});
        p = {phoneDefaults, {}, phone, {}};
        check(p.look() == look::kOwn, "the first-install defaults of a phone are My own");
        p.choose(look::kPcLike);
        check(p.now.at("display.aniso") == 2 && p.now.at("display.msaa") == 1 && p.now.at("graphics.lod_distance") == 125, "PC-like on a phone: anisotropic 2x, no edge smoothing");

        // raised values
        const Values raised = {{"graphics.lod_distance", 300}, {"graphics.view_distance", 200}, {"graphics.light_distance", 400},
                               {"display.aniso", 16}, {"graphics.foliage_distance", 150}, {"graphics.distant_lights", 1}};
        p = {with(kComputer, raised), {}, laptop, {}};
        p.choose(look::kPcLike);
        check(p.now == with(with(kComputer, raised), kOff), "PC-like lowers nothing the player raised, distant lights stay on");
        p.choose(look::kPs2);
        check(p.now == kPs2Table, "PS2 after it");
        p.choose(look::kPcLike);
        check(p.now == with(with(kComputer, raised), kOff), "PC-like again: the raised values are back");
        p.now["graphics.view_distance"] = 250; // raised further inside PC-like
        p.now["graphics.distant_lights"] = 0;
        check(p.look() == look::kPcLike, "a raised distance keeps PC-like");
        p.choose(look::kPs2);
        p.choose(look::kOwn);
        check(p.now == with(with(kComputer, raised), {{"graphics.view_distance", 250}, {"graphics.distant_lights", 0}}),
              "My own has what was changed while PC-like was on");

        // one row changed: My own, and that is what comes back
        for (const auto &[k, v] : kPs2Table)
        {
            Player q{kPs2Table, kComputer, laptop, {}};
            q.now[k] = v + (k == "display.aniso" ? 2 : 1);
            const Values changed = q.now;
            check(q.look() == look::kOwn, "PS2 with another " + k + " is My own");
            q.choose(look::kPcLike);
            q.choose(look::kOwn);
            check(q.now == changed, "... and comes back");
        }

        // a player whose values are the PS2 look's without ever choosing it
        p = {kPs2Table, {}, laptop, {}};
        check(p.look() == look::kPs2, "values that match a look show it");
        p.choose(look::kOwn);
        check(p.now == kComputer, "My own with nothing saved: the defaults");
        p = {kPs2Table, {}, laptop, {}};
        p.choose(look::kPcLike);
        p.choose(look::kOwn);
        check(p.now == kPs2Table, "... and after a try of PC-like: the player's PS2 values");

        // an environment lock: never changed, never saved, not judged
        p = {with(kComputer, {{"graphics.heat_haze", 0}}), {}, laptop, [](const std::string &k) { return k == "graphics.heat_haze"; }};
        const look::Change c = look::changesFor(look::kPs2, p.now, p.own, p.m, p.locked);
        check(!c.set.count("graphics.heat_haze") && !c.own.count("graphics.heat_haze"), "a locked setting is neither changed nor saved as the player's");
        p.choose(look::kPs2);
        check(p.now == with(kPs2Table, {{"graphics.heat_haze", 0}}) && p.look() == look::kPs2, "the look shows although a lock differs");

        check(look::parseOwn("display.aniso:4,evil.key:3,graphics.glow:x,graphics.heat_haze:,:,display.msaa:2") ==
                  (Values{{"display.aniso", 4}, {"display.msaa", 2}}), "look.own: unknown keys and broken parts are left out");

        const std::pair<const char *, bool> cards[] = {
            {"NVIDIA GeForce RTX 5090 Laptop GPU", true}, {"NVIDIA GeForce GTX 1060", true}, {"AMD Radeon RX 7800 XT", true}, {"AMD Radeon(TM) RX Vega 56", true},
            {"AMD Radeon RX 6800 (RADV NAVI21)", true}, {"AMD Radeon Pro 5500M", true}, {"Intel(R) Arc(TM) A770 Graphics", true}, {"Intel(R) Arc(TM) B580 Graphics", true},
            {"Intel(R) Arc(TM) Graphics", false}, {"Intel(R) Arc(TM) 140V GPU (16GB)", false}, {"AMD Radeon(TM) Graphics", false}, {"AMD Radeon 780M Graphics", false},
            {"AMD Custom GPU 0405 (RADV VANGOGH)", false}, {"Intel(R) UHD Graphics 630", false}, {"Apple M3 Max", false}, {"NVIDIA Tegra X1", false}, {"", false}};
        for (const auto &[name, want] : cards)
            check(look::separateCard(name) == want, std::string(want ? "separate card: " : "not a separate card: ") + (*name ? name : "(no name)"));
    }

    void iniCheck()
    {
        const std::string old = "# mine\ndefaults.version=1\niso=/x.iso\nunknown.key=7\ngame.ped_density=150\n";
        look::IniState st = look::fromIni(old, false);
        check(st.now.at("display.aniso") == 0 && st.now.at("graphics.lod_distance") == 100 && st.now.at("graphics.light_distance") == 300,
              "launcher: an old file's missing lines have the old defaults");
        check(look::fromIni("", false).now == kComputer && look::fromIni("", false).look == look::kDefaultLook, "launcher: a new install shows the default look");
        const std::string ps2 = look::writeIni(old, look::kPs2, false);
        check(ps2.rfind("# mine\ndefaults.version=1\niso=/x.iso\nunknown.key=7\ngame.ped_density=150\n", 0) == 0, "launcher: every other line stays");
        check(look::fromIni(ps2, false).now == kPs2Table && look::fromIni(ps2, false).look == look::kPs2, "launcher: PS2 written and read back");
        check(look::fromIni(look::writeIni(ps2, look::kOwn, false), false).now == st.now, "launcher: My own brings the old file's values back");
        check(look::writeIni("iso=/x.iso\n", look::kPs2, false).find("defaults.version=" + std::to_string(profiles::kDefaultsVersion)) != std::string::npos,
              "launcher: a new sa.ini gets the first-install mark");
        const std::string pc = look::writeIni("", look::kPcLike, true);
        check(look::fromIni(pc, false).now.at("display.msaa") == 4 && look::fromIni(pc, false).look == look::kPcLike, "launcher: PC-like for a separate card, read without knowing the card");
    }

    Values registryNow()
    {
        Values v;
        for (const look::Setting &s : look::lookTable())
            v[s.key] = value(s.key);
        return v;
    }

    int g_applied = 0;

    int registry(const std::string &name, const std::string &ini)
    {
        bool card = name == "card";
        look::registerRow([&card] { return card; });
        for (const look::Setting &s : look::lookTable())
            Rows{"Image", "Test"}.lookRow(s.key, s.key, "", {{"", 0}, {"", 1}, {"", 2}, {"", 4}, {"", 8}, {"", 16}, {"", 100}, {"", 125}, {"", 200}, {"", 300}, {"", 400}},
                                          [](int) { ++g_applied; });
        for (const char *k : {"display.aspect", "display.hud", "display.scale", "display.frame_cap"})
            Rows{"Display", "Test"}.choice(k, k, "", {{"", 0}, {"", 30}}, 0);
        load(ini);
        look::firstStart(false);
        const std::string before = sa_util::readFile(ini);
        applyAll();
        check(sa_util::readFile(ini) == before && g_applied == static_cast<int>(look::lookTable().size()), "a start changes no line and applies every setting once");
        const Values first = registryNow();
        const std::string row = look::kKey;
        if (name == "old") // a file from before the desktop defaults, nothing of the look in it
        {
            check(first == with(kComputer, {{"display.aniso", 0}, {"graphics.lod_distance", 100}, {"graphics.view_distance", 100}}) && value(row) == look::kOwn,
                  "an old sa.ini: the picture it had, shown as My own");
            check(look::fromIni(before, false).now == first, "the launcher reads the same values from it");
        }
        else if (name == "new")
        {
            check(first == kComputer && value(row) == look::kDefaultLook, "a new install: the defaults");
            check(set(row, look::kPs2) && registryNow() == kPs2Table && value(row) == look::kPs2, "the row sets PS2, live");
            check(set("graphics.glow", 0) && value(row) == look::kOwn, "one row changed: My own by itself");
            check(set("graphics.glow", 1) && value(row) == look::kPs2, "... and PS2 again when it is put back");
            check(set(row, look::kPcLike) && value(row) == look::kPcLike, "PC-like");
            check(set("display.scale", 30) && set("display.aspect", 30) && value(row) == look::kPcLike, "shape and resolution are not part of it");
            check(set(row, look::kOwn) && registryNow() == first && value("display.scale") == 30, "My own");
            set(row, look::kPcLike);
            check(!set(row, 7), "an unknown look is refused");
            const look::IniState st = look::fromIni(sa_util::readFile(ini), false);
            check(st.now == registryNow() && st.look == look::kPcLike && st.own == first, "the launcher reads the file the game wrote: same values, same look, same own values");
            check(sa_util::readFile(ini).find("graphics.look=") == std::string::npos, "the choice itself is no line in sa.ini");
        }
        else if (name == "again") // the file `new` left
        {
            check(value(row) == look::kPcLike, "the next start shows PC-like");
            check(set(row, look::kOwn) && registryNow() == kComputer, "... and still has the own values");
        }
        else if (name == "card")
        {
            set(row, look::kPcLike);
            check(value("display.msaa") == 4 && value(row) == look::kPcLike, "a separate card: 4x");
            card = false;
            check(value(row) == look::kPcLike, "judged for the card it was chosen for");
        }
        else if (name == "locked") // SA_HEAT_HAZE=0 in the environment (the runner sets it)
        {
            check(overridden("graphics.heat_haze") && set(row, look::kPs2) && value("graphics.heat_haze") == 0 && value(row) == look::kPs2,
                  "SA_HEAT_HAZE stays in force, the other settings change");
            check(sa_util::readFile(ini).find("graphics.heat_haze") == std::string::npos, "... and is not written");
            check(look::writeIni("", look::kPs2, false, look::envLocked()).find("\ngraphics.heat_haze=") == std::string::npos, "the launcher leaves it alone too");
        }
        else
            check(false, "unknown scenario " + name);
        return g_failed;
    }
}

int main(int argc, char **argv)
{
    if (argc == 4 && std::string(argv[1]) == "registry")
        return registry(argv[2], argv[3]) ? 1 : 0;
    rulesCheck();
    iniCheck();
    std::printf("look: %d failed\n", g_failed);
    return g_failed ? 1 : 0;
}
