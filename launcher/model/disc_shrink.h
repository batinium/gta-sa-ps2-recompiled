// Makes a compressed copy (.chd) of a disc image: the same disc in about two thirds of the space. The game and the tools read it like
// the .iso (src/disc/iso_image.h). The format is chdman's "DVD" type with blocks of one sector (2 KB), packed with zlib: the game reads
// many small pieces, and a small block is quick to unpack. chdman, PCSX2 and other programs read the file too.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>

namespace launcher
{
    struct ShrinkProgress
    {
        std::atomic<uint64_t> done{0}; // bytes of the disc: written, then read back
        std::atomic<uint64_t> total{0};
        std::atomic<bool> checking{false}; // reading the new file back
        std::atomic<bool> stop{false};     // set it to give up; the unfinished file is removed
        std::atomic<bool> paused{false};   // set it to wait (a phone's app out of sight): the work holds still until it is cleared or `stop`
    };

    // Free space a compressed copy needs at most; a real San Andreas disc takes 2.9 GB.
    uint64_t shrinkSpaceNeeded(uint64_t isoBytes);
    // "" when `freeBytes` is enough for a copy of `isoBytes`; else the sentence that says how much is missing
    std::string shrinkSpaceProblem(uint64_t isoBytes, uint64_t freeBytes);

    // `iso` is only read. Writes `out` + ".part", reads all of it back through the game's own disc reader, compares every sector with
    // the .iso, and only then gives it its name. False with `error` (a sentence for the player; empty after `stop`), and nothing left behind.
    bool shrinkDisc(const std::filesystem::path &iso, const std::filesystem::path &out, ShrinkProgress &progress, std::string &error);
}
