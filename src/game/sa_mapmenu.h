// [sa] The pause menu's map screen (Map page, after Cross: the zoomed map with the crosshair) with the mouse, the keyboard,
// a gamepad and touch (docs/CONTROLS.md "Map screen").
//
// The PS2 game already does everything: the pad's D-pad / left stick moves the crosshair (the view follows), L2 / R2 zoom in /
// out, Circle sets or removes the marker (the waypoint, a coordinate blip with sprite 41) at the crosshair, Cross shows the
// legend, R1 the blip menu, Triangle goes back. This layer only makes those buttons reachable from a PC: the wheel and Q / E
// zoom, Ctrl / C set the marker, B or the right mouse button is R1, and the mouse points: a click puts the crosshair where it
// is and sets (or removes, on the marker itself) the marker, a drag pans the map, the middle button toggles the legend. A touch
// is a mouse for the platform, so a tap and a drag do the same.
//
// The state is read from guest RAM (SLUS_209.46 v1.03, found by memory diffs in hidden runs): the zoom, view origin and
// crosshair of the map screen at 0x6FF9B0.. and the flag "the map screen is up" at 0x6FF9C4.
// SA_MAPMENU=0: none of this (the pad passes through as before).
#pragma once

#include "core/input/picture_mouse.h"

#include <cstdint>

namespace gtasa::mapmenu
{
    // The pad mapper in the menu context (game thread, once per pad poll). `keyDown` asks the keyboard / mouse state (it is
    // the controls' ps2control::keyDown, so the control channel's injected keys count). Returns true while the map screen
    // is up (the caller then skips the keys it would map for other pages).
    bool apply(uint8_t *ram, uint16_t &btns, float &lx, float &ly, bool (*keyDown)(int));

    // The map key (controls.map_key, M): from play it opens the pause menu and its zoomed map, pressed again it closes the
    // menu. `held` is the key this pad poll, `canOpen` false while the menu may not be opened (a boot movie). Call once per
    // pad poll after the menu keys; it presses Start / Cross / Triangle in `btns` (active low).
    void hotkey(const uint8_t *ram, uint16_t &btns, bool held, bool canOpen);

    // Where the mouse is in the game's 640 x 448 menu picture: the real one, or what `mapmouse` pretends (hidden runs). The map
    // screen and the other pages of the menu (sa_menumouse.h) both ask it.
    core::picturemouse::Pointer pointer();

    // The marker the player set on the map (a coordinate blip with the waypoint sprite): its x, y in world units.
    bool waypoint(const uint8_t *ram, float &x, float &y);

    // Control-channel commands: `map` (state), `mapmouse X Y [buttons]` (a pointer in the game's 640x448 picture for hidden
    // runs: left 1, right 2, middle 4; no arguments hands the pointer back to the real mouse).
    void install();
}
