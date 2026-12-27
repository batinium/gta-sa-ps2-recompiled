// [sa] The mouse in the game's own menus: the start menu, the pause menu and its pages, the slot lists and the yes / no cards
// (docs/CONTROLS.md "Menus with the mouse"). The big map has its own (sa_mapmenu.h).
//
// The front end only knows "next row", "previous row", Cross and Triangle, so the pointer does what a hand on the pad would:
// pointing at a row of the page chooses it (the game's own row number is set), a click presses Cross, the right button Triangle,
// the wheel moves up and down (left and right on a row that has a value, and on the tabs of the pause menu). A click on a tab
// of the pause menu steps to it with the D-pad, the way the game does it. The buttons never reach the game: in a menu the mouse
// is not captured, so they map to nothing else.
//
// Where things are comes from guest RAM (SLUS_209.46 v1.03, read off CMenuManager::UserInput and ::DrawStandardMenus): the
// screen table (kScreens: 12 items of 18 bytes with their x and y in the game's 640 x 448 picture), the screen, the row chosen,
// "page entered". The tabs' places are noted while the game prints their names.
// SA_MENU_MOUSE=0 (Settings > Controls > Mouse > Mouse in the game's menus): none of this.
#pragma once

#include "ps2_runtime.h"

#include <cstdint>

namespace gtasa::menumouse
{
    // The pad mapper in the menu context (game thread, once per pad poll; `btns` is active low). `keyDown` asks the keyboard /
    // mouse state like the other mappers (the control channel's injected keys count). Not on the map screen (sa_mapmenu.h).
    void apply(uint8_t *ram, uint16_t &btns, bool on, bool (*keyDown)(int));

    // Notes the tabs' places (a hook of the game's tab drawing and of CFont::PrintString) and adds the control command
    // `menumouse` (`menumouse` state, `menumouse rows`; hidden runs pretend the pointer with `mapmouse X Y [buttons]`).
    void install(PS2Runtime &runtime);
}
