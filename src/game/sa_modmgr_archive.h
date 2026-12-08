// [sa] Mod manager: reading .zip / .7z / .rar (and tar, gz ...) archives through libarchive (BSD licence), loaded at run time.
//
// libarchive is NOT linked and not bundled: it is opened with dlopen / LoadLibrary the first time an archive is dropped
// (macOS ships libarchive.2.dylib; Linux: libarchive.so.13 from the distribution; Windows: archive.dll next to the game, optional).
// Without it .zip files still install (own extractor in sa_modmgr.cpp) and the other formats get a clear message.
// Declarations of the few libarchive calls are repeated here (the C API is stable), so no header is needed to build.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace gtasa::modmgr
{
    // What the running install reports to the UI and to `mods status`.
    struct Progress
    {
        std::atomic<bool> running{false};
        std::atomic<uint64_t> done{0}, total{0}; // bytes of the archive consumed / archive size (extraction), then files (placing)
        std::atomic<int> files{0}, skipped{0};
        std::atomic<bool> cancel{false};
        std::mutex mutex;
        std::string phase, current, source;
        void set(const std::string &p, const std::string &c = {})
        {
            std::lock_guard<std::mutex> lock(mutex);
            phase = p;
            current = c;
        }
        void get(std::string &p, std::string &c, std::string &s)
        {
            std::lock_guard<std::mutex> lock(mutex);
            p = phase;
            c = current;
            s = source;
        }
    };
    Progress &progress();

    namespace archive
    {
        struct Limits
        {
            size_t maxEntries = 50000;
            uint64_t maxFileBytes = 1024ull * 1024 * 1024;      // one file
            uint64_t maxTotalBytes = 6ull * 1024 * 1024 * 1024; // all files of one archive
        };
        // libarchive found and usable? `why` says what is missing.
        bool available(std::string &why);
        // Unpacks the archive into the empty folder `dest`. Skipped on the way (never written): links, devices, absolute or
        // ".." paths (the archive is refused), Windows-only plugin files and folders (counted in `notes`). Returns "" or an error.
        std::string extract(const std::filesystem::path &archive, const std::filesystem::path &dest, const Limits &limits, std::vector<std::string> &notes);
    }

    // Windows-only plugin junk that is never extracted: .asi .dll .exe .eml .md .url .lnk, Thumbs.db, "Necessary Plugins" folders ...
    // Returns a short category ("PC plugin / program") or "" for a file to keep. `rel` uses '/'.
    std::string junkCategory(const std::string &rel);
    // A path from an archive made safe: forward slashes, no empty / "." / ".." parts, no drive, no control characters. false = unsafe.
    bool safeRelativePath(std::string name, std::string &out);
}
