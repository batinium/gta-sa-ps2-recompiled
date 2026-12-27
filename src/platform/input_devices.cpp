// See input_devices.h.
#include "platform/input_devices.h"

#include <SDL3/SDL.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace platform
{
    bool touchscreenPresent()
    {
#if defined(_WIN32)
        if (GetSystemMetrics(SM_MAXIMUMTOUCHES) > 0) // SDL lists a Windows touch screen only after its first touch
            return true;
#endif
        int count = 0;
        SDL_TouchID *ids = SDL_GetTouchDevices(&count);
        bool found = false;
        for (int i = 0; ids && i < count; ++i) // a trackpad is an indirect one
            found = found || (ids[i] != SDL_MOUSE_TOUCHID && ids[i] != SDL_PEN_TOUCHID && SDL_GetTouchDeviceType(ids[i]) == SDL_TOUCH_DEVICE_DIRECT);
        SDL_free(ids);
        return found;
    }
}
