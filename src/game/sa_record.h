// [sa] Gameplay recording (F10, docs/RECORDING.md): the window as shown - the game, HUD, menus and overlays - and the
// sound as heard, written to an MP4 (H.264 video, AAC audio) in <data folder>/recordings/ (record.dir in sa.ini or
// SA_RECORD_DIR for another folder). Started and stopped by hand only (the key or `record start|stop`): nothing is
// kept or read back while it is off.
//
// While recording: the picture is drawn into a target of its own once per video frame and copied out asynchronously
// (the GPU's copy is collected a frame or two later), the sound is taken from the output mix through a lock-free
// ring, and a worker thread encodes both - on macOS with AVFoundation (the system's hardware H.264 and AAC encoders),
// elsewhere through an ffmpeg program found on the PATH. A red dot with the time and size shows on screen and is left
// out of the video. Nothing leaves the machine; no microphone or other input device is opened.
#pragma once

#include <filesystem>
#include <string>

namespace gtasa::record
{
    // F2: Keyboard & mouse > Menus > Record video (controls.record_key); Recording page (record.*).
    void registerSettings();
    // Main thread, before the control channel starts: the frame hook, the audio tap and the `record` command.
    // dataDir: the game's data folder (recordings/ goes there unless record.dir / SA_RECORD_DIR say otherwise).
    void install(const std::filesystem::path &dataDir);
    // Main thread, each host frame inside the UI frame: the key, the indicator, toasts.
    void frame();
    // Main thread, as the game ends: a recording in progress is finished (its file closed properly).
    void shutdown();
    // Main thread: one line on the recording - "not recording" or the file, how long it has run (the debug capture's marker.txt
    // tells the tester where in the video the moment was)
    std::string statusText();
}
