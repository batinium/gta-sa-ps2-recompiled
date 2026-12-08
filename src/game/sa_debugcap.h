// [sa] The Debug capture (docs/DEBUGGING.md): one press - the touch controls' corner Debug button, Settings > Expert > Debug
// capture > Capture now, or the `debugcap now` command - saves what a tester needs to report a problem on a phone, where F9
// does not exist:
//
//   <captures>/<stamp>/           the bug capture (game/sa_bugshot.h): the frames from just before and after the press,
//                                 state.txt (position, pools, mods, settings, the device report and the log's end),
//                                 frames.txt, plus device.json (src/debug/device_info.h), log.txt (the last 4000 lines of
//                                 this run) and marker.txt (when, and where in a recording in progress the moment is)
//   <captures>/debug-<stamp>.zip  all of it with sa.ini and the run log's end in one zip, scrubbed of the user's name, home
//                                 folder, disc path, e-mail addresses and phone file locations (src/debug/bundle.h; the
//                                 same rules as tools/bugreport.py), at most 64 MB, the pictures left out first
//
// [sa] Report a problem (F5 > Tools, docs/REPORTING.md): the same bundle as the second half of one page - Capture now, What
// happened (category.txt in the zip: Picture glitch / Crash or freeze / Sound / Mod problem / Controls / Other, plus an optional
// note), Make the report (a capture of the last 5 minutes - the F9 key's, the Debug button's, or a new one - bundled), Show in
// folder / Share, Copy summary. The F9 key stays a direct action and never opens a screen.
//
// A toast says where it is and a small window offers Share (the system share sheet on a phone, the folder on a computer:
// platform/share.h) and Close. Nothing is uploaded. The button is hidden unless Expert > Debug capture > Debug button is on.
#pragma once

#include <string>

namespace gtasa::debugcap
{
    // Main thread, before settings::load(): Expert > Debug capture (the Debug button, Capture now, Share the last capture).
    void registerSettings();
    // Main thread, before the control channel starts: the `debugcap` command.
    void install();
    // Main thread, each host frame inside the UI frame: the button's request, finished captures, the window.
    void frame();

    // Start a capture (the button, the menu row): a toast says it is saving. A capture already under way is not doubled.
    void capture();
    // [sa] Report a problem, step 1: the bug capture's folder only (as F9 does it), no zip; the toast names the folder.
    void captureOnly();
    // [sa] Report a problem, step 3: the zip of the last capture when it is under 5 minutes old (F9's or step 1's), else of a new one.
    // The category and note are saved in the zip as category.txt.
    void makeReport();
    bool workInProgress(); // a capture or a zip is being made
    // [sa] the page's choices (main thread). category: 0 Picture glitch, 1 Crash or freeze, 2 Sound, 3 Mod problem, 4 Controls, 5 Other.
    inline constexpr int kCategories = 6;
    const char *reportCategoryName(int category);
    void setCategory(int category);
    int category();
    void setNote(const std::string &note); // at most 400 characters, one line
    // "Last capture: 12 s ago" / "No capture yet (F9 or Capture now)" / "Capturing ..." for the page
    std::string captureStatus();
    // what to paste into a report: the category, the note, the zip's name, the build
    std::string summaryText();
    // Share the last bundle through the system (a phone: its share sheet; a computer: the folder opens, the path is copied).
    void shareLast();
    bool popupOpen(); // the window is up: it takes the touches (the touch controls step aside)
    std::string lastBundle(); // the path of the last zip, "" when there is none
}
