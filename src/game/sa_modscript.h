// [sa] What the two mod-script hosts share: CLEO (sa_cleo.cpp) and Lua (sa_lua.cpp). Header-only.
#pragma once

#include "game/sa_modmgr.h"
#include "game/sa_portkeys.h"
#include "game/sa_trainer.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

namespace gtasa::modscript
{
    // A key a script may read as the game's: no overlay (trainer, Mod Bay, the keyboard menu) holds the input, and the key is not the
    // port's own: Esc, the settings menu key, F5 / Insert, a tool's key held in its Ctrl+Shift chord (portkeys::hiddenFromMods).
    // [sa] Tool keys: SA_TOOL_KEYS=2 still hands the mods the plain tool keys (both react), as before.
    inline bool keysForGame(int k)
    {
        return !ps2control::gameInputBlocked() && !trainer::locksGame() && !modmgr::blocksInput() && !trainer::menuTakesKey(k) &&
               !portkeys::hiddenFromMods(k);
    }

    // The same for a letter that is typed as part of a word: the map key counts (it opens the map all the same).
    inline bool typedForGame(int k)
    {
        return keysForGame(k) || (k > 0 && k == settings::value("controls.map_key") && keysForGame(0));
    }

    // Answer once: from the game thread, or from the timer when the game thread does not get to it in `timeoutMs`.
    inline ps2control::Reply once(ps2control::Reply reply, uint32_t timeoutMs)
    {
        auto answered = std::make_shared<std::atomic<bool>>(false);
        auto r = [answered, reply](const std::string &m) {
            if (!answered->exchange(true))
                reply(m);
        };
        std::thread([r, timeoutMs] {
            std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs));
            r("error timeout: the game thread did not run it (paused or loading)");
        }).detach();
        return r;
    }
} // namespace gtasa::modscript
