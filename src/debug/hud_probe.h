// [bully] Where a game draws its HUD: the control command `hudprobe on|off|list` collects the boxes of the 2D draws the renderer's HUD
// classifier is asked about (gs_hw.h gsHwSetHudClassifierEx: the game's Im2D draws, in frames with 3D), in the guest's 640x448 units,
// and lists the most frequent ones (`hudprobe list l t r b`: only those inside that box, the biggest first, and their union). For a game that has no HUD layout yet (Bully): which blocks there are, where, and whether they
// reach the classifier at all. `hudprobe frame`: the last whole frame's draws in their order (what is the world's, where the HUD begins). It changes no draw. Not for a game that has its own classifier (San Andreas): `on` replaces it.
#pragma once

namespace core::debug::hudprobe
{
    void install(); // the command; nothing runs until `hudprobe on`
}
