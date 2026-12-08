// [sa] The pad navigation layer every menu reads (core and the act map: ui/pad_nav_core.h). Once per host frame (overlay::frame()) the
// pad - the real one, the touch controls' virtual one, and what the control channel injects - becomes the fourteen menu acts with edges
// and auto-repeat; F2, the keyboard map, the report page and the exit rules (ui/overlay_exit.h) read the same tracker, so a stick, a
// shoulder or a trigger means the same thing on every screen. The F5 menu gets the same acts through the pad mapping (game/sa_padlock.h)
// because it hides the pad from the game. ui.pad_nav (SA_PAD_NAV=0): the old per-menu pad maps (no stick, L1 / R1 = page).
// Control command: `padnav [state | press <acts> | hold <acts> | none]` with act names up down left right accept back alt more tabprev tabnext
// pageprev pagenext home close (hidden runs have no physical pad: this is how the tests drive every menu).
#pragma once

#include "ui/pad_nav_core.h"

#include <string>

namespace ui::padnav
{
    // Main thread, before settings::load(): ui.pad_nav.
    void registerSettings();
    // Main thread, before the control channel starts: the `padnav` command.
    void install();
    bool navOn();
    // Main thread, once per host frame (overlay::frame()): reads the pad and the injected acts into the shared tracker.
    void readFrame();
    // The shared tracker (the last frameBegin's edges). A menu uses edge() / down(), and repeat() for the cursor acts.
    Tracker &tracker();
    // The injected acts held / pressed at the last frameBegin (the F5 menu merges them with the pad mapping's).
    unsigned injected();
    // A Dear ImGui window that uses ImGui's own focus navigation (the report page): while it is open, call this every frame so the tracker's
    // acts reach ImGui as gamepad keys (D-pad / stick, Cross) and nav is on; `off()` when it closes. The pad then moves and enters its rows
    // the same way as in the other menus, and the control channel's `padnav` drives it in a hidden run.
    void feedImGui();
    void feedImGuiOff();
    // The pad as the platform layer reads it (nothing in a hidden run).
    Raw readPlatform();
    // The acts as words ("up,accept", "none"): the control command and the tests.
    std::string actsText(unsigned acts);
}
