// [sa] The game's HUD on a second screen (docs/ANDROID.md "A second screen"): the GS renderer (gs_hw.cpp) keeps the HUD primitives the
// classifier names for it (gsHwSetHudClassifier, gsHwSetHudClassifierEx) out of the picture and draws them, at any size, into a render target asked for here.
// Declared outside the runtime's include folder on purpose: that folder is what the game packs compile against.
// Off (the default): one relaxed load per classified primitive, nothing kept.
#pragma once

#include <cstdint>

namespace rhi
{
    class Texture;
}

namespace gs_hud_second
{
    // The parts of the HUD, by a number the game gives them: 1 .. kParts - 1 (ui/second_screen_page.h: a part's place in its list + 1)
    constexpr int None = 0, kParts = 17;
    // Where a part goes: PS2 pixel (px, py) (640 x 448) lands on target pixel (x, y), a PS2 pixel is kx x ky target pixels.
    struct Place
    {
        float px = 0.0f, py = 0.0f, x = 0.0f, y = 0.0f, kx = 0.0f, ky = 0.0f; // kx 0: the part is not drawn
    };

    void setOn(bool on); // any thread
    bool on();
    // The classifier's answer for the primitive it is asked about, read (and cleared) by the renderer on the same thread.
    void setPart(int part);
    int takePart();
    // Main thread: the newest shown frame had such primitives (no: a menu, a cutscene, a loading screen, HUD off).
    bool available();
    // Main thread, outside a pass: over what `target` holds. False: nothing to draw.
    bool draw(rhi::Texture &target, const Place (&places)[kParts]);
    uint32_t partsDrawn(); // main thread: the parts it had, bit = part
    uint32_t drawn(); // primitives' vertices of the newest frame (checks)
}
