// The mods' boot log: one text file per game start (<build>/logs/mods/boot-YYYYMMDD-HHMMSS.log) that says what the game was
// told to load (the enabled mods in load order, the archives waiting in the inbox) and, when the game ends, what it said
// about mods, scripts, faults and crashes and how it ended. For a game that dies or hangs at boot: the file to attach.
#pragma once

#include "json.h"

#include <filesystem>
#include <string>
#include <vector>

namespace launcher::modlog
{
    constexpr int kKeep = 20; // the newest launches kept

    struct Entry
    {
        std::filesystem::path path;
        std::string name;  // file name
        std::string when;  // "2026-11-24 14:03:55"
        double time = 0;
        bool ended = false; // the game's end was written
        std::string result; // the last "Result:" line, or empty
    };

    // the header of a new log: returns its path (empty when the folder can't be written)
    std::filesystem::path begin(const std::filesystem::path &dir, const std::string &launcherVersion, const std::string &sourceVersion,
                                const Json &mods, const std::filesystem::path &modsFolder, const std::string &gameCommand);
    // the end: the game's output about mods and faults (from its output file), the exit and the crash report's name
    void finish(const std::filesystem::path &log, const std::filesystem::path &gameOutput, int exitCode, const std::string &exitText,
                bool stoppedByLauncher, double seconds);
    // newest first
    std::vector<Entry> list(const std::filesystem::path &dir);
    std::string read(const std::filesystem::path &path);
    // the home folder and the user's name replaced (the file is meant to be shared)
    std::string scrub(std::string text);
    // a line is about mods, scripts, a fault or a crash
    bool interesting(const std::string &line);
}
