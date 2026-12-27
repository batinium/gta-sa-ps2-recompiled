// The second screen of a two-screen handheld (docs/ANDROID.md "A second screen"), every game: what it shows and the settings for it.
// The game's menus and, with none open, parts of its HUD over a row of buttons. The display and its window: platform/second_screen.h;
// its picture: render/second_screen.h; the HUD parts taken out of the main picture: render/gs_hud_second.h.
//
// A game hands in what it has (Game): its HUD parts, its buttons, the menus it draws there. How to add a game:
// docs/SHARED_CODE.md "The second screen in a game".
//
// No second display: frame() is one relaxed load, no part is taken, every menu and the HUD are where they always were.
#pragma once

#include "ui/second_screen_layout.h"

#include <cstdint>
#include <vector>

struct ImDrawList;

namespace ui::secondpage
{
    // A part of the HUD: one switch in the menu, one piece the game's classifier can tell
    struct Part
    {
        const char *key;   // display.second_show_<key>
        const char *label; // of its switch ("Minimap there")
        int group;         // parts of one group keep their arrangement; group 0 is the large one (the radar)
        Rect box;          // in the game's 640 x 448 picture as it draws it, with what reaches over the edges
    };
    // What a part is like now
    struct Now
    {
        Rect box;                         // Part::box, unless the game says otherwise
        float pixelAspect = kPixelAspect; // width / height of one of its pixels there (a HUD the game itself squeezes: more)
        bool shown = true;                // the game draws it now; false: its room is kept, so nothing else moves (an empty box keeps none)
    };
    struct Button
    {
        const char *key;        // display.second_button_<key>
        const char *label;      // of its switch ("Settings button")
        const char *text;       // on it
        const char *overlay;    // the menu it opens (ui/overlay_exit.h), or nullptr:
        void (*run)();          // what it does
        bool on;                // there by default
        bool (*there)();        // it can be offered now; nullptr: always
        bool (*lit)();          // drawn as switched on; nullptr: never
    };
    // The place of a part on the second screen, for a game that draws over it itself
    struct View
    {
        ImDrawList *list;
        Rect at;         // of the part's group, in Dear ImGui's coordinates
        Rect box;        // the same in the game's picture
        float kx, ky;    // screen pixels per PS2 pixel
        float x(float px) const { return at.l + (px - box.l) * kx; }
        float y(float py) const { return at.t + (py - box.t) * ky; }
    };
    struct Game
    {
        std::vector<Part> parts;             // 16 at most; a part's number is its place in here
        std::vector<Button> buttons;         // the first 8 that are switched on are drawn
        std::vector<const char *> overlays; // the menus drawn inside a platform::second::Scope(menusThere())
        void (*now)(int part, Now &now) = nullptr; // each frame while the HUD belongs there
        bool (*hudUp)() = nullptr;           // the HUD is one now, not a page, a film, a class; nullptr: always
        void (*taken)(uint32_t parts) = nullptr; // main thread, when it changes: the parts on the second screen, a bit each
        void (*drawOver)(int part, const View &view) = nullptr; // each frame a part is there: the host's own marks on it
    };

    // The buttons a game usually has: trainer, settings, multiplayer and achievements, there by default, and quick save, quick load and
    // screenshot, which the player can switch on. `trainerThere`, `savesThere`: Button::there of those, or nullptr
    std::vector<Button> usualButtons(bool (*trainerThere)(), void (*save)(), void (*load)(), bool (*savesThere)());

    void setGameParts(Game game);  // main thread, before registerSettings()
    void registerSettings();   // Display > Second screen: rows shown only while there is a second display
    void install();            // once at start: the test display SA_SECOND_SCREEN=WxH[@dpi], the `screen2` control command
    void frame();              // main thread, every host frame, before the HUD's placement and the menus
    bool menusThere();         // the menus are drawn on the second screen (a platform::second::Scope for them does something)

    // Any thread, one relaxed load: this part is on the other screen now, its place in the main picture is empty
    bool partThere(int part);
    // The game's HUD classifier, for a primitive of a part, in a frame with 3D: true, it goes to the second screen (answer
    // GSHwAnchorStretch); false, it stays in the picture.
    bool sendPart(int part);
}
