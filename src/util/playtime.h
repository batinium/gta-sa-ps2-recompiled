// Shared game and launcher time accounting. The legacy playtime.json travels in save
// archives; live records live in the user's metadata folder, one checkpoint per session.
#pragma once

#include "util/file_io.h"
#include "util/playtime_lock.h"
#include "util/sa_home.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace sa_util::playtime
{
    inline constexpr const char *kFile = "playtime.json";
    inline constexpr uint64_t kMost = 100ull * 365 * 24 * 3600; // more than this is not a time anybody played

    inline std::string fileText(uint64_t seconds) { return "{\"version\": 1, \"seconds\": " + std::to_string(seconds) + "}\n"; }

    // the seconds in the file's text; 0 for anything else
    inline uint64_t secondsIn(const std::string &json)
    {
        const size_t key = json.find("\"seconds\"");
        const size_t colon = key == std::string::npos ? key : json.find(':', key);
        if (colon == std::string::npos)
            return 0;
        const uint64_t v = std::strtoull(json.c_str() + colon + 1, nullptr, 10);
        return v > kMost ? 0 : v;
    }

    inline uint64_t storedSeconds(const std::filesystem::path &dataDir) { return secondsIn(readFile(dataDir / kFile)); }

    inline bool storeSeconds(const std::filesystem::path &dataDir, uint64_t seconds) { return writeFileAtomic(dataDir / kFile, fileText(seconds)); }

    // A session owns one checkpoint directory. Different processes never write the same record.
    // Title IDs are stable lowercase ASCII components, supplied by the game descriptor.
    // Do not accept separators, dots, drive names or case aliases on any platform.
    inline bool gameId(const std::string &id)
    {
        if (id.empty() || id.size() > 64 || id.front() < 'a' || id.front() > 'z')
            return false;
        for (char c : id)
            if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '_' && c != '-')
                return false;
        // Windows reserves these components even when a filename follows them.
        if (id == "con" || id == "prn" || id == "aux" || id == "nul" ||
            (id.size() == 4 && (id.compare(0, 3, "com") == 0 || id.compare(0, 3, "lpt") == 0) && id[3] >= '1' && id[3] <= '9'))
            return false;
        return true;
    }

    inline std::filesystem::path metadata(const std::filesystem::path &gameData)
    {
#if defined(__ANDROID__) || defined(SA_IOS)
        const auto base = gameData;
#else
        (void)gameData;
        const auto base = sa_home::defaultHome();
#endif
        return base.is_absolute() ? base / "metadata" / "playtime" : std::filesystem::path();
    }

    inline uint64_t sessionSeconds(const std::filesystem::path &root, const std::string &id)
    {
        if (!gameId(id))
            return 0;
        namespace fs = std::filesystem;
        uint64_t total = 0;
        std::error_code ec;
        const fs::path dir = root / id;
        for (fs::directory_iterator it(dir / "sessions", ec), end; !ec && it != end; it.increment(ec))
        {
            std::error_code status;
            if (it->is_directory(status))
            {
                const uint64_t n = secondsIn(readFile(it->path() / "time.json"));
                total = n > kMost - total ? kMost : total + n;
            }
        }
        return total;
    }

    inline uint64_t totalSeconds(const std::filesystem::path &data, const std::string &id)
    {
        if (!gameId(id))
            return 0;
        const auto root = metadata(data);
        if (root.empty())
            return 0;
        std::error_code ec;
        const auto base = root / id / "legacy.json";
        // Old versions kept one total beside the saves. Read it until the first session adopts it.
        const uint64_t old = std::filesystem::exists(base, ec) ? secondsIn(readFile(base)) : storedSeconds(data);
        const uint64_t sessions = sessionSeconds(root, id);
        return sessions > kMost - old ? kMost : old + sessions;
    }

    // Caller holds the title's MetadataLock. No hard links are needed on the user's filesystem.
    inline bool initializeLegacy(const std::filesystem::path &dir, const std::filesystem::path &data)
    {
        std::error_code ec;
        const auto file = dir / "legacy.json";
        const bool exists = std::filesystem::exists(file, ec);
        return !ec && (exists || writeFileAtomic(file, fileText(storedSeconds(data))));
    }

    inline bool adoptLegacy(const std::filesystem::path &root, const std::string &id, const std::filesystem::path &data)
    {
        if (!gameId(id))
            return false;
        const auto dir = root / id;
        MetadataLock lock(dir);
        return lock && initializeLegacy(dir, data);
    }

    // A save archive carries a total, never an additional session. Keep the larger total
    // without adding this machine's already recorded sessions a second time.
    inline bool adoptSeconds(const std::filesystem::path &data, const std::string &id, uint64_t incoming)
    {
        if (!gameId(id) || incoming > kMost)
            return false;
        const auto root = metadata(data);
        if (root.empty())
            return false;
        const auto dir = root / id;
        MetadataLock lock(dir);
        if (!lock || !initializeLegacy(dir, data))
            return false;
        const auto file = dir / "legacy.json";
        const uint64_t old = secondsIn(readFile(file));
        const uint64_t sessions = sessionSeconds(root, id);
        // Never reduce the saved base, even if another game process checkpointed since the import began.
        return incoming <= old || incoming - old <= sessions || writeFileAtomic(file, fileText(incoming - sessions));
    }

    // A frame gap used by quick-save scheduling. Ignore long pauses.
    inline double countedGap(double gap) { return gap > 0.0 && gap < 1.0 ? gap : 0.0; }
}
