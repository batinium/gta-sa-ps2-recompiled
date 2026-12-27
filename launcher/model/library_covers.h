// Player-selected cover images, stored locally outside replaceable launcher packages.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace launcher::library
{
    struct Cover
    {
        int width = 0, height = 0;
        uint64_t key = 0; // unique to these RGB pixels for render::image
        std::vector<uint8_t> rgb;
    };

    // Main UI thread only. A returned pointer remains valid until setCover or
    // clearCover is called for this ID. Missing or invalid images return null.
    const Cover *cover(const std::string &id);
    // Permanent launcher assets only. Never use a player's editable cover as a gallery image.
    const Cover *galleryPhoto(const unsigned char *bytes, size_t size);
    bool setCover(const std::string &id, const std::filesystem::path &picked);
    bool clearCover(const std::string &id);
    // Import only flat-folder PNG/JPEG files named for a supported title's
    // disc serial or ID, keeping any existing cover. Returns the imported count.
    int importCovers(const std::filesystem::path &folder);

    // One request for a missing cover. Call from the UI thread.
    bool requestCover(const std::string &id);
    bool coverBusy();
    int pollCover(); // Manual request status: 0 idle/pending, 1 saved, -1 failed or an existing cover won.

    // Missing covers download by default unless disabled on this device. The queue uses only the fixed title
    // list and returns true while another frame is needed to service it.
    bool automaticCoverDownloads();
    bool setAutomaticCoverDownloads(bool enabled);
    bool queueAutomaticCovers(bool allow, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
}
