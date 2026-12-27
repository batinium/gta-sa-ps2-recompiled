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
        std::string patchUrl, patchSha;
        int64_t patchSize = 0;
        bool valid() const { return !url.empty() && !sha.empty() && size > 0; }
        bool hasPatch() const { return valid() && !patchUrl.empty() && !patchSha.empty() && patchSize > 0 && patchSize < size; }
    };

    inline Offer apkOffer(const update::Release &release, const std::string &pattern, const std::string &repo,
                          const std::string &installed = {})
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
        Offer full{asset->url, sha, asset->size, {}, {}, 0};
        // A delta is optional. Only the installed APK's exact transition in the same release can replace the full transfer.
        const auto base = update::parseVersion(installed);
        if (!full.valid() || release.manualMove || release.fromMain || release.prerelease || !update::apkIsNewer(release, base) ||
            base.text != installed || !sa_util::endsWith(name, ".apk") || release.tag.empty())
            return full;
        const std::string origin = update::testApiActive() ? update::apiOrigin() + "/repos/" : update::kPageHost;
        const std::string folder = origin + update::repoSlug(repo) + "/releases/download/" + release.tag + "/";
        std::string patch = name;
        patch.insert(slot, installed + "-to-");
        patch.replace(patch.size() - 4, 4, ".dtd");
        constexpr auto safe = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-+";
        if (asset->url != folder + name || release.tag.find_first_not_of(safe) != std::string::npos ||
            release.tag == "." || release.tag.find("..") != std::string::npos || patch.find_first_not_of(safe) != std::string::npos)
            return full;
        const update::Asset *delta = nullptr;
        for (const auto &a : release.assets)
            if (a.name == patch)
            {
                if (delta)
                    return full;
                delta = &a;
            }
        // DTD1 needs its 76-byte header and at least one 12-byte copy record to save any bytes.
        if (!delta || delta->size < 88 || delta->size >= full.size || delta->url != folder + patch ||
            !update::downloadUrlAllowed(delta->url, repo) || !sa_util::startsWith(delta->digest, "sha256:"))
            return full;
        const std::string digest = delta->digest.substr(7);
        if (!update::validArchiveDigest(digest) || digest != sa_util::lower(digest))
            return full;
        full.patchUrl = delta->url;
        full.patchSha = digest;
        full.patchSize = delta->size;
        return full;
    }
}
