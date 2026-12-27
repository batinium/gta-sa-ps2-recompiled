// The frame rate strip (Display > Frame rate): one small line in a corner of the screen, the same in every game. A game hands over its
// numbers (Host) and calls frame() where the strip is to be drawn; the text, the colours and the place are here and in
// ui/stats_bar_core.h. It takes no touches, and while it is off nothing is measured or asked.
#pragma once

#include "ui/stats_bar_core.h"

#include "settings/settings.h"
#include "util/settings_rows.h"

struct ImDrawList;

namespace ui::statsbar
{
    struct Host
    {
        uint64_t (*pictures)() = nullptr;     // the game's own count of its pictures, for the rate and the frame's times
        void (*read)(Numbers &) = nullptr;    // twice a second: what the game knows better or besides (its cap, frame generation)
        bool (*taken)(const Rect &) = nullptr; // a part of the game's HUD stands there (the touch buttons are known here)
    };
    // The three rows (SA_FPS_COUNTER, _STYLE, _SIZE), stats_bar_rows.cpp
    inline constexpr const char *kCorner = "display.fps_counter", *kStyle = "display.fps_counter_style", *kSize = "display.fps_counter_size";
    void registerSettings(const settings::Rows &at, bool detailed = false);
    // Main thread, once a host frame, inside a Dear ImGui frame.
    void frame(const Host &host);
    // The second screen (ui/second_screen_page.h) has the strip: it is measured there too while `Show frame rate` is off, and with `drawn` it is
    // gone from the main screen. Main thread, whenever it changes.
    void setElsewhere(bool wanted, bool drawn);
    // The same strip in the middle of `area`, with letters of `size` or as large as fit; nothing in the first half second.
    void drawIn(ImDrawList *list, const Rect &area, float size);
}
