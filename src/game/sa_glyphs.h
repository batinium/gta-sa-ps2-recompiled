// [sa] Button prompts in San Andreas' own texts (docs/CONTROLS.md "Button prompts"). Which device they name is shared code:
// core/input/prompt_device.h (the setting controls.prompts, Auto, the pads' names); this is what only San Andreas has.
//
// The game's text shows DualShock 2 symbols: its text tokens ~x~ ~o~ ~q~ ~t~ (Cross, Circle, Square, Triangle),
// ~u~ ~d~ ~<~ ~>~ (D-pad), ~k~ ~m~ ~a~ (L1, L2, L3) and ~j~ ~v~ ~c~ (R1, R2, R3), either case, are drawn by CFont as
// sprites from the ps2btns dictionary. A gamepad's buttons are other pictures for those sprites (sa_padicons.h): the text keeps its
// tokens. For the keyboard, and for an Xbox or Nintendo pad without these pictures, the font's string entry points (PrintString,
// GetNumberLines, GetTextRect, GetStringWidth, the line processor) get a copy of the string with those tokens written as
// the active device's names ("(A)", "(LB)", "(Shift)", the player's own key bindings), so the help box, its line breaks
// and its size are measured on the same text as is drawn. A prompt that is one button alone (the lesson screens of the driving,
// flying, bike and boat schools) is drawn smaller, and the word right of it moves aside: the name is wider than the symbol. The D-pad keeps its arrows (the arrow keys are the D-pad).
//
// The keyboard's names are the keys bound to what that button does in CJ's current context (sa_controls); Touch keeps the PS2
// symbols, Start / Select are "Pause" / "Camera" (the top row; only our own menus name them). These are San Andreas' answers to
// core::host::promptKeyName / promptTouchWord (sa_core_host.cpp).
// SA_GLYPHS=0: no hooks, the PS2 symbols everywhere (and our own menus keep their keyboard hints). Control channel: `glyphs ...`.
#pragma once

#include "core/input/prompt_device.h"

#include <string>

class PS2Runtime;

namespace gtasa::glyphs
{
    // Main thread, before runtime.run(): the font hooks (unless SA_GLYPHS=0), the `glyphs` command.
    void install(PS2Runtime &runtime);
    // Main thread, once per host frame: the flying hint, then core::prompts::frame() (the device used last).
    void frame();

    // The key that presses `b` now as its name ("Shift"; any thread), "" when no key does it: the keyboard's answer for
    // core::prompts::name.
    std::string keyboardName(core::prompts::Button b);
    // The game text rewrite on its own (tests, the `glyphs text` command): `text` with its button tokens as `d` names them.
    std::string rewrite(const std::string &text, core::prompts::Device d);
    // [sa] PADLAYOUT: L1 and L2 (report bits) that a text drawn in the last moment names. Any thread.
    uint16_t namedBumpers();
}
