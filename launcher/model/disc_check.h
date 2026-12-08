// Is a file the supported disc? The check the game makes at start-up (src/disc/sa_disc_id.h: SLUS_209.46 and its
// SHA-1), plus the reasons a player can act on: another game or release, an archive or a .bin / .chd that needs
// converting. tools/sa_disc.py check is the same for the command line. A bare SLUS_209.46 (the executable copied off
// the disc) is recognised too: it is the right file, but the game also reads the disc's data while it runs, so only a
// disc image can be used to build and play.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace launcher
{
    struct DiscResult
    {
        bool ok = false;
        std::string code;    // ok, not_found, not_iso, not_ps2, other_release, unsupported_build, elf_only
        std::string message; // for the player
        std::string boot;    // SYSTEM.CNF's executable
        std::string game;    // "sa" when it is the supported game (a wrong build of it too)
        // code "truncated": the file's size and what the image says it should be (a copy that did not finish)
        uint64_t haveBytes = 0, wantBytes = 0;
    };

    DiscResult checkDisc(const std::filesystem::path &path);

    // "1.9 GB" (decimal gigabytes, one place; "950 MB" below a gigabyte): the sizes of a cut-off image
    std::string sizeLabel(uint64_t bytes);
    // Is `file` inside one of `folders` (the app's own: its data home, a phone's Documents)? Nothing outside them is ever deleted.
    bool insideFolders(const std::filesystem::path &file, const std::vector<std::filesystem::path> &folders);
    // Deletes a disc image the app owns: false with `error` for a file outside `folders`, a document address, or a failure.
    bool deleteDiscFile(const std::filesystem::path &file, const std::vector<std::filesystem::path> &folders, std::string &error);

    // "San Andreas"
    const char *gameTitle();

    // .iso files where players keep them: the launcher's folder, its build folder, Downloads and Documents (and one
    // level below each), sized like a DVD image. Not checked yet; names that say "San Andreas" first.
    std::vector<std::filesystem::path> discCandidates(const std::filesystem::path &root);
}
