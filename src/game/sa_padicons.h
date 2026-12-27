// [sa] Our own pictures of the pad's buttons in San Andreas' texts and mini-games (docs/CONTROLS.md "Button prompts").
//
// CFont draws a button token (~x~, ~k~ ...) as a sprite of the ps2btns dictionary: 17 x 19 units of the 640 x 448 screen, 34 x 19 for
// L1 / L2 / R1 / R2, 22 x 22 for L3 / R3 (PrintChar 0x2A5920), and counts 17, 34 and 22 for the line (GetStringWidth 0x2A78A0). The
// renderer gets other pictures to draw in place of those textures (core/mods/texture_swap.h setOwn, as Bully does), drawn by code
// (core/input/button_art.h) for the pad in use. The text, its line breaks and its size stay the game's own. The dancing and lowrider
// games' LD_BEAT has the same four face buttons, byte for byte, so they change with them.
//
// With "Original PS2 icons", on the keyboard (words) and on touch nothing is swapped. A mod's picture for one of these textures is drawn
// instead of ours. SA_PAD_ICONS=0: off, the texts name an Xbox or Nintendo pad's buttons in words as before. `glyphs icons on|off`.
#pragma once

#include <string>

namespace gtasa::padicons
{
    // Main thread, once the disc is there: reads which textures of the disc they are.
    void install();
    // Main thread, once per host frame: the pictures for the pad in use.
    void frame();
    // Any thread: a pad's tokens are drawn as pictures now (its names are not written into the text).
    bool iconsShown();
    void setIcons(bool on);
    std::string iconState(); // "xbox", "off", ... for the `glyphs` command
    std::string drawnPictures(); // " cross:12 l1:12": our pictures the renderer drew since its count began (with mods: a second at most)
}
