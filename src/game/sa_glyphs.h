// [sa] Button prompts that follow the controller in use (docs/CONTROLS.md "Button prompts").
//
// The game's text shows DualShock 2 symbols: its text tokens ~x~ ~o~ ~q~ ~t~ (Cross, Circle, Square, Triangle),
// ~u~ ~d~ ~<~ ~>~ (D-pad), ~k~ ~m~ ~a~ (L1, L2, L3) and ~j~ ~v~ ~c~ (R1, R2, R3), either case, are drawn by CFont as
// sprites from the ps2btns dictionary. When the prompts are not PlayStation's, the font's string entry points (PrintString,
// GetNumberLines, GetTextRect, GetStringWidth, the line processor) get a copy of the string with those tokens written as
// the active device's names ("(A)", "(LB)", "(Shift)", the player's own key bindings), so the help box, its line breaks
// and its size are measured on the same text as is drawn. The D-pad keeps its arrows (the arrow keys are the D-pad).
//
// Device: the setting controls.prompts (Keyboard & mouse page): Auto (the last used: keyboard / mouse, the gamepad and
// its maker from SDL, or the on-screen touch controls), PlayStation, Xbox, Nintendo, Keyboard & mouse, Touch controls.
// Touch keeps the PS2 symbols: the on-screen controls are drawn as those symbols (neon rings, L1 / R1 tabs), no words, so
// "press (GAS)" would name something the player cannot see. Start / Select are "Pause" / "Camera" (the top row; only our
// own menus name them). A controller plugged in or out and a phone's first frame move Auto too (frame()), not only a press.
// SA_GLYPHS=0: no hooks, the PS2
// symbols everywhere (and our own menus keep their keyboard hints). Control channel: `glyphs ...`.
#pragma once

#include <string>

class PS2Runtime;

namespace gtasa::glyphs
{
    enum class Device
    {
        Keyboard,
        PlayStation,
        Xbox, // also SDL's other gamepads (its standard layout is the Xbox one)
        Nintendo,
        Touch, // the on-screen touch controls (src/platform/touch)
    };

    // The DualShock 2 buttons the game's prompts name.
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

    // Main thread, before settings::load(): controls.prompts.
    void registerSettings();
    // Main thread, before runtime.run(): the font hooks (unless SA_GLYPHS=0), the `glyphs` command.
    void install(PS2Runtime &runtime);
    // Main thread, once per host frame: which device was used last (Auto).
    void frame();

    // The prompt style now (any thread): the setting, or the last used device for Auto.
    Device active();
    const char *deviceName(Device d);
    // A button's name on a device (any thread): "A", "LB", "Cross", "ZL"; for the keyboard the key bound to what that
    // button does in the current context (keyboard & mouse settings), "" when no key does it. Up / Down / Left / Right
    // on a gamepad: "D-pad up" etc.
    std::string name(Button b, Device d);
    inline std::string name(Button b) { return name(b, active()); }
    // Our own menus (any thread): true when their footers should name gamepad buttons (a gamepad is the active device).
    bool padPrompts();
    // The game text rewrite on its own (tests, the `glyphs text` command): `text` with its button tokens as `d` names them.
    std::string rewrite(const std::string &text, Device d);
}
