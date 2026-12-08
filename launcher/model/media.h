// The Media page's model: what the game's capture keys left on this computer. F8 screenshots (PNG), F12 videos (MP4),
// F9 bug captures (a folder: frames, state.txt, device.json ...) and the in-game camera's photos, listed newest first, with the few facts the page shows.
// Reads folders and small files only: no network, no decoder. Deleting is limited to entries that sit directly inside one of
// the three folders. docs/LAUNCHER.md "Media".
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace launcher::media
{
    enum class Kind
    {
        Screenshot,
        Video,
        Capture, // an F9 bug capture: a folder
        Photo,   // a picture from the in-game camera (another part of the game writes them; PNG or JPEG)
    };

    struct Roots
    {
        std::filesystem::path screenshots, recordings, captures, photos;
    };

    struct Item
    {
        Kind kind = Kind::Screenshot;
        std::filesystem::path path; // the file, or the capture's folder
        std::string name;
        double time = 0;            // seconds since 1970 (the file's, or the folder's newest, last write)
        uint64_t bytes = 0;         // the file, or everything in the folder
        int frames = 0;             // capture: the pictures in it
        double seconds = 0;         // video: its length (0: not read)
        std::filesystem::path preview; // capture: the picture shown for it (the middle frame)
        std::string summary;        // capture: the build line of state.txt
        std::string files;          // capture: the other files in it ("state.txt, device.json, ...")
    };

    // The three folders the game writes to, as the launcher knows them (the data home's, or the build folder's). The game's own
    // switches replace them the same way here: SA_SCREENSHOT_DIR, SA_RECORD_DIR, SA_BUGSHOT_DIR, SA_PHOTO_DIR (the camera's
    // photos: `<settings dir>/photos` by default; the folder may not exist yet, the scan then finds nothing).
    Roots rootsFor(const std::filesystem::path &screenshots, const std::filesystem::path &recordings,
                   const std::filesystem::path &captures, const std::filesystem::path &photos);

    // a picture the page and Home's gallery can show (screenshots, photos, a capture's frame): PNG only (core::readPng)
    std::filesystem::path picture(const Item &item);
    // tells versions of one file apart for the thumbnail cache (model/thumbs.h): another size or time is another picture
    inline uint64_t fileStamp(const Item &item) { return item.bytes ^ uint64_t(item.time * 1000.0); }

    // every item of the three folders, newest first
    std::vector<Item> scan(const Roots &roots);

    // true when the entry is directly inside one of the folders: the only things the page may delete
    bool deletable(const Roots &roots, const Item &item);
    bool remove(const Roots &roots, const Item &item, std::string &error);

    // a capture's state.txt: its first lines, without empty ones (the page's details)
    std::vector<std::string> captureDetails(const Item &item, size_t maxLines);

    // "2026-11-28 13:31" in the computer's time, "1.4 MB", "1:05"
    std::string timeText(double seconds);
    std::string sizeText(uint64_t bytes);
    std::string lengthText(double seconds);
    double mp4Seconds(const std::filesystem::path &file); // 0 when it is not a readable MP4
}
