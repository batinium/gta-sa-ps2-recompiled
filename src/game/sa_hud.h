// [sa] The game's HUD as the renderer sees it (cycle B2). The HUD, text and menus are PATH1 draws of two VU1 programs
// (0xa2f3 RenderWare Im2D: sprites, icons, radar, bars; 0xcb88 CFont text). A classifier named after the GS state and the
// 4:3 position sorts each primitive into an element (radar, weapon icon, bars, clock / ammo, money, wanted stars, text,
// crosshair), which gives
//  - the "Screen edges" HUD layout: in a wider picture each element sits at the screen edge it is near (squeezed back to
//    its 4:3 shape), instead of the whole HUD in the middle;
//  - hiding: any element, or the whole in-game HUD (screenshots, video). Menus (frames without 3D) are never hidden.
// The classifier is only installed while one of these is on; SA_HUD_CLASSIFY=0 switches the whole thing off (the renderer
// then keeps its far-plane / ZTST heuristic as before B2). Environment: SA_HUD_HIDE=radar,weapon,health,money,wanted,
// clock,text,crosshair,all (list), SA_HUD_LOG=n (log the next n classified primitives), SA_HUD_COOP=0 (player 2's HUD block
// of the two-player mode and the "$" of large amounts of money not taken into the top-right cluster, as before). Control
// channel: "hud ...".
#pragma once

#include <cstdint>

namespace gtasa::hud
{
    // Main thread, at start: the environment, the "hud" control command.
    void install();
    // display.hud: 0 keep 4:3, 1 stretch, 2 screen edges.
    void setLayout(int layout);
    // display.hud_show: 0 hides the whole in-game HUD.
    void setShow(bool show);
    // [sa] HUD layout (sa_hudplace.h). display.hud_layout: 0 Auto (Mobile while touch controls are on the screen, else PS2),
    // 1 PS2 (SA's places), 2 Mobile (the radar top right, the rest beside it). display.radar / display.hud_<block>: a block's
    // corner (hudplace::Corner; 0: the preset's). Blocks off their PS2 place keep clear of each other, of the touch controls
    // and their top row, of the HUD's texts and of the safe area. `hud place` tells where they are. SA_HUD_LAYOUT=0: never
    // moved. Any thread.
    void setLayoutPreset(int preset);
    void setBlockCorner(int block, int corner);
    // display.hud_corner_edges (SA_HUD_CORNER_EDGES): with HUD Keep 4:3 in a picture that is not 4:3, a corner chosen by hand
    // (not the layout preset's) is a corner of the whole picture; off: of the 4:3 area in the middle.
    void setCornerEdges(bool on);
    // The HUD squeeze across and down (main.cpp applyAspect, as given to gsHwSetHudSqueeze / gsHwSetHudSqueezeVertical).
    void setSqueeze(float across, float down);
    // Main thread, every host frame: Auto's choice and the placement (recomputed only when the screen or the controls change).
    void frame();
    // [sa] Lua HUD drawing (sa_lua_hud.cpp) follows the same layout and hide switch. Any thread.
    int layout();
    bool hudShown();
}
