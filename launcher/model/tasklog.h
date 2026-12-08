// The log of every task the launcher runs (a build, the Android setup, a pack, an install, the report...): the tool's
// whole output, both streams in the order they came, written line by line to <data home>/logs/launcher/task-<name>-<time>.log
// as the task runs (each line is flushed, so a crash or a kill keeps what was printed). A header says what was run and
// where; a last line says how it ended. The newest 20 are kept. The Task screen's "Copy log" and "Show the log file", the
// Logs sheet and tools/report.py read these files. Nothing here is uploaded.
#pragma once

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace launcher::tasklog
{
    constexpr int kKeep = 20;       // the newest logs kept
    constexpr int kCopyLines = 200; // what "Copy log" puts on the clipboard

    class Log
    {
    public:
        // creates the file (and the folder; end() removes the oldest beyond kKeep). `header`: more "Key: value" lines (versions).
        // False when the folder can't be written: the task runs the same, with no log.
        bool open(const std::filesystem::path &dir, const std::string &kind, const std::string &title, const std::string &command,
                  const std::vector<std::string> &envKeys, const std::string &header);
        bool isOpen() const { return m_file.is_open(); }
        void line(const std::string &text);  // one line of the tool's output, flushed
        void event(const std::string &text); // something the launcher did or decided: "[launcher] ..."
        // the last line: how it ended. Later lines are ignored.
        void end(int exitCode, double seconds, const std::string &result);
        // closes and deletes the file: a quiet question that went well (the list of mods, the phone's status...) would
        // otherwise push the log of a failed build out of the newest 20
        void discard();
        const std::filesystem::path &path() const { return m_path; }

    private:
        std::ofstream m_file;
        std::filesystem::path m_path, m_dir;
        bool m_ended = false;
    };

    struct Entry
    {
        std::filesystem::path path;
        std::string name;   // the file name
        std::string kind;   // the task's kind (android_pack, ios_build...), from the name
        std::string when;   // "2026-11-24 14:03:55"
        std::string result; // the "Result:" line, or empty (still running, or the launcher was killed)
        double time = 0;
    };

    // newest first
    std::vector<Entry> list(const std::filesystem::path &dir);
    // the last `lines` lines of a file
    std::string tail(const std::filesystem::path &path, int lines);
    // text meant to be shared: the home folder is ~, the user name <user>, device serials and ids <device>, tokens and
    // passwords <redacted>. (tools/report.py scrubs the same way for the report zip.)
    std::string scrub(const std::string &text);
    // only the home folder as ~ (the command line in a log's header)
    std::string homeAsTilde(std::string text);
    // `a b "c d"`: arguments with spaces quoted
    std::string commandText(const std::vector<std::string> &argv);
}
