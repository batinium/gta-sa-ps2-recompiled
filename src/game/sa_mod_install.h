// [sa] Mod install for the phone and tablet apps (docs/MODS.md "On Android and iPad"): one implementation of "put this .zip,
// folder or single mod file into the mods folder", plus the list / switch / remove the apps' launchers show. Plain C++17 and
// the standard library only (no SDL, no game, no platform layer): the shared launcher calls it (launcher/model/mods_native.cpp:
// the Android and iOS apps' Mods page, and the desktop's --native-mods), the iOS app from Objective-C++ (src/ios/ios_mods.mm), and
// tests/mod_install checks it on a computer (tools/mod_install_check.py).
//
// The rules are tools/mods.py's (the desktop launcher's) and the game's own installer's (sa_modmgr.cpp), and the layout it
// makes is the one the loader reads (sa_mods.cpp): one folder per mod under the mods folder, wrapper folders stripped, a pack
// split into one mod per part, mod.ini keys appended (name, pack, installed_from). On top of those, for a phone:
//   - safety: zip entries with absolute paths, "..", drive letters, links or unsafe names refuse the whole install; limits on
//     entries, one file's size and the total; nothing is written outside <mods>/.staging until the layout is known, then each
//     mod folder is moved into place with one rename (a failure undoes the folders already moved); an existing folder is never
//     overwritten (a second "foo" becomes "foo-2"); the mods folder's own files (modmanager.ini, mods.ini) are never touched.
//   - native code refused: .so .dex .apk .jar .dylib .oat ... and any file whose first bytes are an ELF / Mach-O / DEX / Java
//     class header refuse the install. PC programs and plug-ins (.asi .dll .exe .cleo .bat ...) are not written (skipped,
//     counted in `notes`), as the game's installer does.
//   - only known file types are written (models, textures, collision, animations, data files, Lua and CLEO scripts, sounds,
//     text tables, .img archives, readme / ini / pictures); others are skipped and counted in `notes`.
//   - a single CLEO script (.cs .csa .csi .cs3 .cs4 .cm) becomes a mod of its own with the script in its cleo/ folder.
#pragma once

#include "game/sa_mod_limits.h" // the size rules

#include <cstdint>
#include <filesystem>
#include <functional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace gtasa::modinstall
{
    struct Limits
    {
        size_t maxEntries = 20000;                       // files in one zip / folder
        uint64_t maxFileBytes = kMaxFileBytes;           // one file
        uint64_t maxTotalBytes = kMaxTotalBytes;         // everything one install unpacks (a folder: Options::allowBig)
        uint64_t maxImgArchived = kMaxImgArchived;       // an .img out of an archive
        uint64_t maxImgFolder = kMaxImgFolder;           // an .img in a folder
    };

    // Raw deflate of `size` bytes into `out` (at most `limit` bytes). The game passes platform::inflate; the Android library
    // and the desktop test pass the zlib one of sa_mod_install_zlib.h.
    using Inflater = std::function<bool(const uint8_t *data, size_t size, size_t limit, std::vector<uint8_t> &out)>;

    struct Options
    {
        Limits limits;
        bool onePack = false;     // keep a pack (sub folders that each hold mod files) together as one mod
        bool allowBig = false;    // a folder over maxTotalBytes: the person said yes (else Result::askBig)
        bool fromInbox = false;   // `source` is an item of `modsRoot`/_install: a folder is read there, without a copy in between
        std::string sourceName;   // the name the user picked ("cool_car.zip"); default: the source's file name
        Inflater inflate;         // needed for deflated zip entries
    };

    struct Result
    {
        bool ok = false;
        std::string message;            // one or two plain sentences for the user
        std::vector<std::string> mods;  // folder names created under the mods folder
        std::vector<std::string> notes; // what was skipped on the way ("2 PC plugin / program files not installed")
        bool askBig = false;            // nothing was done: the folder is over the limit, `message` asks; again with allowBig
    };

    // Installs a .zip, a folder or a single mod file into `modsRoot` (created when missing). Blocking (call it off the UI
    // thread); thread-safe for different sources. Never throws.
    Result install(const std::filesystem::path &source, const std::filesystem::path &modsRoot, const Options &options);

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
    // says so, and "Install all" installs it. Waiting items are archives (.zip .7z .rar) directly in the mods folder, and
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
    // the installer's message means this device has nothing that can unpack that archive (a RAR filter, no library)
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
    };
    // [enabled] [priority] [allow] `key = value` lines in file order (both sides trimmed, nothing unquoted); a missing file
    // is empty
    ManagerIni readManagerIni(const std::filesystem::path &path);
    // the file's text: the header comment, then the three sections (an [allow] line with an empty value is left out).
    // Templated on the value type: the loader keeps enabled / priority as numbers.
    template <class Enabled, class Priority, class Allow>
    std::string managerIniText(const Enabled &enabled, const Priority &priority, const Allow &allow)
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
        return out.str();
    }

    // ---- the layout of an unpacked mod: shared with the game's own installer (sa_modmgr.cpp), which has its own file rules ----
    struct LayoutRules
    {
        std::function<bool(const std::filesystem::path &)> useful; // a mod file (models, data, scripts ...)
        std::function<bool(const std::filesystem::path &)> image;  // a picture (next to mod files it does not make a folder a mod)
        std::function<bool(const std::string &)> gameTree;         // a lower-case folder name of the game's tree (models, data ...)
    };
    struct LayoutMod
    {
        std::filesystem::path dir; // the folder below staging that becomes the mod
        std::string name, pack, title;
    };
    // The mods in the unpacked tree `staging`: wrapper folders (a single top folder, "GTA San Andreas/", "modloader/") are
    // stripped; a "modloader/" folder holds one mod per sub folder; a folder whose sub folders each hold mod files is a pack,
    // split into one mod per part ("<pack> - <part>", pack=<pack>) unless `onePack` (`packNote` lists the packs split); game-tree
    // folders or loose files make one mod named after the wrapper folder or `fallback`. Empty: no mod files.
    std::vector<LayoutMod> planLayout(const std::filesystem::path &staging, const std::string &fallback, bool onePack, const LayoutRules &rules,
                                      std::string &packNote);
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
    // a download site's id taken off the front of a file name: "1294601349_tvr_sagaris", "nJ9zJv3m_Tofas_2007" -> the rest
    std::string withoutSiteId(const std::string &stem);
    // "PC plugin / program", "native code", "system file", "other file type" ... or "" for a file that is written.
    std::string skipReason(const std::string &relLowerPath);
    // A path from an archive made safe: forward slashes, no empty / "." parts; false for "..", absolute, drive or control
    // characters.
    bool safeRelativePath(const std::string &name, std::string &out);
    // The first bytes of a file are an executable for a phone or a computer (ELF, Mach-O, DEX, Java class).
    bool looksNative(const uint8_t *head, size_t n);
}
