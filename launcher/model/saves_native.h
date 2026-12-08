// The memory card's saves without Python: list, back up, restore, import and export, in plain C++17 and the standard
// library (plus zlib for .zip files), so every launcher - a phone's included, which cannot start a process - has the same
// Saves page. list / backup / restore keep tools/backup.py's backup format (a zip with backup.json), so a backup made by
// either can be restored by the other. Import and export are only here (tools/saves.py is not a thing: one copy).
//
//   list                  the game's files on the card and the backups: {"saves": [...], "backups": [...]}
//   backup [NAME]         <data>/backups/NAME.zip (default saves-<date>)
//   restore NAME          the card replaced by that backup (the card as it is goes into a backup first)
//   import PATH           PATH is a raw PS2 save (`1  Into the Country.b`, `GTASAsf8.b`), a save folder
//                         (mc0/BASLUS-20946GTA50000), a .zip of either, or a PS2 memory card image (PCSX2's .ps2): the saves
//                         in it are checked (size, header, the game's version word: no PC saves) and added to the card in free slots; what is on the card is
//                         backed up first and never overwritten
//   export DEST           the save folder as a .zip (DEST is the file, or a folder: GTASA-saves-<date>.zip goes into it)
//
// Nothing here uses the launcher's types, so tests/saves_native builds it on its own (tools/saves_native_check.py).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "mods_native.h" // Outcome: the same answer shape as the mods commands

namespace launcher::savesnative
{
    using Outcome = modsnative::Outcome;

    // Blocking: call it off the UI thread. Never throws. `dataDir` is the game's data folder (it holds mc0 and backups).
    Outcome run(const std::filesystem::path &dataDir, const std::vector<std::string> &args);

    // What a PS2 save looks like (the checks import makes), for the tests and for the file picker's hints
    constexpr unsigned kSaveSize = 202752;
    constexpr int kMaxSlots = 8;
    extern const char *const kSaveFolder; // "BASLUS-20946GTA50000": the game's folder on the card
}
