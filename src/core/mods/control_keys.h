// [sa] The keys of the game's own controls: the action, what the menus call it, the key it has on a new install. Data only (key_codes.h),
// so the launcher can say "Horn uses this key" without the game (launcher/screens/mod_keys.cpp); sa_controls.cpp registers the settings
// (controls.k_<id>) from this table, in the order of its Action enum.
#pragma once

#include "../input/modern_keys.h" // shared Modern defaults; the launcher has its own platform/ folder

namespace core::controlkeys
{
    struct ControlBinding
    {
        const char *id, *section, *label, *help;
        int def;
    };
    constexpr int kControlCount = 35;
    inline const ControlBinding kControlBindings[kControlCount] = {
        {"forward", "Movement", "Forward / accelerate", "On foot: move forward. In a vehicle: accelerate (Cross; bike pedal, boat and aircraft thrust).", core::input::modern::forward},
        {"back", "Movement", "Back / brake", "On foot: move back. In a vehicle: brake, then reverse (Square; helicopter descend).", core::input::modern::back},
        {"left", "Movement", "Left / steer left", "On foot: move left. In a vehicle: steer left.", core::input::modern::left},
        {"right", "Movement", "Right / steer right", "On foot: move right. In a vehicle: steer right.", core::input::modern::right},
        {"sprint", "Movement", "Sprint", "On foot: sprint (Cross). Also skips cutscenes. Does nothing in a vehicle.", core::input::modern::sprint},
        {"jump", "Movement", "Jump", "On foot: jump (Square), climb.", core::input::modern::jump},
        {"crouch", "Movement", "Crouch", "On foot: crouch (left stick click, L3).", core::input::modern::crouch},
        {"use", "Actions", "Enter / exit vehicle", "Triangle: get into a vehicle nearby, get out, and the other \"use item\" prompts.", core::input::modern::use},
        {"fire", "Actions", "Fire / attack", "Punch, shoot or fire the vehicle weapon. Left Ctrl works too.", core::input::modern::fire},
        {"aim", "Actions", "Aim", "Aim or lock on. In a car with an SMG, aim a drive-by.", core::input::modern::aim},
        {"l1", "Actions", "Fire when targeting (L1)", "On foot: L1 (the game's \"fire when targeting\" button; also part of the cheat codes).", platform::KEY_X},
        {"behind", "Actions", "Look behind", "On foot: R3. In a vehicle: L2 + R2 together. The middle mouse button does the same.", platform::KEY_B},
        {"look_left", "Actions", "Cycle weapon left / look left", "On foot: previous weapon (L2; the wheel too). In a vehicle: look left.", platform::KEY_Q},
        {"look_right", "Actions", "Cycle weapon right / look right", "On foot: next weapon (R2; the wheel too). In a vehicle: look right.", platform::KEY_E},
        {"handbrake", "Vehicles", "Handbrake", "R1 in a vehicle.", core::input::modern::handbrake},
        {"horn", "Vehicles", "Horn / hydraulics switch", "Left stick click (L3) in a vehicle. Switches the hydraulics on a lowrider with hydraulics fitted.", platform::KEY_H},
        {"submission", "Vehicles", "Vehicle mission / landing gear", "R3 starts or stops vehicle missions. In a plane, R3 toggles the landing gear.", platform::KEY_TWO},
        {"camera", "Vehicles", "Camera mode", "Select: cycles the camera view.", platform::KEY_V},
        {"veh_weapon_prev", "Vehicles", "Previous weapon (vehicle)", "Previous drive-by weapon. Shift + wheel down works too.", platform::KEY_Z},
        {"veh_weapon_next", "Vehicles", "Next weapon (vehicle)", "Next drive-by weapon. Shift + wheel up works too.", platform::KEY_X},
        {"walk", "Movement", "Walk slowly", "On foot: walk with the movement keys instead of running, as with the stick pushed halfway.", core::input::modern::walk},
        {"group_forward", "Actions", "Gang: join me / follow", "On foot. Aim at a gang member and press it: he joins you. Without aiming: your gang follows. Hold it: they leave. Arrow up does the same.", platform::KEY_G},
        {"group_back", "Actions", "Gang: wait here", "On foot: your gang waits here. Hold it: they leave. Arrow down does the same.", platform::KEY_H},
        {"veh_stick_up", "Vehicles", "Right stick up", "Vehicle special controls, including hydraulics. On a lowrider with hydraulics, use Horn / hydraulics switch and move the right stick to hop.", platform::KEY_I},
        {"veh_stick_left", "Vehicles", "Right stick left", "Vehicle special controls, including hydraulics. Combine directions to hop diagonally.", platform::KEY_J},
        {"veh_stick_down", "Vehicles", "Right stick down", "Vehicle special controls, including hydraulics.", platform::KEY_K},
        {"veh_stick_right", "Vehicles", "Right stick right", "Vehicle special controls, including hydraulics.", platform::KEY_L},
        {"cam_up", "Camera", "Camera up (on foot)", "Turn the camera up on foot. Mouse look also works.", core::input::modern::cameraUp},
        {"cam_left", "Camera", "Camera left (on foot)", "Turn the camera left on foot. Mouse look also works.", core::input::modern::cameraLeft},
        {"cam_down", "Camera", "Camera down (on foot)", "Turn the camera down on foot. Mouse look also works.", core::input::modern::cameraDown},
        {"cam_right", "Camera", "Camera right (on foot)", "Turn the camera right on foot. Mouse look also works.", core::input::modern::cameraRight},
        {"lean_forward", "Vehicles", "Lean forward / nose down", "Lean forward on a bike or tilt a vehicle in the air. Keypad 8 also works.", core::input::modern::leanForward},
        {"lean_back", "Vehicles", "Lean back / nose up", "Lean back on a bike or tilt a vehicle in the air. Keypad 2 also works.", core::input::modern::leanBack},
        // [sa] An unbound aircraft override inherits the player's existing action key.
        {"air_primary", "Aircraft", "Aircraft primary fire", "Default uses Fire / attack, X when it is free in aircraft, and Ctrl. Bind a key for aircraft only.", platform::KEY_NULL},
        {"air_secondary", "Aircraft", "Aircraft secondary fire", "Default uses Aim and Shift when Shift is free in aircraft. Set a key to use that key only in aircraft.", platform::KEY_NULL},
    };
    // The PS2 layout (controls.keymap = 1) ignores the bindings: the keys it really uses (docs/CONTROLS.md "Legacy layout").
    inline int legacyKeyOf(int a)
    {
        using namespace platform;
        // the PS2 layout has no vehicle weapon keys and no walk key (0: shown unbound); its gang keys are the arrows
        static const int k[kControlCount] = {KEY_W, KEY_S, KEY_A, KEY_D, KEY_LEFT_SHIFT, KEY_SPACE, KEY_C, KEY_F, KEY_LEFT_CONTROL, KEY_E, KEY_Q,
                                             KEY_V, KEY_ONE, KEY_THREE, KEY_E, KEY_C, KEY_V, KEY_BACKSPACE, 0, 0, 0, KEY_UP, KEY_DOWN,
                                             KEY_I, KEY_J, KEY_K, KEY_L, KEY_I, KEY_J, KEY_K, KEY_L, KEY_W, KEY_S, 0, 0};
        return a >= 0 && a < kControlCount ? k[a] : 0;
    }
}
