// [android] Which physical controller the game reads (docs/ANDROID.md "Controllers"). Upstream's platform layer opens
// the first SDL gamepad and ignores the rest; on a phone the first one can be something that is no controller at all
// (a key device with D-pad keys, a pad's extra keyboard node), and one pad can show as more than one device. Here every
// gamepad SDL reports is looked at: the ones that are no controller are ignored, the rest opened. Who plays whom is
// padassign's (platform/pad_assign.h phoneOptions): a pad gets a seat once it presses a button, the one pressed last
// plays player 1, another one player 2; the player's choices win; or none (touch only). The platform layer calls
// assignGamepads() each frame and reads the two seats.
#pragma once

#include "platform/pad_assign.h"
#include "platform/platform.h"

#include <cstdint>
#include <vector>

union SDL_Event;
struct SDL_Gamepad;

namespace sa_android
{
    // Before SDL_Init: SDL's hints for the Android joystick backend (key-only devices are not joysticks).
    void gamepadsInit();
    // Every SDL event, main thread: gamepads added / removed (true: handled, upstream's cases skip it) and their input
    // (button presses decide the seats; false: the event goes on).
    bool gamepadEvent(const SDL_Event &e);
    // [sa] PADASSIGN: seats the pads. `rules`: the player's choices (platform::setGamepadChoices; they win over the
    // PadChoice below when they name a pad that is here). `frozen`: the seats stay as they are (padassign::phoneOptions).
    // Main thread, after the events; the three below report this call's result.
    void assignGamepads(const padassign::Rules &rules, bool frozen);
    // Player 1's pad, or null (none has pressed a button yet, or touch only).
    SDL_Gamepad *activeGamepad();
    void gamepadsShutdown();
    // [sa] PADASSIGN: player 2's pad (null: none) and the list for platform::gamepadDevices(). Main thread.
    SDL_Gamepad *activeGamepad2();
    std::vector<platform::GamepadDevice> padDevices();

    // The choice (Gamepads.java, SharedPreferences "touch_controls": pad_choice, pad_vid, pad_pid, pad_name)
    enum PadChoice : int
    {
        PAD_AUTO = 0,
        PAD_CHOSEN = 1,
        PAD_TOUCH_ONLY = 2,
    };
}
