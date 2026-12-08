// [sa] The 3D view in a picture wider or narrower than 4:3 (Hor+ / Vert+), see sa_display.cpp.
#pragma once

class PS2Runtime;

namespace gtasa::display
{
    void install(PS2Runtime &runtime); // SA_HORPLUS=0: off (the game's own view, stretched); `horplus 0|1` live

    // How much the view in force is wider (sx >= 1) / taller (sy <= 1) than the game's own 4:3 view: the picture's
    // half extents are tan(fov / 2) * sx across and tan(fov / 2) / (CDraw aspect * sy) down. 1, 1 when off or at 4:3.
    void viewScale(float &sx, float &sy);
}
