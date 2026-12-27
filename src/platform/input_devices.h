// Is there a touch screen on this computer? (A phone or tablet always has one: touch::touchPrimary().) For the settings menu, which lists the
// touch controls' groups only where a finger can use them.
#pragma once

namespace platform
{
    // Main thread. What the system says: a "no" can be wrong (a screen that reports itself only at the first touch), so never lock anything
    // away on it. Cheap enough for once a second, not for every frame.
    bool touchscreenPresent();
}
