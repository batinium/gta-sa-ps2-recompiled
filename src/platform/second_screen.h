// [sa] A second display beside the game's window (docs/ANDROID.md "A second screen"): two-screen handhelds. This file is the part every
// platform shares: what the system's side says (a display is there, its window's surface came or went, a finger on it) and the
// Dear ImGui side (menus drawn there). The picture itself: render/second_screen.h; what is on it: ui/second_screen_page.h.
//
// The system's side: android/second_screen.cpp (SecondScreen.java's Presentation window), or tests: SA_SECOND_SCREEN=WxH[@dpi]
// stands for a display without a window (render/second_screen.h draws it into a texture), `screen2 plug|unplug` at run time.
//
// Without a second display nothing here runs: no thread, no memory, one relaxed load a frame.
#pragma once

#include "platform/platform.h"

#include <cstdint>

struct ImDrawList;

namespace platform::second
{
    // ---- the system's side (any thread) --------------------------------------------------------------------------
    struct Display
    {
        bool present = false;
        bool builtIn = false; // small enough to be a handheld's own second screen (Auto shows on these only, not on a TV)
        int width = 0, height = 0;
        float dpi = 160.0f;
    };
    void setDisplay(const Display &d);
    // The display's window has a surface: `window` (Android: ANativeWindow *, a reference handed over) or null (tests: no
    // window, the picture stays a texture). Its size in pixels.
    void surfaceReady(void *window, int width, int height, float dpi);
    // The surface goes away when this returns: waits until the renderer has let go of it (at most waitMs).
    void surfaceGone(int waitMs);
    void touch(int phase, uint64_t finger, float x, float y); // pixels of that display; phase 0 down, 1 move, 2 up, 3 cancel
    // How the window is asked for and put away (Android: SecondScreen.java), and a window reference given back
    struct Host
    {
        void (*show)(bool on) = nullptr;
        void (*release)(void *window) = nullptr;
    };
    void setHost(const Host &host);
    void installHost(); // the system's own, at start (Android; nothing elsewhere)

    // ---- the main thread -----------------------------------------------------------------------------------------
    Display secondDisplay();       // the newest word about the display
    bool displayPresent();   // one relaxed load
    void want(bool on);      // the settings' answer: the window is wanted (asked of the host when it changes)
    // The renderer, when surfaceChanged() (one relaxed load): lets go of the surface it has (released()), then takes the new
    // one (`valid` false: there is none). The reference on `window` is the taker's until released().
    struct Surface
    {
        bool valid = false;
        void *window = nullptr;
        int width = 0, height = 0;
        float dpi = 160.0f;
    };
    bool surfaceChanged();
    void released();
    Surface takeSurface();
    void setOutput(bool on, int width, int height, float dpi); // the renderer shows a picture there (or stopped)
    bool outputActive();                                       // a picture is shown there
    void size(int &width, int &height);
    // Before ImGui::NewFrame: the fingers on that display as Dear ImGui's touch pointer, in kOriginX coordinates.
    void feedTouches();
    bool secondFingerDown(); // one is on it (the main window's finger is not the pointer then)
    uint32_t secondTaps();   // fingers put down so far

    // ---- Dear ImGui ----------------------------------------------------------------------------------------------
    // One Dear ImGui context draws for both screens: the second one is a region of its coordinate space far right of the
    // window, (kOriginX, 0) .. + size. While a Scope lives the main viewport is that region, so every menu lays itself out
    // in it (GetMainViewport, theme::metrics, uiScreen, the touch sizes) and its clip rectangles keep it there: in the
    // window's draw data everything of it is clipped away, and the second screen draws the same data with its own origin.
    constexpr float kOriginX = 16384.0f;
    class Scope
    {
    public:
        explicit Scope(bool on = true); // off, or no second screen: does nothing
        ~Scope();
        Scope(const Scope &) = delete;
        Scope &operator=(const Scope &) = delete;

    private:
        bool m_on = false;
        float m_saved[10] = {};
    };
    bool inScope();
    UiScreen outputUiScreen(); // the second screen as the menus size themselves on it
    // The part of its width the menus have (pixels from its left edge); 0, 0: all of it
    void setMenuArea(float left, float right);
    // The menus' text size there for the player's Menu size (ui.scale, percent): a little larger, the screen lies lower and is all theirs
    int menuScale(int percent);
    float outputUiUnit();      // touch::uiUnit there
}
