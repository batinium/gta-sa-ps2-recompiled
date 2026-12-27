// [sa] Another window is in front (game.background, "When unfocused"): the game keeps running, is muted, or is paused and muted.
// Paused = the game thread waits at the start of its next frame. Everything that runs on it stands still, the sound chip with it,
// and the held time is left out of the game's clock. A multiplayer session is only muted: the others would wait for this player.
// Phones and tablets are left alone (the system stops the app there), and so is a hidden test run, except by `focus lost`.
#pragma once

#include <cstdint>

class PS2Runtime;

namespace gtasa::unfocused
{
    void setBehaviour(int choice); // 0 keep running, 1 mute, 2 pause
    void install();                // the `focus` control command
    void muteScene(bool on);       // any thread: a scene runs fast, the sound is off (sa_sceneskip.cpp)
    void frame();                  // main thread, each host frame: looks at the focus

    bool holdWanted();                  // any thread
    uint64_t hold(PS2Runtime &runtime); // game thread: waits while holdWanted(); the ns it took
    bool holding();                     // any thread: the game thread is in there now (it is not stuck)
}
