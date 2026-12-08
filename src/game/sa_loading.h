// [sa] Loading screens: end them when the load is done instead of after the PS2's timed bar; SA_LOAD_LOG=1 time line
// (sa_loading.cpp).
#pragma once

class PS2Runtime;

namespace gtasa::loading
{
    // Main thread, after the ELF is loaded: hooks the loading screen's start / finish (and with SA_LOAD_LOG=1 the
    // CDSTREAM client for statistics), adds the `loadtime` control command.
    void install(PS2Runtime &runtime);

    // true (default): a loading screen ends as soon as the game has finished loading; false: the PS2's timed screen
    // (the bar fills over ~36 s at boot). Any thread; applies to the next loading screen end.
    void setFastLoadingScreens(bool on);
    bool fastLoadingScreens();

    // [sa] Any thread: a loading screen is up (the freeze watchdog waits; false before install).
    bool screenUp();

    // Host seconds since the process started (for load time lines in other modules).
    double secondsSinceStart();
}
