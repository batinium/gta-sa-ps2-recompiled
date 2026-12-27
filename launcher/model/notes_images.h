// The pictures in a release's notes (the update panel's "What's new"): fetched, decoded and shrunk off the UI thread.
//
// Only https addresses of GitHub's own hosts are fetched (github.com, its user-attachments and githubusercontent.com file
// hosts, and the file store github.com hands a user attachment on to), through the project's one HTTPS function
// (src/util/https.h: certificate checked, size and time limits, no cookies). PNG, JPEG and GIF (its first frame) are read
// with stb_image from memory; a picture is made at most kMaxWidth x kMaxHeight (area-averaged), because it is drawn from the
// glyph atlas (render::image). Finished pictures stay in memory for the session and, when a folder is set, the downloaded
// bytes stay on disk, so the next start shows them without the network. No network, a refused host, a picture too large or
// one that does not decode: Failed, and the notes show the picture's alt text instead. Nothing here ever blocks the UI.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace launcher::notes_images
{
    inline constexpr int kMaxWidth = 1024, kMaxHeight = 640;
    inline constexpr size_t kMaxBytes = 10u << 20; // a download's limit

    enum class State
    {
        Loading,
        Ready,
        Failed,
    };

    struct Picture
    {
        std::atomic<State> state{State::Loading}; // the worker sets it last
        int w = 0, h = 0;          // as made (shrunk to the limits above)
        std::vector<uint8_t> rgba; // w * h * 4, top row first; set before state turns Ready, never changed after
        uint64_t serial = 0;       // tells pictures apart (render::image ids)
    };

    // true for an address that may be fetched: https, one of GitHub's hosts above, no user name or port
    bool allowedUrl(const std::string &url);

    // UI thread. The state of the picture at `url`; the first call queues the download (an address that is not allowed is
    // Failed at once). Ready: w, h and rgba may be read from then on.
    const Picture &notePicture(const std::string &url);
    // the same without queueing anything: nullptr when the picture was never asked for
    const Picture *peek(const std::string &url);

    // Where downloaded bytes are kept between starts ("" = memory only). writable = false: read only (screenshots, tests).
    // SA_LAUNCHER_NOTES_CACHE=<folder> puts it elsewhere (tests: a folder with prepared pictures).
    void setCacheDir(const std::filesystem::path &dir, bool writable);

    // the decoding step alone (tests): PNG / JPEG / GIF bytes to a picture within the limits; false when it cannot be read
    bool decodePicture(const std::string &bytes, Picture &out);
}
