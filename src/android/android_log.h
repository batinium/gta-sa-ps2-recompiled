// [android] Android has no console: stdout and stderr go nowhere. The port logs with std::fprintf(stderr, ...)
// everywhere (runtime, RHI, game), so both are piped into logcat under one tag instead (adb logcat -s sa).
#pragma once

#include <cstddef>

namespace sa_android
{
    // Once, at the start of main (SDL_main). Lines are sent as they end; a line longer than the buffer is split.
    void redirectStdioToLogcat(const char *tag);
    // [sa] Each finished line also goes to `hook` (the game's guest-fault check, diag::noteLogLine), on the pump's thread.
    void setLineHook(void (*hook)(const char *line, size_t n));
}
