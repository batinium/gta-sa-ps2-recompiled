// [sa] Bug capture (F9, docs/CONTROLS.md "Bug capture"): one key press saves the frames around the moment and the game's
// state, for a bug report.
//
// <captures folder>/<YYYYmmdd-HHMMSS>/ gets
//   frame_NNN.png   the frames shown just before the press (a ring kept on the GPU) and the ones after it, one per game
//                   frame, as on screen (HUD, menus and overlays included), at most bugshot.width wide; a frame
//                   identical to the one before it gets no file
//   frames.txt      which frame is which (before / after the press, ms from the press, size, repeats)
//   state.txt       position, area, clock, player ped / vehicle, pools and heap (`limits`), timing and perf,
//                   CLEO / Lua / mods, settings that differ from their defaults, SA_ / PS2X_ environment, build, log tail
// The PNGs and state.txt are written on a thread of their own; a press while one is being written is ignored. A toast
// says where it went.
#pragma once

#include <functional>
#include <string>

namespace gtasa::bugshot
{
    // [sa] For the crash / freeze bundles (sa_diag.h). Any thread: the next host frame saves the frames the ring holds
    // (none after the request) and state.txt into `dir` (made beforehand), headed by `reason`; `done` gets
    // "ok <dir> ..." when written, or "error ..." at once when a capture is being written. Nothing happens while the
    // main thread does not draw (the caller waits with a timeout and falls back to stateText).
    void captureInto(const std::string &dir, const std::string &reason, std::function<void(const std::string &)> done);
    // Any thread: state.txt's text without the control-command answers (they need the main / game thread).
    std::string stateText(const std::string &reason);
    // The captures folder (SA_BUGSHOT_DIR or captures/ next to sa.ini).
    std::string capturesFolder();
    // Host frames that showed a new game frame so far (any thread; the freeze watchdog).
    unsigned long long presentedFrames();

    // Main thread, early in main(): the stderr line ring for the log tail (SA_BUGSHOT_LOG=0: none).
    void installLog();
    // Main thread, before the control channel starts: the frame hook and the `bugshot` control command.
    void install();
    // F2: Keyboard & mouse > Menus > Bug capture (controls.bugshot_key); Expert > Bug capture (bugshot.*).
    void registerSettings();
    // Main thread, each host frame inside the UI frame: the key.
    void frame();
    // [sa] Main thread: the folder of the last capture this run (the key, the Debug button, Capture now) and how long ago, "" before one.
    // The report page (F5 > Tools) bundles it instead of capturing again while it is fresh.
    std::string lastCapture(double &ageSeconds);
    // [sa] The debug capture (game/sa_debugcap.h): a press as the key does it, answered when the folder is written. Main thread.
    // `done` gets the folder ("<captures>/<stamp>") on success, "" with `error` set when a capture is already being written or
    // the folder can't be made; it runs on the writer's thread, or at once. Returns false when `done` was called at once.
    bool captureNow(std::function<void(const std::string &folder, const std::string &error)> done);
}
