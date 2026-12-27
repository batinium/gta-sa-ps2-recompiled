// Toasts: short messages at the right edge that fade out, the same card in every game.
#pragma once

#include <string>

namespace ui::toast
{
    constexpr float kSeconds = 3.0f;
    void show(const std::string &text, float seconds = kSeconds); // any thread
    // Main thread, inside the Dear ImGui frame. freeTop (optional): where the stack may begin when something of the game is in its place:
    // the first free y at or below `y` for a box of height `h` between x0 and x1. `h` is the newest notice's, with wholeStack all of theirs.
    void draw(float (*freeTop)(float x0, float x1, float y, float h) = nullptr, bool wholeStack = false);
    // The stack as drawn last (screen pixels), false when none is shown. Main thread.
    bool rect(float &l, float &t, float &r, float &b);
}
