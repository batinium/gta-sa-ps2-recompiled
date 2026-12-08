// What the install-time description of a mod says about itself, for the Mods page (read only). The installers write it
// (src/game/sa_modmgr_meta.h): `description=` and `description_source=` (and `edited=` when the player changed fields) in the
// mod's mod.ini, and readme_modbay.txt (summary, the readme's file name, its normalised text). This reads them back through
// that header's own parsers, so the format has one reader. Nothing is written. Never throws.
#pragma once

#include <filesystem>
#include <string>

namespace launcher::modabout
{
    struct About
    {
        std::string source;      // description_source=: "readme <file>", "summary", or empty (the mod's own text, or none)
        bool descEdited = false; // the player changed the description (edited= lists "description")
        std::string readmeName;  // the readme the text came from (readme_modbay.txt's `source:`), empty when none was found
        std::string readme;      // its text, cut to kReadmeMax bytes at a line end; empty when the mod has none
        bool readmeCut = false;  // the text was longer than what is kept
    };

    constexpr size_t kReadmeMax = 6000;

    // Reads the files in `modFolder` (the list's "path"). Cached for a few seconds per folder, so a draw loop may call it.
    const About &read(const std::filesystem::path &modFolder);

    // A description for a list row: one line of text cut at a sentence or word end near `maxChars` (UTF-8 safe), "..." when cut.
    std::string shortened(const std::string &text, size_t maxChars);
}
