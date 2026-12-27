// Shared keyboard defaults. Each game maps these physical keys to its own contextual actions.
// Existing user bindings and the fixed PS2 layout remain owned by the game.
#pragma once

#include "../../platform/key_codes.h"

namespace core::input::modern
{
    inline constexpr int forward = platform::KEY_W, back = platform::KEY_S;
    inline constexpr int left = platform::KEY_A, right = platform::KEY_D;
    inline constexpr int sprint = platform::KEY_LEFT_SHIFT, jump = platform::KEY_SPACE, walk = platform::KEY_LEFT_ALT;
    inline constexpr int use = platform::KEY_F, fire = platform::KEY_MOUSE_LEFT, aim = platform::KEY_MOUSE_RIGHT;
    inline constexpr int crouch = platform::KEY_C, handbrake = platform::KEY_SPACE;
    inline constexpr int cameraUp = platform::KEY_I, cameraLeft = platform::KEY_J;
    inline constexpr int cameraDown = platform::KEY_K, cameraRight = platform::KEY_L;
    inline constexpr int leanForward = platform::KEY_UP, leanBack = platform::KEY_DOWN;
}
