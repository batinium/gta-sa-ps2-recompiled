// [sa] The second screen's picture (docs/ANDROID.md "A second screen"): a texture of the second display's size, drawn once a shown frame
// (a background, the game's HUD, the menus drawn inside platform::second::Scope) and handed to the device's second output
// (rhi.h showSecondOutput), which never waits. presenter.cpp calls sync / draw / show; nothing happens without a display.
// Without a window for it (SA_SECOND_SCREEN, or a renderer that has no second output in a test) the texture is all there is:
// `screen2 shot FILE` reads it.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rhi
{
    class Texture;
}

namespace present::second
{
    // The renderer can show one: Vulkan on Android; or a test display (any renderer, the texture only).
    bool supported();
    // What is drawn under the menus, outside a pass, over a cleared texture. Main thread.
    using Under = void (*)(rhi::Texture &target);
    // `whole`, asked before each picture but a display's first: false keeps the last one there for this frame. Its owner sets the limit.
    void setUnder(Under under, bool (*whole)());
    // The least time between two pictures: 16 ms with a menu up (fingers), 33 ms for the HUD alone.
    void setPeriodMs(double ms);
    // The output failed and was closed (the window lost): how often; the game's side asks for a new window (ui/second_screen_page.cpp).
    uint32_t lostCount();

    void syncOutput();  // before the frame's UI: opens, closes
    void drawOutput();  // after the window's picture, before its present
    void showOutput();  // after it
    void closeOutput(); // the renderer ends

    struct Stats
    {
        uint64_t drawn = 0, shown = 0, skipped = 0, opened = 0;
        double drawMs = 0.0, showMs = 0.0; // CPU time of all of them
    };
    Stats outputStats();
    bool readOutput(std::vector<uint8_t> &rgb, int &width, int &height); // the texture (tests); waits for the GPU
}
