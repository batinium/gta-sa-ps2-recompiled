// [stories] Settings > "If the game has trouble" on a phone: single switches the game starts with, each on its own (Safe graphics,
// android LaunchGuard, turns several on at once after a failed start). Offered where core/game.h compatSwitches is on. Launcher.ini
// keeps the keys of those that are on; App::play hands their variables to the game, unless the environment has them already.
#pragma once

#include "core/i18n.h"

#include <string>
#include <vector>

namespace launcher::compat
{
    struct Switch
    {
        const char *key, *label, *help;
        std::vector<std::pair<const char *, const char *>> env;
    };

    inline const std::vector<Switch> &switches()
    {
        static const std::vector<Switch> all = {
            {"careful", TR_NOOP("Careful drawing"), TR_NOOP("For flicker, wrong colours, or a game that closes by itself. Slower."),
             {{"PS2X_RHI_FULL_BARRIERS", "1"}, {"PS2X_RHI_FULL_COPY", "1"}}},
            {"one_shader", TR_NOOP("One shader for everything"), TR_NOOP("For things that are missing or black. Slower."), {{"PS2X_HW_SPECIALISE", "0"}}},
            {"fresh_shaders", TR_NOOP("Make the shaders new at each start"), TR_NOOP("For a game that stopped working after an update of the phone or its GPU driver. The first minutes can stutter."),
             {{"SA_VK_PIPELINE_CACHE", "0"}, {"SA_VK_EARLY_SUBMIT", "0"}}},
            {"one_thread", TR_NOOP("One drawing thread"), TR_NOOP("For a picture that freezes now and then. Slower."), {{"PS2X_GS_THREAD", "0"}}},
            {"no_threads", TR_NOOP("No drawing threads"), TR_NOOP("If one drawing thread did not help. Much slower."),
             {{"PS2X_RENDER_THREAD", "0"}, {"PS2X_GS_THREAD", "0"}, {"PS2X_CHAIN_ASYNC", "0"}}},
        };
        return all;
    }

    // `on`: the keys, a space between two (launcher.ini "compat")
    inline bool compatOn(const std::string &on, const std::string &key) { return (" " + on + " ").find(" " + key + " ") != std::string::npos; }
    inline std::string withCompat(const std::string &on, const std::string &key, bool value) // in the list's order, unknown keys dropped
    {
        std::string out;
        for (const Switch &s : switches())
            if (s.key == key ? value : compatOn(on, s.key))
                out += (out.empty() ? "" : " ") + std::string(s.key);
        return out;
    }
}
