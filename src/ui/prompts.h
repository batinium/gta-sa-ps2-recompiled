// [sa] Button prompts for our own menus, the drawing half (the decisions are in prompts_core.h, the hint lists of the menus in
// prompts_menus.h). One row of "[button] what it does" badges in the style of the game's own pause menu: on a PlayStation
// pad the circled Cross / Circle / Square / Triangle in their colours, on an Xbox or Nintendo pad the coloured A / B / X / Y
// circles, on a keyboard key caps, on a touch screen no buttons at all. The size follows the caller's text size (the theme's
// small size, so Menu size scales it); a row that is too wide wraps onto more lines or, within `maxLines`, drops its last hints.
//
//     const auto items = ui::prompts::items(ui::prompts::settingsFooter(...));      // for the device in use
//     ui::prompts::draw(dl, x, cy, maxX, size, items, colour, 1);
//
// The Mod Bay and the CLEO list can adopt it the same way (they keep their own rows for now).
#pragma once

#include "imgui.h"
#include "ui/prompts_core.h"

namespace ui::prompts
{
    // The device whose prompts the menus show now: game/sa_glyphs.h active() (the setting controls.prompts, or the last
    // used device for Auto); the touch wording when the menus are in touch mode with no pad in use.
    Device device();
    NameFn defaultNames(); // game/sa_glyphs.h name()

    // The word for the confirm button in a sentence: "Tap" (touch), the pad's Cross / A, the keyboard's Enter ("Enter again").
    std::string confirmWord();

    // The hints resolved for `device()`.
    std::vector<Item> items(const std::vector<Hint> &hints);
    std::vector<Item> items(const std::vector<Hint> &hints, Device d);

    // One item's width at text `size` (badge, gap, label).
    float itemWidth(const Item &it, float size);
    // [sa] The first line's width when every item of `items` is on it (draw() with no wrap): what a fitted menu's footer needs.
    float rowWidth(const std::vector<Item> &items, float size);
    // [sa] The text size for `items` on one line within `width`: `size`, stepped down to 80 % at most (then draw() leaves the last out).
    float fitSize(const std::vector<Item> &items, float size, float width);
    // How many lines `items` take within `width` (1 for none).
    int lineCount(const std::vector<Item> &items, float size, float width);
    // The height of `lines` lines of hints at `size`.
    float linesHeight(int lines, float size);

    // Draws the items from x, wrapping at maxX. `cy` is the vertical centre of the first line. At most `maxLines` lines
    // (0: as many as needed); what does not fit is left out, a single item wider than the row gets its label cut with an
    // ellipsis. Returns the height used. `col` is the label colour.
    float draw(ImDrawList *dl, float x, float cy, float maxX, float size, const std::vector<Item> &items, ImU32 col, int maxLines = 1);
    // Right-aligned on one line: ends at maxX (the page counter's side). Returns the width used.
    float drawRight(ImDrawList *dl, float minX, float cy, float maxX, float size, const std::vector<Item> &items, ImU32 col);

    // For the control channel `ui prompts <device>`: the plain text of every menu's hints on `d` (one line each).
    std::string describeAll(Device d);
}
