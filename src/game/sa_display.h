// [sa] The 3D view in a picture wider or narrower than 4:3 (Hor+ / Vert+), see sa_display.cpp.
#pragma once

class PS2Runtime;

namespace gtasa::display
{
    void install(PS2Runtime &runtime); // SA_HORPLUS=0: off (the game's own view, stretched); `horplus 0|1` live
    void setCutsceneBars(bool on);     // display.cutscene_bars: false leaves out the black bars of cutscenes. Any thread

    // How much the view in force is wider / taller than the game's own 4:3 view: core::rw::widescreen::viewScale
    // (core/rw/widescreen.h), which keeps it since core step 6.
}
