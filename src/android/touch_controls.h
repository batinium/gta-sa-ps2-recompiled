// [android] The Android side of the on-screen controls (docs/ANDROID.md "Touch controls"). The controls themselves are
// the platform-neutral core in src/platform/touch (SDL's finger events, drawn with Dear ImGui), as on iOS and desktop
// touchscreens. Java keeps only a bridge (TouchControls.java): the launcher's settings handed over at start
// (nativeSyncPrefs), and the retired Java overlay as a fallback (the "java_touch" preference) whose virtual pad and
// camera drags arrive here and go to the same input router (platform/input_router.h) as the core's.
#pragma once

#include "platform/platform.h"

#include <cstdint>

namespace sa_android
{
    // From the platform layer's pumpEvents, for Java to read: whether the game wants the mouse captured now (playing,
    // no menu open: setMouseCaptured), when a drag on the screen is the camera; whether SDL has a real gamepad open
    // (Auto mode hides the overlay then).
    void noteLookWanted(bool wanted);
    void noteRealGamepad(bool connected);

    // A panel over the game that takes the pad while it is open (none in this app yet: always closed). After it closes
    // the pad stays blocked until every button is let go (platform_sdl3.cpp), so the press that closed it is not the game's.
    void setPanelOpen(bool open);
    bool panelOpen();
    // The real gamepad as SDL reads it (snapshotGamepad, before the merge): 1 << GamepadButton, plus kGuideBit for its
    // Home / Guide button.
    constexpr uint32_t kGuideBit = 1u << 16;
    void noteRealPad(uint32_t buttons, const float axes[platform::AXIS_COUNT]);
    uint32_t realPad(float axes[platform::AXIS_COUNT]);
    // A key held for `frames` host frames as if pressed on a keyboard (no F-keys on a phone): Escape for the game's
    // pause menu, F4 for the perf CSV. Any thread; pumpEvents applies them (applyInjectedKeys) to its snapshot.
    void injectKey(int key, int frames);
    void applyInjectedKeys(bool *keys, int count, bool frameStart);
    // [sa] The game's state the retired Java overlay lays its controls out by (main thread, each host frame: main.cpp's
    // UI hook; the core gets it as touch::setGameState). The low bits are flags; bits 8..11 hold the controls context
    // (game/sa_controls.h Context: 0 on foot, 1 car, 2 bike, 3 boat, 4 aircraft, 5 menu).
    enum GameStateBits : int
    {
        STATE_IN_VEHICLE = 1,
        STATE_AIMING = 2,      // R1 (aim) held
        STATE_SETTINGS_MENU = 4,
        STATE_TRAINER = 8,
        STATE_FREE_CAMERA = 16,
        STATE_GAME = 32,       // the game runs (not the graphics test)
        STATE_PAUSE_MENU = 64, // the game's own pause menu / front end is up
        STATE_NEAR_VEHICLE = 128, // reserved
        STATE_CONTEXT_SHIFT = 8,
        STATE_CONTEXT_MASK = 0xF << 8,
    };
    void noteGameState(int bits);
    // The game's vibration as last asked for (platform::gamepadRumble): low << 16 | high, 0..65535 each, for the phone's
    // vibrator (SAActivity.java).
    void noteRumble(uint32_t packed);
    // A foldable's hinge (SAActivity.java's hinge-angle sensor and the display's rotation): the angle it is open at
    // (degrees; < 0 no hinge) and whether its fold runs from top to bottom on the screen as it is turned now. Any thread.
    void foldState(float &angle, bool &vertical);
    // The display's rounded corners' radius in pixels (Android 12+, SAActivity.java; 0: square or unknown). Any thread.
    float cornerRadiusPx();
    // [sa] TOUCHGAP: the display cutout's safe insets in pixels (left, top, right, bottom) as the screen is turned now
    // (SAActivity.java, Display.getCutout); false until it has said. Any thread.
    bool cutoutInsetsPx(float out[4]);
    // [shared] KBMPHONE: a keyboard or mouse of the player's is connected (CapturedMouseSurface.java); false until it has said. Any thread.
    bool keyboardMouseConnected();
}
