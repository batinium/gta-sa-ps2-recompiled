// [sa] The game's side of the on-screen touch controls (src/platform/touch, docs/CONTROLS.md "Touch controls"): the
// controls context they follow, the settings page (Settings > Touch controls), and the control channel's `touch`
// command (synthetic touches for hidden test runs). Every platform: Android, iOS, desktop touchscreens.
#pragma once

#include <filesystem>

class PS2Runtime;

namespace gtasa::touchui
{
    // Main thread, before settings::load(): the Touch controls page.
    void registerSettings();
    // Main thread, after settings::applyAll(): where the player's layout file is kept; `keep`: a test run (never written).
    void start(const std::filesystem::path &dataDir, bool keep);
    // Main thread, before runtime.run(): the `touch` command.
    void install(PS2Runtime &runtime);
    // Main thread, once per host frame (the UI hook): the game's controls context and menus to the controls.
    void frame();
}
