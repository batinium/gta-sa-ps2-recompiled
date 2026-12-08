// [sa] Per-mod settings (F5 > Mods > a mod > Settings): a mod DECLARES its settings, the game builds the page, stores the values and tells
// the mod. Ours, in the spirit of SleekConfig (a PC plug-in that cannot run here): no code is needed to have a settings page.
//
// Declaration, any of (merged by key, later wins: mod.ini < settings.json < Lua `settings.register`):
//   mod.ini, a `[settings]` block, one `<key>.<field> = value` line per field (docs/MODS.md "Per-mod settings"):
//       [settings]
//       speed.label = Speed          speed.type = number      speed.min = 1   speed.max = 10   speed.step = 1   speed.default = 5
//       mode.type = choice           mode.options = Slow, Normal, Fast       mode.default = Normal
//       menu.type = key              menu.default = F7        glow.type = toggle   glow.default = on
//       glow.file = MyMod.ini        glow.ini_key = Visual:Glow     (an ini-driven mod: the value lives in the mod's OWN ini)
//   settings.json: {"settings": [{"key": "speed", "label": "Speed", "type": "number", "min": 1, "max": 10, "step": 1, "default": 5, "help": "..."}]}
//   Lua: settings.register{ {key = "speed", label = "Speed", type = "number", ...}, ... } (sa_lua.cpp, game.api 0.4).
// Types: toggle, number (min / max / step), choice (options), key (a keyboard key by name: "F7", "K", "Numpad 4"; "" = none).
// Values are stored as text in `<mod folder>/settings.ini` (never in sa.ini), except a setting with `file` + `ini_key` (the mod's own ini,
// `Section:Key`, or just `Key` for a line outside any section), which reads and writes that file in place and keeps the rest of it as it is.
//
// This header is plain std C++ (no game, no UI): the parsing, the clamping, the two ini writers. tests/modsettings,
// tools/modsettings_check.py. The registry the game uses (which mod has what, key claims, change events) is sa_modsettings_host.h.
#pragma once

#include <string>
#include <vector>

namespace gtasa::modsettings
{
    enum class Type { Toggle, Number, Choice, Key };
    const char *settingTypeName(Type t); // "toggle" "number" "choice" "key"

    struct Def
    {
        std::string key, label, help;
        Type type = Type::Toggle;
        std::string def;                // the default, normalized ("1" / "0", "5", "Normal", "F7")
        double min = 0.0, max = 100.0, step = 1.0; // number
        std::vector<std::string> options;          // choice
        std::string file, iniKey;       // the mod's own ini: file below the mod folder, "Section:Key" or "Key"
        bool fromLua = false;
        bool mapped() const { return !file.empty() && !iniKey.empty(); }
    };

    // A key name checked by the caller: the canonical spelling ("f7" -> "F7") or "" when it is not a key. null: any text is kept as it is.
    using KeyCanon = std::string (*)(const std::string &name);

    struct Parsed
    {
        std::vector<Def> defs;
        std::vector<std::string> problems; // "speed: unknown type 'slider'" ...: shown in the mod's page, never fatal
    };
    Parsed fromIniText(const std::string &modIni, KeyCanon canon = nullptr);
    Parsed fromJsonText(const std::string &json, KeyCanon canon = nullptr);
    // One definition from loose fields (what Lua passes); false + `why` when it cannot be used (no key, a bad type).
    bool makeDef(Def &d, const std::string &type, const std::string &def, const std::string &options, KeyCanon canon, std::string &why);
    // `later` over `base`: a key in both takes the later definition, new keys follow in order.
    void mergeDefs(std::vector<Def> &base, const std::vector<Def> &later);

    // A value as text the type allows: toggles "1" / "0" (also yes / no / true / false / on / off), numbers clamped to min..max and on the
    // step, a choice one of the options (any case), a key its canonical name. `ok` false: `raw` was not usable and the default came back.
    std::string normalize(const Def &d, const std::string &raw, KeyCanon canon, bool *ok = nullptr);
    std::string numberText(double v, double step); // "5", "0.25"
    // The next value in direction `dir` (+1 / -1): a toggle flips, a number moves a step (stops at min / max), a choice cycles.
    std::string stepped(const Def &d, const std::string &cur, int dir);
    std::string displayText(const Def &d, const std::string &value); // "on" / "off", "5", "Fast", "F7" / "none"

    // settings.ini: `key=value` lines; unknown lines and comments are kept when a value is written.
    std::string valueIn(const std::string &settingsIni, const std::string &key, bool *found = nullptr);
    std::string withValue(const std::string &settingsIni, const std::string &key, const std::string &value);

    // The mod's own ini ("Section:Key" or "Key"): one value out, or one value in with every other byte kept (line endings, comments, order).
    // A missing key is added at the end of its section (a missing section at the end of the file).
    bool splitIniKey(const std::string &iniKey, std::string &section, std::string &key);
    bool iniRead(const std::string &text, const std::string &iniKey, std::string &out);
    std::string iniWith(const std::string &text, const std::string &iniKey, const std::string &value);
    // a path below the mod folder: no "..", not absolute, no drive letter
    bool safeRelative(const std::string &rel);
}
