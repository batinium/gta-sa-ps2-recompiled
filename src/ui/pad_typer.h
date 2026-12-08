// [sa] Typing with a gamepad, which has no keyboard: Left / Right walk through a row of characters, Up / Down jump between its four
// sets (letters, capitals, digits, signs), Cross adds, Circle erases, Square adds a blank, Triangle is a toggle the caller names,
// Start is done, Select cancels. Shared by the text form (ui/text_form.h) and the Mod Bay card page's search / path prompt.
#pragma once

#include "platform/platform.h"

struct ImDrawList;
struct ImFont;

namespace ui::padtype
{
    // The pad's own buttons: raw edges with auto-repeat (the menus read them this way, not through the key tracker).
    struct Buttons
    {
        bool now[platform::GAMEPAD_BUTTON_COUNT] = {}, prev[platform::GAMEPAD_BUTTON_COUNT] = {};
        double next[platform::GAMEPAD_BUTTON_COUNT] = {};
        double t = 0.0;
        void begin(); // once per frame
        bool edge(platform::GamepadButton b) const { return now[b] && !prev[b]; }
        bool repeat(platform::GamepadButton b);
    };
    struct Out
    {
        char add = 0;
        bool back = false, done = false, cancel = false, toggle = false;
    };
    struct Typer
    {
        int set = 0, pos = 0;
        static const char *chars(int s);
        int len() const;
        char cur() const;
        Out update(Buttons &pad);
    };
    // A pad is in use and has no keyboard: typing goes through the picker.
    bool padActive();
    // The picker: a row of characters around the chosen one and its button hints; ends at yBottom, width w.
    void draw(const Typer &typer, ImDrawList *dl, ImFont *font, float fs, float x, float yBottom, float w, bool pathPrompt);
}
