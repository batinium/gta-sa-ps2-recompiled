// [sa] The game's side of per-mod settings (model: sa_modsettings.h): which mod declares what, the current values (settings.ini in the mod's
// folder, or the mod's own ini for a mapped setting), changes, and the key claims. Used by the Mods tab's Settings page (main thread) and the
// Lua API `settings` (game thread): one mutex inside. Never touches sa.ini.
#pragma once

#include "game/sa_modsettings.h"

#include <filesystem>
#include <string>
#include <vector>

namespace gtasa::modsettings::host
{
    struct Item
    {
        Def def;
        std::string value; // normalized text
    };
    struct ModSettings
    {
        std::vector<Item> items;
        std::vector<std::string> problems; // what the declarations got wrong (shown in the page)
    };

    // The mod's settings, declared in its mod.ini / settings.json and by its Lua script; files are re-read when they change (checked twice a
    // second at most). `dir`: the mod's folder. An empty list: the mod has none.
    ModSettings of(const std::string &mod, const std::filesystem::path &dir);
    bool hasSettings(const std::string &mod, const std::filesystem::path &dir);

    // The value text of one setting ("" when the mod has no such key). Lua uses this and the typed forms below.
    std::string valueOf(const std::string &mod, const std::string &key);
    bool def(const std::string &mod, const std::string &key, Def &out);
    // Changes a value: normalized to its type, stored in settings.ini (or the mod's ini), the change queued for the mod's script, key claims
    // republished. false + `why` for an unknown key or an unwritable file. `raw` unchanged: nothing is written and no event is queued.
    bool setValue(const std::string &mod, const std::string &key, const std::string &raw, std::string &why);
    // The next / previous value for a stepper row (a key cycles through keyChoices()).
    bool stepSetting(const std::string &mod, const std::string &key, int dir, std::string &why);
    void resetAll(const std::string &mod);

    // Lua: `settings.register{...}` adds / replaces definitions for this mod (`dir` of the mod); clearLua drops them when the script (re)loads.
    bool registerLua(const std::string &mod, const std::filesystem::path &dir, Def d, std::string &why);
    void clearLua(const std::string &mod);

    // The changes since the last call (Lua `on_setting_changed`).
    struct Change
    {
        std::string mod, key, value;
    };
    std::vector<Change> takeChanges();

    // Reads the declarations of every enabled mod once per scan and publishes the key settings as claims (sa_modkeys.h); sa_modkeys calls it.
    void syncEnabled();

    // The names a Key row cycles through: "" (none), F1 .. F12, Insert, Home, End, Page Up / Down, Delete, Numpad 0-9.
    const std::vector<std::string> &keyChoices();
    std::string canonKey(const std::string &name); // platform::keyName spelling, "" when it is no key
}
