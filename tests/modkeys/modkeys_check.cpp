// Plain C++ check of the Mod keys scan (src/game/sa_modkeys_scan.*, docs/MODS.md "Mod keys"): CLEO bytes, Lua text and ini
// text written here byte by byte (synthetic, no mod's files), the keys and the kinds the scan must report, and what it must
// not. No game, no SDL (platform::keyName is the game's: this check passes its own small name table).
#include "game/sa_modkeys_scan.h"
#include "platform/platform.h"

#include <algorithm>
#include <cstdio>
#include <string>

static int g_fail = 0;
#define CHECK(c)                                                                                  \
    do                                                                                            \
    {                                                                                             \
        if (!(c))                                                                                 \
        {                                                                                         \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);                                     \
            ++g_fail;                                                                             \
        }                                                                                         \
    } while (0)

using namespace gtasa::modkeys;

static int testKeyNames(const std::string &n)
{
    std::string l;
    for (char c : n)
        l += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (l == "f7") return platform::KEY_F7;
    if (l == "f12") return platform::KEY_F12;
    if (l == "k") return platform::KEY_K;
    if (l == "numpad4") return platform::KEY_KP_4;
    return 0;
}
static size_t hitCount(const std::vector<Hit> &v, How how, int key = -1, const std::string &text = "\x01")
{
    return static_cast<size_t>(std::count_if(v.begin(), v.end(), [&](const Hit &h) {
        return h.how == how && (key < 0 || h.key == key) && (text == "\x01" || h.text == text);
    }));
}
static std::string bytes(std::initializer_list<int> b)
{
    std::string s;
    for (int x : b)
        s += static_cast<char>(x);
    return s;
}

int main()
{
    // ---- CLEO ----
    std::string cs;
    cs += bytes({0x01, 0x00, 0x04, 0x00});             // WAIT 0
    cs += bytes({0xB0, 0x0A, 0x04, 0x76});             // 0AB0 key 0x76 (int8): F7
    cs += bytes({0xB0, 0x8A, 0x05, 0x7B, 0x00});       // 8AB0 (not) key 0x7B (int16): F12
    cs += bytes({0xB0, 0x0A, 0x01, 0x4B, 0, 0, 0});    // 0AB0 key 0x4B (int32): K
    cs += bytes({0xB0, 0x0A, 0x04, 0x76});             // F7 again: once
    cs += bytes({0xB0, 0x0A, 0x04, 0x07});             // 0x07 is no key here: nothing
    cs += bytes({0xB0, 0x0A, 0x03, 0x01, 0x00});       // a local variable: dynamic
    cs += bytes({0xB0, 0x0A, 0x02, 0x10, 0x00});       // a global variable: still one dynamic
    cs += bytes({0xE1, 0x00, 0x04, 0x03, 0x04, 0x05}); // 00E1 pad 3 button 5: the digit 5
    cs += bytes({0xE1, 0x00, 0x04, 0x00, 0x04, 0x05}); // pad 0: the game's pad, not a key
    cs += bytes({0xDC, 0x0A, 0x0E, 0x07}) + "HESOYAM"; // 0ADC with a text: a typed code
    cs += bytes({0xDC, 0x0A, 0x09}) + std::string("abc\0\0\0\0\0", 8); // 8-character text, upper-cased
    cs += bytes({0xDC, 0x0A, 0x0E, 0x03}) + "a b";     // a blank in it: not a code
    const std::vector<Hit> c = scanCleo(cs);
    CHECK(hitCount(c, How::ScriptKey) == 3);
    CHECK(hitCount(c, How::ScriptKey, platform::KEY_F7) == 1);
    CHECK(hitCount(c, How::ScriptKey, platform::KEY_F12) == 1);
    CHECK(hitCount(c, How::ScriptKey, platform::KEY_K) == 1);
    CHECK(hitCount(c, How::Dynamic) == 1);
    CHECK(hitCount(c, How::PadDigit) == 1 && hitCount(c, How::PadDigit, platform::KEY_FIVE) == 1);
    CHECK(hitCount(c, How::Cheat) == 2 && hitCount(c, How::Cheat, 0, "HESOYAM") == 1 && hitCount(c, How::Cheat, 0, "ABC") == 1);
    CHECK(scanCleo("").empty() && scanCleo(bytes({0xB0, 0x0A})).empty() && scanCleo(bytes({0xB0, 0x0A, 0x04})).empty()); // cut short
    CHECK(scanCleo(bytes({0xB0, 0x0A, 0x05, 0x76})).empty());                                                            // int16 past the end

    // ---- Lua ----
    const std::string lua = "keys.on(\"F7\", function() end)\n"
                            "if keys.down( 'k' ) then end\n"
                            "-- keys.on(\"F12\", f) a comment\n"
                            "mykeys.on(\"F12\", f)\n"
                            "events.on(\"key\", function(k) end)\n"
                            "keys.on(name, f)\n"
                            "keys.on(\"Wheel up\", f)\n";
    const std::vector<Hit> l = scanLua(lua, testKeyNames);
    CHECK(hitCount(l, How::LuaKey) == 3);
    CHECK(hitCount(l, How::LuaKey, platform::KEY_F7, "F7") == 1);
    CHECK(hitCount(l, How::LuaKey, platform::KEY_K, "k") == 1);
    CHECK(hitCount(l, How::LuaKey, 0, "Wheel up") == 1); // a name the table does not know: listed, no key
    CHECK(hitCount(l, How::LuaKey, platform::KEY_F12) == 0);
    CHECK(hitCount(l, How::LuaAny) == 1);

    // ---- ini ----
    CHECK(iniNameIsKey("ActivationKey") && iniNameIsKey("key_menu") && iniNameIsKey("HOTKEY"));
    CHECK(!iniNameIsKey("KeyboardLayout") && !iniNameIsKey("Monkey") && !iniNameIsKey("Speed"));
    uint32_t vk = 0;
    CHECK(iniValueKey("0x76", testKeyNames, &vk) == platform::KEY_F7 && vk == 0x76);
    CHECK(iniValueKey("75 ; the K key", testKeyNames, &vk) == platform::KEY_K && vk == 75);
    CHECK(iniValueKey("\"F12\"", testKeyNames) == platform::KEY_F12);
    CHECK(iniValueKey("VK_NUMPAD4", testKeyNames) == platform::KEY_KP_4);
    CHECK(iniValueKey("0x07", testKeyNames) == 0 && iniValueKey("300", testKeyNames) == 0 && iniValueKey("", testKeyNames) == 0 && iniValueKey("fast", testKeyNames) == 0);
    const std::string ini = "[Keys]\nActivationKey = 0x76\nMenuKey=75\n; HotKey = F12\nKeyboardLayout = 1\nSpeed = 0x76\nkey_toggle=F12\n";
    const std::vector<Hit> i = scanIni(ini, testKeyNames);
    CHECK(i.size() == 3);
    CHECK(hitCount(i, How::Ini, platform::KEY_F7, "ActivationKey") == 1 && hitCount(i, How::Ini, platform::KEY_K, "MenuKey") == 1 &&
          hitCount(i, How::Ini, platform::KEY_F12, "key_toggle") == 1);

    // mod.ini `keys =`: the mod claims its keys (exact), with or without a label; an unknown name keeps its text with no key
    {
        const std::vector<Hit> d = scanDeclared("[Mod]\nname = Garage\nKeys = F7:Open the garage menu, k , Hyper:Warp\n; keys = F9\n", testKeyNames);
        CHECK(d.size() == 3);
        CHECK(hitCount(d, How::Declared, platform::KEY_F7, "Open the garage menu") == 1);
        CHECK(hitCount(d, How::Declared, platform::KEY_K, "k") == 1);
        CHECK(hitCount(d, How::Declared, 0, "Warp") == 1);
        CHECK(scanDeclared("[Mod]\nname = Garage\n", testKeyNames).empty());
        CHECK(std::string(howName(How::Declared)) == "declared");
    }
    CHECK(std::string(howName(How::ScriptKey)) == "cleo" && std::string(howName(How::Ini)) == "ini" && std::string(howName(How::Setting)) == "setting");

    std::printf(g_fail ? "%d failed\n" : "all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
