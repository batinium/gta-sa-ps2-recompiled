// [sa] Button prompts for our own menus, the plain C++ half (no Dear ImGui, checked on a computer by tests/ui_prompts via
// tools/ui_prompts_check.py). A menu lists what its buttons do as semantic hints ("confirm: open", "back: close"); this turns
// the list into what the active device shows (game/sa_glyphs.h Device):
//   PlayStation  a circled Cross / Circle / Square / Triangle (the game's own pause-menu look), pills for the rest (L1, Start)
//   Xbox, Nintendo  coloured circled letters (A B X Y), pills for the rest (LB, Menu)
//   Keyboard     key caps (Enter, Backspace, Esc, or the key the caller names)
//   Touch        no key or button prompts at all: only the wording the caller gave for a finger ("Tap a page"), if any
// The look is drawn by prompts.h; this half decides WHAT is shown, so the tests can read it as text.
#pragma once

#include "game/sa_glyphs.h"

#include <functional>
#include <string>
#include <vector>

namespace ui::prompts
{
    using gtasa::glyphs::Button;
    using gtasa::glyphs::Device;

    // What a hint stands for. Confirm / Back / Close / Square / Triangle are single buttons; Change (left / right), Move
    // (up / down) and Tab (L1 / R1) are pairs; Text is a plain line with no button (or, with a key, a keyboard-only shortcut).
    enum class Act
    {
        Confirm,
        Back,
        Close,
        Square,
        Triangle,
        Change,
        Move,
        Tab,
        Switch, // [sa] pad navigation (ui/pad_nav_core.h): L1 / R1 switch the tab or page; no key of its own
        Chip,   // [sa] L2 / R2 change the category (a keyboard: Tab)
        Text,
    };

    struct Hint
    {
        Act act = Act::Text;
        std::string label; // "open", "close", "change"
        std::string key;   // keyboard only: the key cap when it is not the default ("F10" for Close, "Space" for Square);
                           // a Text hint with a key is a keyboard-only shortcut (a key cap), shown on no other device
        std::string pad;   // a Text hint on a pad: this wording instead of `label` ("D-pad left: tab list")
        std::string touch; // touch only: the wording for a finger ("tap a row"); empty = not shown on touch
    };

    // How one item is drawn.
    enum class Look
    {
        Face,  // a circled face button (face = which; cap = its name on this device)
        Pill,  // a rounded label for a pad button that is not a face button ("L1 / R1", "Start", "D-pad L/R")
        Cap,   // a key cap
        Plain, // text only
    };

    struct Item
    {
        Look look = Look::Plain;
        Button face = Button::Cross;
        Device device = Device::Keyboard;
        std::string cap;   // the badge text: "A", "Cross", "Enter", "L1 / R1"; empty for Plain
        std::string label; // what it does
    };

    // A button's name on a device; prompts.h defaults it to game/sa_glyphs.h name().
    using NameFn = std::function<std::string(Button, Device)>;

    // The hints as this device shows them: a hint with no way to press it on the device is left out (Touch: every hint
    // without `touch` text; Keyboard: Square / Triangle without a `key`).
    std::vector<Item> resolve(const std::vector<Hint> &hints, Device device, const NameFn &name);

    // The items as one line of text ("Cross open  Circle close"): the tests, `ui prompts`.
    std::string plain(const std::vector<Item> &items);

    // True when `text` names a PC key ("Enter", "Esc", "F10", "Backspace", "Tab", "Arrows", "Left/Right"...), as a word.
    bool namesPcKey(const std::string &text);
}
