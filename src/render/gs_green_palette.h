// [bully] A picture's green drawn through a palette as one pass of the GS renderer (gs_hw.cpp, greenPalette): Bully's black and white
// photo camera. For the game that needs it; off (the default) the renderer looks for nothing: one relaxed load per texture and per draw.
// Declared outside the runtime's include folder on purpose: that folder is what the game packs compile against.
#pragma once

namespace gs_green_palette
{
    void setOn(bool on); // any thread
    // the blend after a sheet that drew only the picture's alpha goes by that alpha (gs_hw.cpp, noteAlphaSheet): the tired player's blur
    void setAlphaSheet(bool on); // any thread
}
