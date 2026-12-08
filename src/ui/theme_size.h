// The overlay menus' text sizes (ui/theme.h) as plain C++: no Dear ImGui, no SDL, so the rule is checked on a computer
// (tests/ui_theme, tools/ui_theme_check.py). Sizes are Dear ImGui's: the height of a line, ascent to descent; Inter's
// em is 1 / 1.21 of it.
#pragma once

namespace ui::theme
{
    struct SizeInput
    {
        float viewH = 720.0f;     // the safe area's height, UI coordinates
        float dpi = 160.0f;       // UI coordinates per inch (platform::UiScreen)
        bool touchDevice = false; // a phone or tablet
        int scalePct = 100;       // ui.scale: 50..300 %
        float px = 1.0f;          // one screen pixel in UI coordinates
    };
    struct Sizes
    {
        float body = 16.0f, small = 13.0f, title = 20.0f; // UI coordinates, whole screen pixels
        float scale = 1.0f;                               // ui.scale as a factor
    };
    // 100 %: the size that fits the screen. A phone or tablet 2.25 mm a line (never under 1/60 of its height), a computer
    // 1/58 of the window's height, at least 15 points.
    float referenceBody(const SizeInput &in);
    // referenceBody() times ui.scale (50..300 %, anything else counts as 100 %), then between 8 and 1/13 of the height
    // (a few rows always fit), rounded to whole pixels.
    Sizes chooseSizes(const SizeInput &in);
}
