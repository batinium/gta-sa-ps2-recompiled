// [sa] [shared] RecompLauncher's folders also when our launcher is opened without it, from the folder it installed: its
// steps note their data folder in recomplauncher-data.txt there (tools/recomplauncher.py, the same rules in Python: LINK,
// note_data, linked_env). Without that file nothing changes. Header-only, standard C++ (tests/tools/test_recomplauncher.py).
#pragma once

#include "system.h" // pathFrom, pathText: UTF-8 both ways
#include "util/env.h"
#include "util/str.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace recomp_link
{
    namespace fs = std::filesystem;
    inline constexpr const char *kFile = "recomplauncher-data.txt";

    // the data folder RecompLauncher named for this run, empty without one
    inline fs::path given()
    {
#ifdef _WIN32
        const wchar_t *v = _wgetenv(L"RECOMPLAUNCHER_DATA");
        return v ? fs::path(v) : fs::path();
#else
        return launcher::pathFrom(sa_env::strOr("RECOMPLAUNCHER_DATA"));
#endif
    }

    // only GTA Stories' launcher runs under RecompLauncher itself: it notes the folder here
    inline void noteData(const fs::path &root, const fs::path &data)
    {
        std::error_code ec;
        const fs::path inside = data.lexically_relative(root);
        const bool below = !inside.empty() && *inside.begin() != fs::path("..");
        std::ofstream out(root / kFile, std::ios::binary | std::ios::trunc);
        out << launcher::pathText(below ? inside : fs::absolute(data, ec)) << '\n';
    }

    inline fs::path notedData(const fs::path &root)
    {
        std::ifstream in(root / kFile, std::ios::binary);
        std::string line((std::istreambuf_iterator<char>(in)), {});
        line = sa_util::trimEnds(std::move(line), "\n\r \t", " \t");
        if (line.empty())
            return {};
        const fs::path data = (root / launcher::pathFrom(line)).lexically_normal();
        std::error_code ec;
        return fs::is_directory(data, ec) ? data : fs::path();
    }

    // The variables (UTF-8) for a launcher in `root`, none when there is nothing to follow. titles: several games, each in a
    // folder of the data folder; buildEnv / dataEnv: a game built in its source folder (null for San Andreas).
    inline std::vector<std::pair<std::string, std::string>> linkedVars(const fs::path &root, bool titles, const char *buildEnv,
                                                                   const char *dataEnv)
    {
        if (const fs::path now = given(); !now.empty())
        {
            if (titles)
                noteData(root, now);
            return {};
        }
        for (const char *name : {"SA_HOME", "SA_DATA_DIR", "SA_BUILD_DIR", buildEnv, dataEnv})
            if (name && sa_env::isNonEmpty(name))
                return {};
        const fs::path data = notedData(root);
        if (data.empty())
            return {};
        std::vector<std::pair<std::string, std::string>> vars;
        std::error_code ec;
        if (titles)
            vars = {{"RECOMPLAUNCHER_DATA", launcher::pathText(data)}};
        else if (buildEnv && dataEnv)
            vars = {{buildEnv, launcher::pathText(data / "b")}, {dataEnv, launcher::pathText(data)}};
        else if (fs::is_directory(data / "h", ec))
            vars = {{"SA_HOME", launcher::pathText(data / "h")}};
        else
            return {};
        vars.push_back({"RECOMPLAUNCHER", "1"}); // it installs the releases: no update of our own
        return vars;
    }

    // into this process, for itself and for what it starts
    inline void apply(const std::vector<std::pair<std::string, std::string>> &vars)
    {
        for (const auto &[name, value] : vars)
        {
#ifdef _WIN32
            _putenv_s(name.c_str(), value.c_str()); // read back as UTF-8 here...
            SetEnvironmentVariableW(launcher::pathFrom(name).c_str(), launcher::pathFrom(value).c_str()); // ...and whole for the programs started
#else
            setenv(name.c_str(), value.c_str(), 1);
#endif
        }
    }
}
