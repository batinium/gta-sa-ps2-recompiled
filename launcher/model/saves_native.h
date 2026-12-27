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
// Another game (setCard): its saves are files of one folder that belong together (Bully: BullyFile1..6 and their table), so an import
// puts the whole folder in the place of the one on the card, after the backup, and there is no export of a single one.
//
// [stories] A game whose save files each stand on their own in such a folder (GTA Stories: saveSize set) has its files checked (size, tag,
// sum) and one of them can be exported; its saves of another title (the other city) are refused with that title's name.
//
// Nothing here uses the launcher's types, so tests/saves_native builds it on its own (tools/saves_native_check.py).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "core/save_cards.h"
#include "util/quicksave_file.h"
#include "mods_native.h" // Outcome: the same answer shape as the mods commands

namespace launcher::savesnative
{
    using Outcome = modsnative::Outcome;

    // Blocking: call it off the UI thread. Never throws. `dataDir` is the game's data folder (it holds mc0 and backups).
    Outcome run(const std::filesystem::path &dataDir, const std::vector<std::string> &args);

    // Validate a local launcher export. Import is all-or-nothing on empty cards,
    // even for a two-title ZIP. Verification never creates a destination.
    Outcome importSavesOnly(const std::filesystem::path &projects, const std::filesystem::path &archive, bool install);

    // The game whose saves these are: how its folders on the card start, its own folder there, how an exported file's name starts, and
    // how its save files' names start when they belong together (null: San Andreas' save files, each on its own).
    struct CardGame
    {
        const char *prefix = core::cards::sanAndreas.prefix, *folder = core::cards::sanAndreas.folder,
                   *exportName = core::cards::sanAndreas.archive, *saveFile = nullptr;
        // [stories] when a save file can be told from any other: its size, how it starts, and that its last four bytes are the sum of all
        // before them. 0: not checked, and no export of a single save (Bully)
        size_t saveSize = 0;
        const char *saveTag = "";
        const char *quickMark = nullptr; // the first line behind the game's bytes in its quick saves (util/quicksave_file.h)
        const char *title = nullptr;     // what the title is called in a message
        const CardGame *others = nullptr; // the launcher's other titles, to name the one a refused save belongs to
        int otherCount = 0;
        const char *gameId = "sa"; // canonical title for playtime metadata
        bool psv = false; // [stories] the import takes a .psv file (core/game.h psvSaves); off: a file like any other
    };
    // [stories] Every title's saves in one .zip: <id>/mc0/... as on the disk, the form of the backups the old GTA Stories phone app (up to
    // 0.3.4) made, so those can be restored too. A restore takes the folders of the cards that are in the file and leaves the others; the
    // cards of every title it touches are backed up first (before-restore-<date>, on that title's page), and nothing changes when the
    // file is damaged or one of those backups fails.
    struct TitleCard
    {
        std::string id; // the folder in the zip
        CardGame card;
        std::filesystem::path data;
    };
    Outcome exportTitles(const std::vector<TitleCard> &titles, const std::filesystem::path &dest); // the file, or a folder
    Outcome restoreTitles(const std::vector<TitleCard> &titles, const std::filesystem::path &file);

    void setCard(const CardGame &game); // before run(); San Andreas' without it
    sa_util::quicksave::Format quickFormat(); // how that game's quick saves are read

    // What a PS2 save looks like (the checks import makes), for the tests and for the file picker's hints
    constexpr unsigned kSaveSize = 202752;
    constexpr int kMaxSlots = 8;
}
