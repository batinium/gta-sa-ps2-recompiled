// The "Report a problem" panel's model (docs/LAUNCHER.md "Report a problem", docs/REPORTING.md): what a report could hold,
// what the person ticked, how that becomes tools/report.py's command line (a computer) or the C++ bundle's items (a phone,
// which has no Python), the short summary for pasting into a chat, and the made report's description. Nothing here uploads:
// the report is a zip on the disk, and the person decides where it goes.
//
// No screens, no App besides foldersOf(): the test (tools/launcher_report_check.py, GTASALauncher --report-test) and the
// panel (screens/report.cpp) use the same calls.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace launcher
{
    class App;
}

namespace launcher::report
{
    namespace fs = std::filesystem;

    constexpr int kShots = 6;           // screenshots offered (the newest)
    constexpr int kRecordings = 3;      // recordings listed (the newest)
    constexpr int kGameLogs = 3;        // run logs in a report
    constexpr int kTaskLogs = 5;        // the launcher's task logs in a report
    constexpr uint64_t kBigRecording = 50ull << 20; // the panel warns above this
    constexpr uint64_t kInZipRecording = 200ull << 20; // above this a recording is never put into the zip: it goes by itself

    // where everything is (App's folders; a test fills them by hand)
    struct Folders
    {
        fs::path root;        // the source: tools/ is in it (a computer)
        fs::path build;       // launcher.ini, build_info.json
        fs::path settings;    // the game's settings file (sa.ini)
        fs::path logs, crashes, captures, screenshots, recordings, taskLogs, mods, memoryCard, reports;
        std::string version, titleId;  // the installed release and currently selected title
    };
    Folders foldersOf(const App &app);

    struct File
    {
        fs::path path;
        std::string name;
        uint64_t bytes = 0;
        double when = 0; // unix time
        bool on = false;
    };

    struct Plan
    {
        // the checklist (the group switches)
        bool gameLogs = true, taskLogs = true, crashes = true, device = true, settings = true, mods = true;
        bool saves = false; // explicit
        std::vector<File> screenshots;  // the newest kShots; .on = ticked
        std::vector<File> recordings;   // the newest kRecordings; none ticked at first
        int recording = -1;             // the chosen one (index), -1 none
        bool recordingSeparate = false; // not in the zip: shared as a file of its own next to it
        std::string notes;              // "What happened?"

        // what each group holds now (the checklist shows it): file counts and bytes
        int nGameLogs = 0, nTaskLogs = 0;
        uint64_t bGameLogs = 0, bTaskLogs = 0, bCrash = 0, bDevice = 0, bSettings = 0, bMods = 0, bSaves = 0;
        std::string crashName; // the newest crash / freeze report or F9 capture, "" when none

        int selectedShots() const;
        uint64_t shotBytes() const;
        const File *chosenRecording() const { return recording >= 0 && recording < int(recordings.size()) ? &recordings[size_t(recording)] : nullptr; }
        // the zip's size to expect (the texts are cut to their last 2 MB each; pictures and a recording whole)
        uint64_t estimate() const;
    };

    // reads the folders: a plan with the defaults, and every group's numbers
    Plan scan(const Folders &f);
    // reads them again, keeping what was ticked (matched by path) and the notes
    void rescan(Plan &plan, const Folders &f);

    // tools/report.py's arguments for the plan (after "report.py"): --no-logs, --screenshot FILE, --recording FILE, --notes
    // FILE ... `out` empty: its default place. `notesFile` is written by the caller (empty: no notes)
    std::vector<std::string> pythonArgs(const Plan &plan, const fs::path &notesFile, const fs::path &out);
    // the notes as a file (<reports>/.notes-<time>.txt); returns its path, "" when there are none or it can't be written
    fs::path writeNotes(const Plan &plan, const Folders &f);

    // the one-line summary to paste: version, commit, OS, device, GPU and driver, the last error. Scrubbed.
    std::string summary(const Folders &f);
    // the newest crash / freeze report or F9 capture folder (what tools/bugreport.py newest_report picks); empty: none
    fs::path newestReportFolder(const Folders &f);

    // ---- the C++ report (a phone has no Python; a computer can ask for it with --native-report, for tests) ----------------
    struct Result
    {
        bool ok = false;
        std::string error;
        fs::path path;
        uint64_t size = 0;
        std::vector<std::pair<std::string, uint64_t>> files; // the zip's entries and their sizes
        std::vector<std::string> notes;                      // what was cut or left out
        std::vector<std::string> inIt, notInIt;              // in words
        std::string summary;
        bool withSaves = false;
        std::vector<fs::path> separate; // files to share next to the zip (a recording of its own)
    };
    // makes <reports>/report-<time>.zip (or `out`), scrubbed like tools/bugreport.py
    Result make(const Plan &plan, const Folders &f, const fs::path &out = {});
    // the result as tools/report.py prints it (the JSON the Report dialog reads)
    std::string resultJson(const Result &r);

    // make() on a thread of its own, polled by the panel
    class Job
    {
    public:
        ~Job();
        bool start(const Plan &plan, const Folders &f);
        bool running() const;
        bool finished() const; // done, and not yet taken
        Result take();         // joins; the result
    private:
        struct Impl;
        Impl *m = nullptr;
    };

    // sizes for the checklist: "12 KB", "3.4 MB"
    std::string sizeText(uint64_t bytes);
    // "2026-11-24 14:03" in this computer's time zone
    std::string whenText(double unixTime);
    // The trusted shared issue editor, else the selected public project's editor when available.
    std::string issueUrl(const App &app);
    // a URL the panel may open: only pages on https://github.com/
    bool urlAllowed(const std::string &url);
}
