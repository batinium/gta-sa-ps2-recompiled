// Select the exact Android asset and its named release checksum. No unverified APK is offered for installation.
#pragma once

#include "util/update_apply.h"
#include "util/str.h"

#include <algorithm>
#include <string>
#include <sstream>

namespace launcher::apkupdate
{
    struct Offer
    {
        std::string url, sha;
        int64_t size = 0;
        bool valid() const { return !url.empty() && !sha.empty() && size > 0; }
    };

    inline Offer apkOffer(const update::Release &release, const std::string &pattern, const std::string &repo)
    {
        if (!release.apkVersion.ok || release.apkVersion.text.empty())
            return {};
        std::string name = pattern;
        const size_t slot = name.find("{0}");
        if (slot == std::string::npos)
            return {};
        name.replace(slot, 3, release.apkVersion.text);
        const update::Asset *asset = nullptr;
        for (const auto &a : release.assets)
            if (a.name == name && a.size > 0 && a.size <= (512LL << 20) && update::downloadUrlAllowed(a.url, repo))
            {
                if (asset)
                    return {};
                asset = &a;
            }
        if (!asset)
            return {};
        std::istringstream notes(release.rawNotes);
        std::string line, sha;
        while (std::getline(notes, line))
        {
            line = sa_util::trim(line); // getline leaves the CR in CRLF release notes
            // A bare source checksum must never be mistaken for the APK's.
            std::istringstream words(line);
            std::string first, second;
            words >> first >> second;
            std::string found;
            if (second == name)
                found = update::hashFromSidecar(line); // the release's checksum list
            else if (line.size() > name.size() && line.compare(line.size() - name.size(), name.size(), name) == 0 &&
                     line[line.size() - name.size() - 1] == ' ')
                found = update::hashFromNotes(line, name);
            else
                continue;
            if (!found.empty())
            {
                if (!sha.empty() && sha != found)
                    return {};
                sha = found;
            }
        }
        return {asset->url, sha, asset->size};
    }
}
