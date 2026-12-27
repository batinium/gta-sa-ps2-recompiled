// Local achievement eligibility. RetroAchievements itself always runs in casual mode.
#pragma once

#include "util/file_io.h"
#include "util/str.h"
#include "util/kv.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace core::ach
{
    // The policy is separate from account settings so sign-in changes cannot overwrite it.
    inline bool strictEligibility(const std::filesystem::path &dir)
    {
        if (dir.empty())
            return false;
        std::string text;
        if (!sa_util::readFile(dir / "eligibility.ini", text))
            return false;
        for (const std::string &line : sa_util::splitParts(text, '\n'))
        {
            std::string key, value;
            if (sa_util::splitLine(line, key, value) && key == "strict")
                return sa_util::truthy(value);
        }
        return false;
    }

    inline bool saveStrictEligibility(const std::filesystem::path &dir, bool strict)
    {
        if (dir.empty())
            return false;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return !ec && sa_util::writeFileAtomic(dir / "eligibility.ini", strict ? "strict=1\n" : "strict=0\n");
    }

    // Only these local progress files are cleared. Account settings and credentials are never touched.
    inline bool backupAndClearProgress(const std::filesystem::path &dir, std::filesystem::path &backup, std::string &error)
    {
        namespace fs = std::filesystem;
        if (dir.empty())
        {
            error = "No achievements folder.";
            return false;
        }
        const std::array<fs::path, 4> files = {"journal.dat", "catalog/sets.json", "catalog/unlocks.json", "catalog/meta.ini"};
        std::error_code ec;
        const auto catalogStatus = fs::symlink_status(dir / "catalog", ec);
        if ((!ec && fs::is_symlink(catalogStatus)) || (ec && ec != std::errc::no_such_file_or_directory))
        {
            error = "Cannot inspect the local catalog.";
            return false;
        }
        std::vector<fs::path> present;
        for (const fs::path &file : files)
        {
            ec.clear();
            const auto status = fs::symlink_status(dir / file, ec);
            if (ec == std::errc::no_such_file_or_directory || (!ec && !fs::exists(status)))
                continue;
            if (ec || !fs::is_regular_file(status))
            {
                error = "Cannot safely back up " + file.string() + ".";
                return false;
            }
            present.push_back(file);
        }
        if (present.empty())
        {
            error = "There is no local progress to clear.";
            return false;
        }
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        backup = dir / ("progress-backup-" + std::to_string(stamp));
        if (!fs::create_directory(backup, ec) || ec)
        {
            error = "Cannot create the progress backup.";
            return false;
        }
        for (const fs::path &file : present)
        {
            fs::create_directories((backup / file).parent_path(), ec);
            if (ec || !fs::copy_file(dir / file, backup / file, fs::copy_options::none, ec) || ec)
            {
                error = "Could not complete the progress backup. Nothing was cleared.";
                return false;
            }
        }
        for (const fs::path &file : present)
        {
            if (!fs::remove(dir / file, ec) || ec)
            {
                error = "Could not clear every local file. The backup contains the original files.";
                return false;
            }
        }
        return true;
    }
}
