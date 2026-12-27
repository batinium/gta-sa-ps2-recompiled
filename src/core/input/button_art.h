// Pictures of the buttons a prompt names: gamepad buttons, keycaps and the mouse, drawn by code from shapes and a small stroke font. No
// image files, no game's data, no maker's logo: letters and shapes on discs and pills only. Shared by the games' own texts (GTA Stories:
// games/stories/vcs/vcs_prompts.cpp, a glyph atlas); a game that swaps its button textures (core/mods/texture_swap.h) can use the same.
// The keys in Bully's look are core/input/key_pictures.h. A picture is named by a spec string:
//   pad:<family>:<button>  family ps | xbox | nintendo; button by its place: south east west north back start lb rb lt rt ls rs (stick
//                          clicks) dpad dpad_u dpad_d dpad_l dpad_r dpad_ud dpad_lr, lstick[_u|_d|_l|_r|_ud|_lr], rstick[...]
//   small:<family>:<button> the same for a button as high as a line of text (15 to 90 pixels): larger signs, thicker strokes, the D-pad
//                          a plain arrow; the shoulder buttons are 5 / 3 as wide as high. Start, Back, sticks: as pad:
//   keys:<k>,<k>,...       keycaps in a row (platform::Key codes; mouse buttons and the wheel drawn as the mouse)
//   mouse:move             the mouse with arrows (the mouse camera)
#pragma once

#include <cstdint>
#include <string>

namespace core::buttonart
{
    // The picture's width for a height of 1 (its natural shape).
    float width(const std::string &spec);
    // Draws it into w x h pixels at dst (RGBA8, R in the low byte, `stride` pixels a row; straight alpha 0..255, the
    // colour of transparent pixels bled from their neighbours so filtering keeps no dark fringe).
    void render(const std::string &spec, int w, int h, uint32_t *dst, int stride);
}
