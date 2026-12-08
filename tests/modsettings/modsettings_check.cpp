// Checks the per-mod settings model (src/game/sa_modsettings.cpp): the mod.ini [settings] block and settings.json declarations, the
// clamping of each type, settings.ini text, and the in-place read / write of a mod's own ini (line endings, comments, other keys kept).
#include "game/sa_modsettings.h"

#include <cstdio>

using namespace gtasa::modsettings;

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

static std::string testCanon(const std::string &n) // F1..F12, K, Numpad 4
{
    std::string u;
    for (char c : n)
        u += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (u == "F7" || u == "F9" || u == "K" || u == "NUMPAD 4")
        return u == "NUMPAD 4" ? "Numpad 4" : u;
    return "";
}
static const Def *findDef(const Parsed &p, const std::string &key)
{
    for (const Def &d : p.defs)
        if (d.key == key)
            return &d;
    return nullptr;
}

int main()
{
    // ---- mod.ini [settings] ----
    const std::string ini =
        "name=Speed Mod\nauthor=me\n\n[settings]\n; comment\nspeed.label = Speed\nspeed.type = number\nspeed.min = 1\nspeed.max = 10\nspeed.step = 1\nspeed.default = 5\n"
        "speed.help = How fast it goes\nmode.type = choice\nmode.options = Slow, Normal, Fast\nmode.default = fast\nmenu.type = key\nmenu.default = f7\n"
        "glow.type = toggle\nglow.default = on\nglow.file = MyMod.ini\nglow.ini_key = Visual:Glow\nbad.type = slider2\nvol.type = number\nvol.min = 0\nvol.max = 1\nvol.step = 0.25\n"
        "vol.default = 0.6\n[other]\nspeed.type = toggle\n";
    const Parsed p = fromIniText(ini, testCanon);
    CHECK(p.defs.size() == 5);                  // speed, mode, menu, glow, vol; "bad" has an unknown type
    CHECK(!p.problems.empty());
    const Def *speed = findDef(p, "speed"), *mode = findDef(p, "mode"), *menu = findDef(p, "menu"), *glow = findDef(p, "glow"), *vol = findDef(p, "vol");
    CHECK(speed && speed->type == Type::Number && speed->min == 1 && speed->max == 10 && speed->def == "5" && speed->label == "Speed" && speed->help == "How fast it goes");
    CHECK(mode && mode->type == Type::Choice && mode->options.size() == 3 && mode->def == "Fast"); // any case in, the option's own spelling out
    CHECK(menu && menu->type == Type::Key && menu->def == "F7");
    CHECK(glow && glow->type == Type::Toggle && glow->def == "1" && glow->mapped() && glow->file == "MyMod.ini" && glow->iniKey == "Visual:Glow");
    CHECK(vol && vol->step == 0.25 && vol->def == "0.5"); // 0.6 snaps to the 0.25 grid
    CHECK(glow->label == "glow");                            // no label: the key
    CHECK(fromIniText("name=x\n").defs.empty());

    // ---- settings.json ----
    const Parsed j = fromJsonText("{\"settings\":[{\"key\":\"fov\",\"label\":\"FOV\",\"type\":\"number\",\"min\":60,\"max\":120,\"step\":5,\"default\":90,\"help\":\"h\"},"
                                  "{\"key\":\"hud\",\"type\":\"toggle\",\"default\":true},{\"key\":\"quality\",\"type\":\"choice\",\"options\":[\"low\",\"high\"],\"default\":\"high\"},"
                                  "{\"key\":\"open\",\"type\":\"key\",\"default\":\"K\"},{\"type\":\"toggle\"},{\"key\":\"x\",\"type\":\"nope\"}]}", testCanon);
    CHECK(j.defs.size() == 4 && j.problems.size() == 2);
    CHECK(findDef(j, "fov") && findDef(j, "fov")->def == "90" && findDef(j, "hud")->def == "1" && findDef(j, "quality")->def == "high" && findDef(j, "open")->def == "K");
    CHECK(fromJsonText("[{\"key\":\"a\",\"type\":\"toggle\"}]").defs.size() == 1); // a bare array works too
    CHECK(fromJsonText("{ not json").defs.empty() && !fromJsonText("{ not json").problems.empty());

    // ---- merge: later wins, new keys follow ----
    {
        std::vector<Def> base = p.defs;
        mergeDefs(base, j.defs);
        CHECK(base.size() == 9);
        Parsed lua;
        Def d;
        d.key = "SPEED";
        std::string why;
        CHECK(makeDef(d, "number", "3", "", nullptr, why));
        d.fromLua = true;
        lua.defs.push_back(d);
        mergeDefs(base, lua.defs);
        CHECK(base.size() == 9 && base[0].fromLua && base[0].key == "SPEED");
        Def bad;
        bad.key = "has space";
        CHECK(!makeDef(bad, "toggle", "", "", nullptr, why) && !why.empty());
        Def bad2;
        bad2.key = "ok";
        CHECK(!makeDef(bad2, "knob", "", "", nullptr, why));
    }

    // ---- normalize ----
    CHECK(normalize(*speed, "99", testCanon) == "10" && normalize(*speed, "-4", testCanon) == "1" && normalize(*speed, "6.4", testCanon) == "6" && normalize(*speed, "abc", testCanon) == "5");
    bool ok = true;
    normalize(*speed, "abc", testCanon, &ok);
    CHECK(!ok);
    CHECK(normalize(*vol, "0.3", testCanon) == "0.25" && normalize(*vol, "2", testCanon) == "1");
    CHECK(normalize(*glow, "Yes", testCanon) == "1" && normalize(*glow, "off", testCanon) == "0" && normalize(*glow, "maybe", testCanon) == "1"); // bad: the default
    CHECK(normalize(*mode, "SLOW", testCanon) == "Slow" && normalize(*mode, "turbo", testCanon) == "Fast");
    CHECK(normalize(*menu, "k", testCanon) == "K" && normalize(*menu, "none", testCanon).empty() && normalize(*menu, "", testCanon).empty() && normalize(*menu, "zz", testCanon) == "F7");
    CHECK(normalize(*menu, "zz", nullptr) == "zz");

    // ---- stepped / display ----
    CHECK(stepped(*glow, "1", 1) == "0" && stepped(*glow, "0", -1) == "1");
    CHECK(stepped(*speed, "5", 1) == "6" && stepped(*speed, "10", 1) == "10" && stepped(*speed, "1", -1) == "1");
    CHECK(stepped(*vol, "0.5", 1) == "0.75");
    CHECK(stepped(*mode, "Fast", 1) == "Slow" && stepped(*mode, "Slow", -1) == "Fast" && stepped(*mode, "Normal", 1) == "Fast");
    CHECK(displayText(*glow, "1") == "on" && displayText(*menu, "") == "none" && displayText(*menu, "F7") == "F7" && displayText(*speed, "7") == "7");

    // ---- settings.ini ----
    {
        std::string t = withValue("", "speed", "7");
        CHECK(valueIn(t, "speed") == "7" && t.find("written by the game") != std::string::npos);
        t = withValue(t, "glow", "0");
        t = withValue(t, "speed", "8");
        CHECK(valueIn(t, "speed") == "8" && valueIn(t, "glow") == "0");
        bool found = true;
        valueIn(t, "nope", &found);
        CHECK(!found);
        t += "future=keep me\n";
        t = withValue(t, "speed", "9");
        CHECK(t.find("future=keep me") != std::string::npos && valueIn(t, "future") == "keep me");
    }

    // ---- the mod's own ini, in place ----
    {
        const std::string src = "; MyMod\r\n[General]\r\nSpeed = 3\r\n\r\n[Visual]\r\n; the glow\r\nGlow = 1\r\nBlur=0\r\n\r\n[Keys]\r\nMenu=F9\r\n";
        std::string v;
        CHECK(iniRead(src, "Visual:Glow", v) && v == "1");
        CHECK(iniRead(src, "visual:blur", v) && v == "0");
        CHECK(!iniRead(src, "Visual:Nope", v) && !iniRead(src, "General:Glow", v));
        const std::string a = iniWith(src, "Visual:Glow", "0");
        CHECK(a == "; MyMod\r\n[General]\r\nSpeed = 3\r\n\r\n[Visual]\r\n; the glow\r\nGlow = 0\r\nBlur=0\r\n\r\n[Keys]\r\nMenu=F9\r\n"); // one value changed, nothing else
        const std::string b = iniWith(src, "Visual:Haze", "2");
        CHECK(b.find("Blur=0\r\nHaze=2\r\n\r\n[Keys]") != std::string::npos);             // added at the end of its section, same line ends
        const std::string c = iniWith(src, "Audio:Volume", "4");
        CHECK(c.size() > src.size() && c.substr(0, src.size()) == src && c.find("[Audio]\r\nVolume=4\r\n") != std::string::npos);
        const std::string d = iniWith("Debug=1\n[A]\nx=1\n", "Level", "5");
        CHECK(d == "Debug=1\nLevel=5\n[A]\nx=1\n"); // a key outside any section stays above the first section
        CHECK(iniRead("Debug=1\n[A]\nx=1\n", "Debug", v) && v == "1");
        CHECK(iniWith("", "S:K", "1") == "[S]\nK=1\n");
        std::string section, key;
        CHECK(splitIniKey("Visual:Glow", section, key) && section == "Visual" && key == "Glow");
        CHECK(splitIniKey("Glow", section, key) && section.empty() && key == "Glow");
        CHECK(!splitIniKey("Visual:", section, key));
    }
    CHECK(safeRelative("MyMod.ini") && safeRelative("cfg/my.ini") && !safeRelative("../x.ini") && !safeRelative("a/../../x") && !safeRelative("/etc/x") && !safeRelative("C:\\x") && !safeRelative(""));

    std::printf(g_fail ? "modsettings_check: %d FAILED\n" : "modsettings_check: all ok\n", g_fail);
    return g_fail ? 1 : 0;
}
