// The library describes titles independently of the game compiled into this launcher.
// Stories' two titles share one release feed and one launcher.
#pragma once

#include "util/str.h"

#include <iterator>
#include <string>
#include <string_view>

namespace core::library
{
    // Shared support address. Set the independent version only in a published DiscTailor
    // distribution. A catalogue or game update override cannot set these.
    inline constexpr char launcherRepository[] = "batinium/DiscTailor";
    inline constexpr char launcherVersion[] = "";
    // Enable only after operator verification. Never take the reporting origin from a feed.
    inline constexpr char catalogueEndpoint[] = "https://raw.githubusercontent.com/batinium/DiscTailor/unified/catalogue.json";
    inline constexpr char interestEndpoint[] = "";

    struct Entry
    {
        const char *id, *name, *group, *repo, *launcher, *versionFile, *androidId;
        unsigned color;
        int art;
        const char *assetPrefix = "";
        bool published = true;
        const char *project = ""; // both cities use one package and release identity
    };

    inline constexpr Entry titles[] = {
#include "library_data.h" // generated from library_catalog.json by launcher/CMakeLists.txt
    };

    // A different discovery ID or case spelling is still the same private project.
    inline bool unpublishedRepository(std::string_view repo)
    {
        const auto key = sa_util::lowerAscii(std::string(repo));
        for (const auto &title : titles)
            if (!title.published && key == sa_util::lowerAscii(title.repo))
                return true;
        return false;
    }

    inline bool sameProject(const Entry &a, const Entry &b) { return std::string_view(a.repo) == b.repo; }
    inline std::string releases(const Entry &e) { return "https://github.com/" + std::string(e.repo) + "/releases"; }
    inline std::string projectPage(const Entry &e) { return "https://github.com/" + std::string(e.repo); }
}
