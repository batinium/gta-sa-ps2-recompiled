// [sa] env.txt: environment overrides a player can edit (docs/ENV_OVERRIDES.md). One file next to sa.ini, lines `SA_NAME=value`,
// `#` comments. It is read once at start, before the first getenv of the process, and every line becomes an environment
// variable of this process (setenv / _putenv_s live in env_file.cpp: no other file needs them). A variable that is already
// in the real environment always wins over the file. Same code on every platform.
#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace platform
{
    struct EnvFileReport
    {
        std::vector<std::string> applied; // "SA_NAME=value" taken from the file
        std::vector<std::string> shadowed; // names the real environment already had (their file lines are not used)
        std::vector<std::string> ignored; // lines that were not used, with the reason
        bool found = false;               // the file exists
        // Text for the log: one line for the file, then one per ignored line.
        std::vector<std::string> logLines(const std::filesystem::path &file) const;
    };

    // True for names the file may set: SA_ / PS2X_ followed by upper-case letters, digits and '_', minus the few that decide
    // where the file itself is (SA_HOME, SA_DATA_DIR, ...: they are read before the file, so a line for them would do nothing).
    bool envNameAllowed(const std::string &name);

    // Reads the file's lines (name, value) in order. Bad lines go to `ignored` (reason text) when given. A missing file is empty.
    std::vector<std::pair<std::string, std::string>> readEnvFile(const std::filesystem::path &file, std::vector<std::string> *ignored = nullptr);

    // Sets the file's variables that the real environment does not have. Call it before anything reads the environment.
    // `file` empty: nothing. Remembers which names the real environment had (fromRealEnvironment).
    EnvFileReport applyEnvFile(const std::filesystem::path &file);

    // True when `name` was in the real environment (not put there by the file) at applyEnvFile(): the file cannot change it.
    bool fromRealEnvironment(const std::string &name);

    // Writes one line of the file: `value` set replaces the name's line (or appends it), nullptr removes it. Other lines,
    // comments included, stay as they are. Returns false when the file could not be written. Does not touch the environment
    // (a change applies at the next start).
    bool writeEnvFileValue(const std::filesystem::path &file, const std::string &name, const std::string *value);

    // Sets a variable of this process (the one place that calls setenv / _putenv_s).
    void setEnvVar(const std::string &name, const std::string &value);
} // namespace platform
