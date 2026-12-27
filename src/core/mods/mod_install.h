// [sa] Mod install for the phone and tablet apps (docs/MODS.md "On Android and iPad"): one implementation of "put this .zip,
// folder or single mod file into the mods folder", plus the list / switch / remove the apps' launchers show. Plain C++17 and
// the standard library only (no SDL, no game, no platform layer): the shared launcher calls it (launcher/model/mods_native.cpp:
// the Android and iOS apps' Mods page, and the desktop's --native-mods), the iOS app from Objective-C++ (src/ios/ios_mods.mm), and
// tests/mod_install checks it on a computer (tools/mod_install_check.py).
//
// The rules are tools/mods.py's (the desktop launcher's); the game's own installer (sa_modmgr.cpp) calls this one. The layout it
// makes is the one the loader reads (sa_mods.cpp): one folder per mod under the mods folder, wrapper folders stripped, a pack
// split into one mod per part, mod.ini keys appended (name, pack, installed_from). On top of those, for a phone:
//   - safety: zip entries with absolute paths, "..", drive letters, links or unsafe names refuse the whole install; what fits on the
//     disk is the only size limit (mod_limits.h); nothing is written outside <mods>/.staging until the layout is known, then each
//     mod folder is moved into place with one rename (a failure undoes the folders already moved); an existing folder is never
//     overwritten (a second "foo" becomes "foo-2"); the mods folder's own files (modmanager.ini, mods.ini) are never touched.
//     A .7z / .rar gets the same checks: a phone reads it with the built-in reader (src/util/unarc.h), a computer with an installed
//     unpacker (core/mods/mod_external.h) or, without one, the same reader.
//   - no program gets in: .so .dex .apk .jar .dylib .oat ..., any file whose first bytes are an ELF / Mach-O / DEX / Java class
//     header, PC programs and plug-ins (.asi .dll .exe .cleo .bat ...) are left out and counted in `notes`; the rest installs.
//   - only known file types are written (models, textures, collision, animations, data files, Lua and CLEO scripts, sounds,
//     text tables, .img archives, readme / ini / pictures); others are skipped and counted in `notes`.
//   - a single CLEO script (.cs .csa .csi .cs3 .cs4 .cm) becomes a mod of its own with the script in its cleo/ folder.
#pragma once

#include "core/mods/mod_external.h" // modext::Listed
#include "core/mods/mod_limits.h" // the size rules
#include "util/unarc.h" // the built-in .7z / .rar reader

#include <cstdint>
#include <filesystem>
#include <functional>
#include <istream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace core::modinstall
{
    // Raw deflate of `size` bytes into `out` (at most `limit` bytes). The game passes platform::inflate; the Android library
    // and the desktop test pass the zlib one of core/mods/mod_install_zlib.h.
    using Inflater = std::function<bool(const uint8_t *data, size_t size, size_t limit, std::vector<uint8_t> &out)>;
    // The same in pieces, for an entry of gigabytes (core/mods/mod_install_zlib.h, src/util/zip.h StreamInflater). Without one every entry
    // is unpacked in memory.
    using StreamInflater = std::function<bool(std::istream &in, uint64_t csize, uint64_t usize, const std::function<bool(const uint8_t *, size_t)> &sink)>;

    // [sa] Where an install is: for a launcher's progress bar (stage: check, space, unpack, sort, finish). Returning false from the
    // callback is Cancel: the install stops, undoes what it moved and answers "cancelled". Same numbers as tools/mods.py's @sa events.
    struct Progress
    {
        std::string stage;
        uint64_t bytesDone = 0, bytesTotal = 0;
        int modsDone = 0, modsTotal = 0;
        std::string mod; // the part being written or moved
    };
    // [sa] What a mod pack's recipe adds (docs/MOD_PACKS.md; tools/mods.py --pack-id --pack-name --pack-version --leave-off --priority)
    struct PackOptions
    {
        std::string id, name, version;
        std::vector<std::string> leaveOff;                    // parts installed but switched off (new ones only)
        std::vector<std::pair<std::string, int>> priority;    // PART -> load priority 0-100
        std::vector<std::string> skip;                        // parts of a PC game folder the player left out: the folder's name holds this
        std::vector<std::string> leaveOut;                    // files of these names (lower case) are not installed
        bool wholeArchive = false;                            // step whole_archive: mod.ini img_full=1 in every part (its own gta3.img ... is used)
        std::vector<std::string> archiveOf;                   // the same, only in the parts whose name holds one of these
        std::vector<std::string> replace;                     // mods of other packs with this in their name are set aside when this install brings one
    };
    // what a whole PC game folder left out: "models/", 4000 files, the bytes, why
    struct LeftOut
    {
        std::string what;
        uint64_t files = 0, bytes = 0;
        std::string why;
    };

    struct Options
    {
        bool onePack = false;     // keep a pack (sub folders that each hold mod files) together as one mod
        bool fromInbox = false;   // `source` is an item of `modsRoot`/_install: a folder is read there, without a copy in between
        std::string sourceName;   // the name the user picked ("cool_car.zip"); default: the source's file name
        Inflater inflate;         // needed for deflated zip entries
        StreamInflater inflateStream; // ... of any size; null: only in memory
        std::function<bool(const Progress &)> progress; // null: no progress; false returned: Cancel
        PackOptions pack;
    };

    struct Result
    {
        bool ok = false;
        std::string message;            // one or two plain sentences for the user
        std::vector<std::string> mods;  // folder names created under the mods folder
        std::vector<std::string> notes; // what was skipped on the way ("2 PC plugin / program files not installed")
        std::vector<LeftOut> left;      // a whole PC game folder: what was left out
        std::vector<std::string> leftOff, replaced; // parts switched off at first; older parts of the same pack set aside
        std::string pack;               // the group name the parts carry (pack=)
    };
    inline Result failedResult(std::string message)
    {
        Result r;
        r.message = std::move(message);
        return r;
    }

    // Installs a .zip, an Install Creator installer (.exe, read and never run: mod_clickteam.h), a folder or a single mod file into
    // `modsRoot` (created when missing). Blocking (call it off the UI thread); thread-safe for different sources. Never throws.
    Result install(const std::filesystem::path &source, const std::filesystem::path &modsRoot, const Options &options);

    // Extract a ZIP into a new private staging directory without applying a game's file layout.
    // Callers validate the staged contents before publishing them. Unsafe paths and links are refused.
    std::string stageZip(const std::filesystem::path &source, const std::filesystem::path &dest, const Options &options);

    // After an install that was stopped (killed, crashed, the power went). Before all its mods were in place it is undone: the new
    // ones go, the older parts of the pack come back. Once they were (the journal says "committed") only the rest of the work is done
    // and no mod is ever removed. The staging folder goes, so never call it while an install runs. The same journal file and rules as
    // tools/mods.py recover (tools/mods_crash_check.py stops both at every step). True: something was done. `clear` false: a file in
    // use is in the way, the next call goes on from there.
    bool recover(const std::filesystem::path &modsRoot, bool &clear);
    // Moves `from` to <beside the mods folder>/mods-removed/NAME (made now; "NAME-2" when taken), also to another volume. Empty and
    // `error` when it cannot.
    std::filesystem::path moveToRemoved(const std::filesystem::path &modsRoot, const std::filesystem::path &from, const std::string &name, std::string &error);
    std::string removedStamp(); // "20261213-101500": what the folders in mods-removed end with

    // What a launcher lists. `summary` is ready to show: "models, data · 12 files · 3.4 MB".
    struct ModEntry
    {
        std::string name;  // the folder name: the key for setEnabled / remove
        std::string title; // mod.ini name=, else the folder name
        bool enabled = true;
        size_t files = 0;
        uint64_t bytes = 0;
        std::string kinds; // "models, data, CLEO"
        std::string summary;
    };
    // The mods in `modsRoot` (folders not starting with '.'; a "modloader" folder's sub folders too), by name.
    std::vector<ModEntry> list(const std::filesystem::path &modsRoot);
    // One line per mod for the bridges: name TAB 1|0 TAB title TAB summary.
    std::string listText(const std::filesystem::path &modsRoot);

    // The same switch the in-game manager has: modmanager.ini [enabled] name=0|1 (other lines and [priority] kept).
    // Applies the next time the game starts (or after R in the manager). false + `error` for an unknown or unsafe name.
    bool setEnabled(const std::filesystem::path &modsRoot, const std::string &name, bool on, std::string &error);
    // Deletes the mod's folder (renamed out of the way first, so a half-deleted mod is never loaded) and its modmanager.ini
    // lines. Only a direct child folder of `modsRoot` (or of its modloader/ folder) can be removed.
    bool remove(const std::filesystem::path &modsRoot, const std::string &name, std::string &error);

    // ---- the inbox ----
    // [sa] ONE way to install on every platform: put the file in the mods folder (or in `mods/_install/`), the game finds it,
    // says so, and "Install all" installs it. Waiting items are archives (.zip .7z .rar, an Install Creator .exe) directly in the mods folder, and
    // anything (archives, folders, single mod files) in `mods/_install/`. A folder directly in the mods folder is already a
    // mod, not an inbox item. An item is ready when nothing in it changed for `settleSeconds` (a file still being copied waits).
    // A finished item moves to `mods/.installed/`; a hash list there (`hashes.txt`) keeps the same archive from installing twice
    // (it is moved away without installing). Plain std C++: the phone and tablet apps use the same functions.
    struct InboxItem
    {
        std::filesystem::path path;
        std::string name;  // file or folder name
        uint64_t bytes = 0;
        bool folder = false;
        bool duplicate = false; // installed before (same hash): inboxFinish() only moves it away
    };
    // The folder `mods/_install` (created when missing, with a short readme).
    std::filesystem::path inboxFolder(const std::filesystem::path &modsRoot);
    std::vector<InboxItem> inboxScan(const std::filesystem::path &modsRoot, int settleSeconds = 3);
    // After a successful install (or for a duplicate): moves the item to `mods/.installed/` and records its hash.
    bool inboxFinish(const std::filesystem::path &modsRoot, const InboxItem &item, bool record, std::string &error);
    // [sa] Phones and tablets: an item the game could not install is remembered in `mods/.installed/failed.txt` (by name and
    // content), so it is not tried or announced as new again and the launcher can say why. A computer records nothing (an
    // unpacker installed later must get its try). inboxFinish() and inboxForget() drop the record.
    void inboxMarkFailed(const std::filesystem::path &modsRoot, const std::filesystem::path &item, const std::string &reason);
    std::string inboxFailure(const std::filesystem::path &modsRoot, const std::filesystem::path &item); // "": none recorded
    void inboxForget(const std::filesystem::path &modsRoot, const std::string &name);
    // What the built-in .7z / .rar reader's answer means for the person, with what to do about it
    std::string unpackProblem(const sa_util::unarc::Status &status);
    // the installer's message means that archive cannot be unpacked here, whole as it is (a password, one part of several, an odd method)
    bool cannotUnpackHere(const std::string &message);
    // one line for the game's toast (about 120 characters at most)
    std::string failureToast(const std::string &name, const std::string &message);

    // ---- several archives at once: "keep them together as a pack?" ----
    // [sa] What a drop (or the inbox's "Install all") holds as items to install: an archive (.zip .7z .rar), a mod folder, a file. A
    // dropped FOLDER that only holds two or more archives (and no mod files of its own) is a folder of archives: its archives are the
    // items and its name the pack name's hint. `askPack`: two or more items, so the game offers to keep them together as a pack.
    struct DropPlan
    {
        std::vector<std::filesystem::path> items;
        std::string hint; // the folder of archives' name, "" otherwise
        bool askPack() const { return items.size() >= 2; }
    };
    DropPlan planDrops(const std::vector<std::string> &paths);
    // The name offered for the pack: the folder of archives' name; else what the items' names start with (site ids and the trailing
    // numbers, version words and separators taken off), when that is at least 3 letters; else "Mod pack".
    std::string suggestPackName(const std::vector<std::filesystem::path> &items, const std::string &hint);

    // ---- modmanager.ini: the in-game manager's switches, also read by the loader (sa_mods.cpp) and the launcher ----
    // (launcher/model/mods_native.cpp). One reader and one text form here instead of a copy in each.
    struct ManagerIni
    {
        std::vector<std::pair<std::string, std::string>> enabled, priority, allow; // allow: mod -> "perm,perm"
        std::vector<std::pair<std::string, std::string>> wins; // winner -> loser, a winner can stand there more than once (mod_rank.h)
    };
    // [enabled] [priority] [allow] [wins] `key = value` lines in file order (both sides trimmed, nothing unquoted); a missing file
    // is empty
    ManagerIni readManagerIni(const std::filesystem::path &path);
    // The player took the script access of the mod in `modDir` away (its [allow] line, mod_status.h accessRevoked)
    bool scriptsRevoked(const std::filesystem::path &modDir);
    // the file's text: the header comment, then the sections (an [allow] line with an empty value is left out, [wins] without a line too).
    // Templated on the value type: the loader keeps enabled / priority as numbers.
    template <class Enabled, class Priority, class Allow, class Wins>
    std::string managerIniText(const Enabled &enabled, const Priority &priority, const Allow &allow, const Wins &wins)
    {
        std::ostringstream out;
        out << "; written by the in-game mod manager; it overrides mods.ini, modloader.ini and mod.ini\n[enabled]\n";
        for (const auto &kv : enabled)
            out << kv.first << "=" << kv.second << "\n";
        out << "\n[priority]\n";
        for (const auto &kv : priority)
            out << kv.first << "=" << kv.second << "\n";
        out << "\n[allow]\n";
        for (const auto &kv : allow)
            if (!kv.second.empty())
                out << kv.first << "=" << kv.second << "\n";
        if (!wins.empty())
            out << "\n[wins]\n";
        for (const auto &kv : wins)
            out << kv.first << "=" << kv.second << "\n";
        return out.str();
    }

    // ---- the layout of an unpacked mod: shared with the game's own installer (sa_modmgr.cpp), which has its own file rules ----
    struct LayoutRules
    {
        std::function<bool(const std::filesystem::path &)> useful; // a mod file (models, data, scripts ...)
        std::function<bool(const std::filesystem::path &)> image;  // a picture (next to mod files it does not make a folder a mod)
        std::function<bool(const std::string &)> gameTree;         // a lower-case folder name of the game's tree (models, data ...)
        bool gameFolder = false; // [sa] modloader/ and CLEO/ side by side (a whole PC game folder reduced to its mods): one mod per
                                 // modloader/ folder, CLEO/ one more and one per script set in it (the set's folder is moved
                                 // next to CLEO/), priorities from modloader.ini (the in-game installer leaves it off)
    };
    struct LayoutMod
    {
        std::filesystem::path dir; // the folder below staging that becomes the mod
        std::string name, pack, title;
        int rank = -1;               // modloader.ini's priority for it (0-100), -1: none
        bool gameFolderPart = false; // came out of a whole PC game folder (its pack= is the file's name unless the recipe names it)
    };
    // The mods in the unpacked tree `staging`: wrapper folders (a single top folder, "GTA San Andreas/", "modloader/") are
    // stripped; a "modloader/" folder holds one mod per sub folder; a folder whose sub folders each hold mod files is a pack,
    // split into one mod per part ("<pack> - <part>", pack=<pack>) unless `onePack` (`packNote` lists the packs split); game-tree
    // folders or loose files make one mod named after the wrapper folder or `fallback`. Empty: no mod files.
    // [bully] A mod made of the game's own folders: its other folders with mod files, each a version of it to switch on instead
    // (folder, "<folder> - <sub folder>"), deepest first. None when it has no folder of the game's tree. Used by planLayout when
    // the game's kinds have versionFolders.
    std::vector<std::pair<std::filesystem::path, std::string>> versionFolders(const std::filesystem::path &dir, const LayoutRules &rules);
    std::vector<LayoutMod> planLayout(const std::filesystem::path &staging, const std::string &fallback, bool onePack, const LayoutRules &rules,
                                      std::string &packNote);
    // A zip inside the unpacked tree that holds only sounds in bank folders (Bank_076/sound_001.wav, GENRL/Bank_...) is
    // unpacked into the mod it came with (tools/mods.py add_sound_zips); with no other mod file the sounds make a mod
    // named `fallback`. Call it on what planLayout returned.
    void addSoundZips(const std::filesystem::path &staging, const std::string &fallback, std::vector<LayoutMod> &outs, const Options &options);
    // Is this list of relative paths (a zip's entries, a folder's files) a whole PC game folder holding modloader/? (the game's own
    // folders or an .exe next to it, at the top or one or two wrapper folders down; the rule the installer uses, so a recipe's
    // "game_folder" recognition agrees with what the install then does)
    bool isGameFolder(const std::vector<std::string> &relPaths);
    // What an install would take out of a whole PC game folder (a zip's entries or a folder's files with their sizes): one line per
    // part of modloader/ (its folder's name) and one for CLEO/, with what it takes on the disk.
    // Empty when the list is not a PC game folder. For a page that says the size and offers to leave a part out (PackOptions::skip).
    struct GamePart
    {
        std::string name; // "RoSA Project Evolved v1.2", "CLEO"
        uint64_t files = 0, bytes = 0;
    };
    std::vector<GamePart> gameFolderParts(const std::vector<std::pair<std::string, uint64_t>> &files);
    // What is in a .7z / .rar: by an unpacker installed on this computer, else by the built-in reader (src/util/unarc.h). Folders are left
    // out; the names are as the archive has them. `scratch`: a folder for a tool's output, else the system's. false: nothing can read it,
    // and `why` says what is wrong with it.
    bool packedFiles(const std::filesystem::path &archive, std::vector<modext::Listed> &files, const std::filesystem::path &scratch, std::string *why);
    // a folder's entries, sorted (empty when it can't be read)
    std::vector<std::filesystem::path> children(const std::filesystem::path &dir);
    // `key=value` lines appended to the mod folder's mod.ini (pairs with an empty value are left out)
    void appendIni(const std::filesystem::path &modDir, const std::vector<std::pair<std::string, std::string>> &kv);
    // a logo / cover / preview / icon .png at the top of `staging` (kept as the mod's preview.png); empty when there is none
    std::filesystem::path rootPreview(const std::filesystem::path &staging);

    // ---- the pieces, for the game's own installer and the tests ----
    // the loader's file kinds by lower-case extension (".dff"; sa_mod_formats.cpp defaults, tools/mods.py): what the disc has
    // (models, textures, collision, animations, pictures), data files, sounds / text tables
    bool isDisc(const std::string &ext);
    bool isData(const std::string &ext);
    bool isAudio(const std::string &ext);
    // a file that makes a folder a mod (a model, data, a script, an .img ...; not a picture), by its path in an archive
    bool isModFile(const std::string &rel);
    // a folder of the game's own tree by its lower-case name ("models", "data"): inside a mod, never a mod of its own
    bool isGameTreeFolder(const std::string &lowerName);
    // a download site's id taken off the front of a file name: "1294601349_tvr_sagaris", "nJ9zJv3m_Tofas_2007" -> the rest
    std::string withoutSiteId(const std::string &stem);
    // "PC plugin / program", "phone / computer program", "system", "other" ... or "" for a file that is written.
    std::string skipReason(const std::string &relLowerPath);
    // A path from an archive made safe: forward slashes, no empty / "." parts; false for "..", absolute, drive or control
    // characters.
    bool safeRelativePath(const std::string &name, std::string &out);
    // The first bytes of a file are an executable for a phone or a computer (ELF, Mach-O, DEX, Java class).
    bool looksNative(const uint8_t *head, size_t n);
}
