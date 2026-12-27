// [sa] What the mission script draws itself: the texts of DISPLAY_TEXT and the script's menus, its sprites and rectangles (the
// result screens of the driving, flying, bike and boat schools, the gym, pool, the arcade games ...). sa_hud.cpp tells the HUD's
// elements by their place on the PS2 screen, glyph by glyph, and moves each to the edge it is near: a script text that crossed
// such a line was torn ("new certificate awar    ded", "10    0%"), and a button symbol in the minimap's place went to the left edge. The game thread notes here where the script's items are and
// the classifier leaves them where the script put them, as one picture in the middle. The mission's timer and counters (labels,
// values, bars) are noted the same way and go to the right edge as one block, under the money ("S    IGNAL" was torn, the line
// above it stayed in the middle). SA_HUD_SCRIPT=0 / `hud script 0`: as before.
//
// The same for the texts the HUD itself draws, told by the function that prints them: subtitles, "mission passed", busted / wasted, the
// garages' messages (Pay 'n' Spray), the odd jobs', pickups' prices, the radio station: each stays whole about the middle ("RESPRAY IS
// COMPLEMENTA          RY"). The names of the area, the vehicle and the mission end at the right edge as the money does (sa_hud.cpp
// places them clear of the touch controls). SA_HUD_TEXTS=0 / `hud texts 0`: by place, as before.
// Clock, money, ammo, stars, the help box and the stats box: not touched.
#pragma once

#include "ui/rect.h"

#include <cstdint>

class PS2Runtime;

namespace gtasa::hudscript
{
    void install(PS2Runtime &runtime);
    void keepWhole(bool on);
    void keepTexts(bool on); // SA_HUD_TEXTS
    // [sa] ARCADE: the script's own screens (the arcade machines, the betting shop, the schools' television) keep to the 4:3 frame of the PS2's
    // screen: their 640 wide backgrounds are squeezed with the rest, what reaches past the frame is cut, beside it is black
    // (sa_hud.cpp, GSHwAnchorFrame). SA_HUD_FRAME=0 / `hud frame 0`: backgrounds as wide as the window, pieces beside the picture.
    void keepScriptFrame(bool on);
    bool framesKept();
    // which corners of the 640x448 screen the rectangle left, top, right, bottom reaches (bits 0..3; turned round: a mirrored sprite)
    inline int cornersCovered(const float (&b)[4])
    {
        constexpr float kNear = 8.0f;
        const float l = b[0] < b[2] ? b[0] : b[2], r = b[0] < b[2] ? b[2] : b[0], t = b[1] < b[3] ? b[1] : b[3], d = b[1] < b[3] ? b[3] : b[1];
        const bool left = l <= kNear && r > kNear, right = r >= 640.0f - kNear && l < 640.0f - kNear, top = t <= kNear && d > kNear, low = d >= 448.0f - kNear && t < 448.0f - kNear;
        return (left && top ? 1 : 0) | (right && top ? 2 : 0) | (left && low ? 4 : 0) | (right && low ? 8 : 0);
    }
    enum class Owner : uint8_t
    {
        None,
        Screen,  // a text, menu, sprite or rectangle of the script
        Counter, // the mission's timer and counters
        TextTop, // a text of the HUD, whole about the middle: in the picture's upper part, in its middle, or at its foot
        TextMiddle,
        TextBottom,
        AreaName, // the names at the lower right
        VehicleName,
        MissionTitle,
    };
    constexpr int kNames = 3;
    inline bool isName(Owner o) { return o >= Owner::AreaName; }
    inline bool isHudText(Owner o) { return o >= Owner::TextTop; }
    inline int nameIndex(Owner o) { return static_cast<int>(o) - static_cast<int>(Owner::AreaName); }
    // Where the name was last printed, all its lines (the PS2's 640x448 pixels; not valid(): never). Any thread.
    ui::Rect nameBox(int name);
    // The renderer's thread: whose the primitive is (count x,y pairs, the PS2's 640x448 pixels).
    // plain: a rectangle without a picture, which can be the background the script asked for behind its text.
    Owner ownerOf(const float *xy, uint32_t count, bool text, bool plain = false);
}
