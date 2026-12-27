// [sa] Modern PC keyboard + mouse controls for San Andreas (docs/CONTROLS.md).
//
// The game only knows a DualShock 2. Its buttons mean different things on foot and in a vehicle (the game's own
// controller page shows both layouts), so the mapping from keys to buttons depends on what the player is doing: the
// pad reader asks context() - read from guest RAM each pad poll - and maps WASD to the left stick on foot but to
// Cross / Square / the steering axis in a vehicle. The mouse drives the right stick (camera), captured by a click
// into the window and let go by Esc, a lost focus, the pause menu or the settings menu.
#pragma once

#include "game/sa_padlayout_core.h"

#include <cstdint>

class PS2Runtime;

namespace gtasa::controls
{
    enum class Context
    {
        OnFoot,   // also swimming, climbing, as a passenger being out of the vehicle, cutscenes
        Car,      // automobile, monster truck, quad, trailer cab
        Bike,     // motorbike, BMX
        Boat,
        Aircraft, // helicopter, plane
        Menu,     // the pause menu / front end is up
    };

    // Main thread, before settings::load(): the controls.* settings (sa.ini, Keyboard & mouse page).
    void registerSettings();
    // Main thread, before runtime.run(): the pad mapping, the control-channel commands (ctx, pad, mouse).
    void install(PS2Runtime &runtime);
    // Main thread, once per host frame: the mouse capture policy (click captures; Esc, focus loss, menus release).
    void frame();

    // The context the last pad poll saw (any thread).
    Context context();
    bool bicycle(); // [sa] the latest Bike context is pedal-driven, not a motorcycle
    // [sa] TOUCHICONS, from the last pad poll, on foot only: the weapon in hand (eWeaponType, 0 = fists), and whether the
    // get-in button has a use (a vehicle close, a tutorial box up, or the game holds the controls). Any thread.
    int weaponInHand();
    bool vehicleNear();
    bool helpTextUp(); // the game's help box is on the screen
    // [sa] PADLAYOUT: which button of the pad presses which PS2 button now (sa_padlayout_core.h; Classic: the same one). The button
    // prompts ask. Any thread.
    padlayout::Kind padKindNow();
    bool modernLayout(); // controls.pad_layout is Modern, whatever the player does now
    uint16_t remappedFrom(uint16_t mask); // the button that the player's remap rows gave this one's job to (report bits)
    const char *contextName(Context c);

    // [sa] For the camera trace (game thread, after a camera update): bit 0 the mouse turned the camera in the last
    // update, bit 1 the hand-over back to the game's own view is running.
    int mouseLookState();

    // [sa] WJUMP: camera updates (CCam::Process) since start, and those an EE checkpoint cut short (the view turn after the update
    // skipped: a one-frame camera of the game's own), all / while the mouse look held the camera. Any thread.
    void cameraCutStats(uint64_t &updates, uint64_t &cut, uint64_t &cutMouse);

    // [sa] STEADYCAM: controls.steady_camera, the camera makes no motion of its own (sa_controls.cpp). Any thread.
    bool steadyCameraOn();

    // Free aim held on foot, including with empty hands. Any thread.
    bool freeAimHeld();
    bool freeAimActive(); // Free aim with a firearm in hand.
    bool freeAimTargetHeld(); // Free aim with a firearm or, when enabled, empty hands.
    // Aim held on foot, with either aim mode or empty hands. Any thread.
    bool aimHeldOnFoot();
    bool driveByHeld();    // the aim button is held in a vehicle (the game does not see it as L1: the free aim has it)
    bool driveByRunning(); // the player leans out of a vehicle with a gun (game thread)

    // The last input came from a gamepad or the touch controls, not from the keyboard / mouse.
    bool padUsedLast();
    bool heldByScene(); // the game has switched the controls off (a scripted scene)
    // A press of Cross skips what runs now: a cutscene, a script's scene (while it has the controls) or a boot movie. Main thread.
    bool sceneSkippable();
    uint32_t flying(bool &helicopter, bool &remote); // the aircraft the player flies, by remote control too; 0: none

    // [sa] The old (PS2-style) keyboard layout: SA_KEYMAP=legacy / ps2 / 1 (any other non-empty value: the new one), else the
    // controls.keymap setting = 1. The button prompts (sa_glyphs.cpp) ask too. Any thread.
    bool legacyKeymap();

    // [sa] TOUCHCAM: the touch controls' "Drag to look around" (touch_controls.json), handed over by the touch page's frame
    // (main thread) so the pad poll does not read the touch settings. Off: the touch controls do not hold the camera.
    void setTouchDragLook(bool on);
}
