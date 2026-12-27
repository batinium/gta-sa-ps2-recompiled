// [shared] What the first start picks for the machine: the graphics chip by name, the render scale of a computer and the level
// (Battery, Balanced, High) of a phone. The rules are gpu_pick.h's; this joins them to the renderer and the settings. A game says
// when it is a first start and what its levels set.
#pragma once

#include "core/display/gpu_pick.h"

#include <string>
#include <vector>

namespace core::display::firststart
{
    std::string gpuName();         // of the renderer's device; empty before it is up
    core::profile::Pick devicePick(); // the level for this device

    bool gentleStart(); // this computer should start gently (gpu_pick.h isGentleStart); a game lowers its heavy settings

    // Main thread. The render scale for this window, its screen and the graphics chip (startScale, with gentleStart's cap): 0 Match
    // window, else times the PS2's 640x448; -1 while the renderer is not up. `log`: the game's line tag ("[profile]"), one line
    // about the pick; nullptr: none. [bully] also for the Look row's "Best for this device".
    int chooseScale(bool heavy, const char *log = nullptr);

    // Main thread, the renderer is up. A computer: display.scale for this window, its screen and the graphics chip (chooseScale),
    // written unless the settings file names one (`log`: the game's line tag, "[profile]";
    // `heavy`: startScale's).
    void pickScale(const char *log, bool heavy = false);

    struct Value
    {
        const char *key;
        int value;
    };
    // Main thread, each host frame (cheap after the first): for a game whose settings file decides, not an earlier start's record.
    // Once per settings file (the line `mark` is written then): a computer gets pickScale, a phone or tablet the values of its
    // level, each only where the file names nothing. `heavy`: startScale's. `skip`: a test run (nothing is picked, SA_START_SCALE=1 picks anyway).
    void frame(const char *mark, const std::vector<Value> &(*valuesOf)(core::profile::Level), bool heavy, bool skip);

    // [bully] The same for a game whose render scale is another setting, or whose settings file is not read through settings::load
    // (Bully's settings.json): what frame() asks of the game.
    struct Game
    {
        const char *mark = nullptr;                                     // the state line written once the pick is made
        const std::vector<Value> &(*valuesOf)(core::profile::Level) = nullptr; // a phone's or tablet's values by its level
        bool heavy = false;                                             // startScale's
        void (*setScale)(int scale) = nullptr; // a computer's pick (chooseScale's number); nullptr: display.scale
        bool (*named)(const char *key) = nullptr; // the settings file holds this setting; nullptr: settings::state(key) is not empty
    };
    void frame(const Game &game, bool skip);
}
