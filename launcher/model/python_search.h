// Locations carried by a Windows launcher, before any interpreter on PATH.
#pragma once

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

namespace launcher::python_search
{
    inline std::vector<std::filesystem::path> carried(const std::filesystem::path &exeDir,
                                                       const std::filesystem::path &sourceRoot)
    {
        std::vector<std::filesystem::path> out;
        for (const auto &dir : {exeDir, sourceRoot})
        {
            if (dir.empty())
                continue;
            const auto python = dir / "python" / "python.exe";
            std::error_code ec;
            if (std::filesystem::is_regular_file(python, ec) &&
                std::find(out.begin(), out.end(), python) == out.end())
                out.push_back(python);
        }
        return out;
    }

    inline bool storeAlias(std::string path)
    {
        for (char &c : path)
        {
            if (c == '\\')
                c = '/';
            else if (c >= 'A' && c <= 'Z')
                c = char(c - 'A' + 'a');
        }
        return path.find("/windowsapps/") != std::string::npos;
    }
}
