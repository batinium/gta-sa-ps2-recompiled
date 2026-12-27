// [ios] The release endpoints the in-app launcher may read. Keep these in step with the game descriptors.
#pragma once

#include <string_view>
#include "util/update_check.h"

namespace sa_ios
{
    inline bool updateEndpointAllowed(std::string_view url)
    {
        constexpr std::string_view endpoints[] = {
            update::kTransitionFeed, update::kAnnouncements,
            "https://api.github.com/repos/batinium/gta-sa-ps2-recompiled/releases?per_page=30",
            "https://api.github.com/repos/batinium/bully-ps2-recompiled/releases?per_page=30",
            "https://api.github.com/repos/batinium/gta-stories-recompiled/releases?per_page=30"};
        for (const std::string_view endpoint : endpoints)
            if (url == endpoint)
                return true;
        return false;
    }
}
