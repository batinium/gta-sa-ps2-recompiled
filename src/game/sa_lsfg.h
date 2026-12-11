// [sa] Lossless Scaling frame generation, the player's side (Display > Frame generation; docs/ANDROID.md "Frame generation (LSFG)"):
// the switch, the multiplier and the flow resolution as settings, the player's own Lossless.dll kept in <sa.ini's folder>/lsfg
// (src/util/lsfg_store.h, also used by the launcher), its status, and the hand-over to the Vulkan present (platform::setFrameGen /
// setFrameGenDll). Nothing of Lossless Scaling is shipped. Built where the Vulkan backend has LSFG (SA_HAVE_LSFG); elsewhere
// every call here does nothing.
#pragma once

namespace gtasa::lsfg
{
    void registerSettings();
    // Main thread, each host frame: the picked file's result, and the DLL's place handed to the renderer once it is there
    void frame();
    // display.frame_interp changed (two in-between mechanisms must not run at once: frame generation goes off)
    void onFrameInterp(bool on);
    // [sa] the base frame rate guard (display.framegen_min_fps) paused / resumed frame generation: the switch is handed over again.
    // LSFG's frame cap already counts the game's own (real) frames (the host pacing); its output is held to the refresh by the
    // Vulkan present (framegen.cpp: no more pictures than refreshes in a game frame's interval)
    void reapply();
}
