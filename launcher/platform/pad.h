// [shared] All launcher entry points. Directions move focus (list arrows in the picker),
// A activates, B goes back, LB / RB walk every focusable control in draw order.
// Native Windows XInput, Linux evdev, macOS GameController or SDL3 gamepads.
#pragma once

#include <string>

namespace platform::pad
{
    enum Button : unsigned
    {
        kUp = 1, kDown = 2, kLeft = 4, kRight = 8, kA = 16, kB = 32, kPrevious = 64, kNext = 128
    };

    unsigned stickButtons(float x, float y);

    // every connected pad's buttons together (the same press seen on a pad and on Steam's copy of it is one)
    unsigned heldButtons(double now);

    // once per turn of the main loop, after the events: this turn's presses go into platform::input, held directions repeat.
    // In a list, up/down select, left goes up a folder, right pages down. Release held buttons after focus changes.
    void feedPads(double now, bool listen, bool list);
    void feedPads(unsigned buttons, double now, bool listen, bool list); // the same with given buttons (tests)
    // tests, hidden runs only: "a@1.5,down@2,quit@4": a button at a time in seconds, quit closes the window,
    // for "play" playTestScript says true
    void setTestScript(const std::string &text);
    bool playTestScript(double seconds);
    // after the frame that saw them
    void endPadFrame();
}
