// [sa] STEADYCAM: the Steady camera setting, one row for every game (controls.steady_camera, env SA_STEADY_CAMERA, default off).
// For players the camera's own movement makes sick: the third-person camera turns only when the player turns it. What that means
// for a game's cameras is the game's (San Andreas: src/game/sa_controls.cpp, Bully: games/bully/mouse_look.cpp); the F2 layout
// lists the row under Gameplay > Aiming and camera (settings/settings_layout.cpp).
#pragma once

#include <string>

namespace core::steadycam
{
    constexpr const char *kKey = "controls.steady_camera";
    // after getting in or out, aiming, a teleport ...: the game frames the new view itself for this long
    constexpr int kSettleMs = 1000;

    void registerSettings(const std::string &page = "Controls"); // before the settings file is read
    bool holdsView(); // the setting is on; any thread
}
