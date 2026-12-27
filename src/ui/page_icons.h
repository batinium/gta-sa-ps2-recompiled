// The icons beside a word on the second screen's buttons (ui/second_screen_page.cpp), drawn from lines as the launcher's own set is
// (launcher/render/icons.cpp: the same shapes on the same grid of 24 units), so they are sharp at any size.
#pragma once

#include "imgui.h"

namespace ui::pageicons
{
    // The icon called `key` ("trainer", "settings", "multiplayer", "achievements", "quicksave", "quickload", "screenshot", "fastforward"),
    // `size` pixels wide, its middle at (cx, cy). false: there is none of that name, nothing is drawn.
    bool draw(ImDrawList *dl, const char *key, float cx, float cy, float size, ImU32 col);
}
