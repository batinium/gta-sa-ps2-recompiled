// [sa] Which device the button prompts name (docs/CONTROLS.md "Button prompts"; shared by both games, docs/SHARED_CODE.md).
//
// Device: the setting controls.prompts (Controls > Gamepad > Button prompts, SA_PROMPTS 0-5): Auto (the last used: keyboard /
// mouse, the gamepad and its maker from SDL, or the on-screen touch controls), PlayStation, Xbox, Nintendo, Keyboard & mouse,
// Touch controls. A controller plugged in or out and a phone's first frame move Auto too (frame()), not only a press.
// Touch keeps the PS2 symbols: the on-screen controls are drawn as those symbols (neon rings, L1 / R1 tabs), no words.
// SA_GLYPHS=0: the PS2 symbols everywhere (active() says PlayStation) and our own menus keep their keyboard hints.
//
// What a game adds (core/host.h): the keyboard's name for a button (the key that does what the button does now) and the
// touch controls' words for Start / Select. San Andreas draws a pad's buttons as pictures (game/sa_padicons.h) and
// writes the keys' names into its CFont texts (game/sa_glyphs.h); Bully
// swaps its button pictures for key pictures (games/bully/prompts.cpp); both games' own menus (src/ui/prompts.h) use them.
#pragma once

#include <string>

namespace core::prompts
{
    enum class Device
    {
        Keyboard,
        PlayStation,
        Xbox, // also SDL's other gamepads (its standard layout is the Xbox one)
        Nintendo,
        Touch, // the on-screen touch controls (src/platform/touch)
    };

    // The DualShock 2 buttons the prompts name.
    enum class Button
    {
        Cross,
        Circle,
        Square,
        Triangle,
        Up,
        Down,
        Left,
        Right,
        L1,
        L2,
        L3,
        R1,
        R2,
        R3,
        Start,
        Select,
    };

    // The values of controls.prompts.
    enum Setting
    {
        SetAuto,
        SetPlayStation,
        SetXbox,
        SetNintendo,
        SetKeyboard,
        SetTouch,
    };

    // Main thread, before the settings are loaded: controls.prompts.
    void registerSettings();
    // Main thread, once per host frame: which device was used last (Auto).
    void frame();

    // The prompt style now (any thread): the setting, or the last used device for Auto.
    Device active();
    const char *deviceName(Device d); // "keyboard", "playstation", "xbox", "nintendo", "touch"
    // A button's name on a device (any thread): "A", "LB", "Cross", "ZL"; for the keyboard the key bound to what that
    // button does in the current context (the game's answer), "" when no key does it. Up / Down / Left / Right
    // on a gamepad: "D-pad up" etc.
    std::string name(Button b, Device d);
    // dup-ok: the name of this module's enum / profile; the other name() functions are of other types
    inline std::string name(Button b) { return name(b, active()); }
    const char *padName(Button b, Device d); // a gamepad's own name for it (not the keyboard's); any thread. prompt_names.cpp, as the next one
    Device padDevice();                      // the kind of gamepad player 1 has
    // Our own menus (any thread): true when their footers should name gamepad buttons (a gamepad is the active device).
    bool padPrompts();
    // SA_GLYPHS=0 (any thread): the PS2 symbols, whatever the setting.
    bool symbolsOnly();
    // "Original PS2 icons" is chosen, or symbolsOnly() (any thread): the disc's button pictures, not ours. Automatic with a PlayStation pad
    // is PlayStation too, but not this.
    bool originalIcons();

    // What Auto saw last, and a way to tell it (the `glyphs last` / `glyphs sim` commands; hidden runs have no pad). Any thread.
    Device lastDevice();
    void setLast(Device d);
    void simulatePad(); // the next frame() sees a gamepad button
}
