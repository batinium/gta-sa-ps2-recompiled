// [sa] Mod read redirect (docs/MODS.md): files in a "mods" folder replace files of the disc image by NAME, below the game.
//
// The game reads everything by (LBA, sector count), and it parses the ISO 9660 directories itself (sectors 16, 261 ...).
// This layer sits between the runtime's disc interface and the ISO:
//   - gta3.img entries (infernus.dff ...): the game streams them from two copies of the archive (MODELS/GTA3.IMG and the
//     second-layer MODELS/GTA3_1.IMG); the override's bytes are laid over the entry in both. An entry the file outgrows is
//     moved behind the end of the archive: the archive directory the game reads at boot is patched, and both archives are
//     given virtual locations past the end of the image so that the extension exists in both copies;
//   - [sa] entries of the other archives (MODELS/CUTSCENE.IMG, MODELS/PLAYER.IMG, MODELS/GTA_INT.IMG, ANIM/CUTS.IMG), by
//     name when gta3.img has no entry of that name: laid over the entry in place (a file bigger than the entry is refused:
//     these archives are not moved); a PC-format model goes to the host drawer like a gta3.img one. SA_MODS_OTHERIMG=0:
//     not matched (as before);
//   - loose files (DATA/HANDLING.CFG ...): the ISO directory record the game reads and the host's findFile point at a
//     virtual slot behind the image that holds the file.
// Nothing happens without override files: reads go straight to the ISO.
#pragma once

#include "disc/iso_image.h"
#include "game/sa_mapmods.h"
#include "game/sa_newids.h"
#include "game/sa_newweapons.h"
#include "game/sa_owncars.h"
#include "runtime/ps2_disc_image.h"
#include "util/u8path.h" // u8 / pathOf: a path as UTF-8 text and back

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gtasa::mods
{
    // Where the mods live: SA_MODS_DIR, else "mods_dir=" in sa.ini, else <dataDir>/mods. Empty = the feature is off (SA_MODS=0).
    std::filesystem::path rootDirectory(const std::filesystem::path &dataDir, const std::filesystem::path &iniPath);

    // [sa] Where text tables from an own European disc go (TEXT/FRENCH.GXT ...): SA_LANGUAGES_DIR, else <dataDir>/languages.
    // Empty = off (SA_LANGUAGES=0). docs/SETTINGS.md "Game language".
    std::filesystem::path languagesDirectory(const std::filesystem::path &dataDir);

    class ModDisc;
    // Main thread: registers the control commands `mods list` / `mods reload` and makes the object visible to current().
    void install(ModDisc *mods);
    ModDisc *current(); // null = the feature is off

    class ModDisc
    {
    public:
        // Scans the folder once (before the game reads anything): that decides whether the archives are moved.
        // languagesDir [sa]: text tables of an own European disc (languagesDirectory()); empty = none
        ModDisc(const IsoImage &iso, std::filesystem::path root, std::filesystem::path languagesDir = {});

        // false while there are no override files at all (the read path is then not touched)
        bool active() const { return m_active.load(std::memory_order_relaxed); }
        // The image's size including the virtual sectors (only meaningful while active()).
        uint32_t totalSectors() const;

        // Where the game finds this disc file (normalized path): true = it was moved / replaced, lsn and size replaced.
        bool findFile(const std::string &normalizedPath, uint32_t &lsn, uint32_t &sizeBytes) const;
        // [sa] A short hex fingerprint of the mod file that replaces this loose disc file (normalized path), "" when the disc's
        // own file is used. Saves of the PS2 game hold script state (instruction pointers) that only fits the disc's main.scm.
        std::string looseFingerprint(const std::string &normalizedPath) const;
        std::vector<uint8_t> looseBytes(const std::string &normalizedPath) const; // [sa] a copy of that loose file (empty: the disc's)
        std::string looseMod(const std::string &normalizedPath) const; // [sa] the mod that serves that loose file ("": the disc's)
        // [sa] Where this disc file is now: a mod's slot (findFile) or the disc's own place. false = no such file. The hot reload
        // (sa_hotreload.cpp) writes it into the game's table of known files.
        bool locate(const std::string &normalizedPath, uint32_t &lsn, uint32_t &sizeBytes) const;
        // Directory listing entries (leaf names inside dirPath): replaced like findFile.
        void patchListing(std::string_view dirPath, std::vector<IPS2DiscImage::DirEntry> &entries) const;
        // The whole read: ISO bytes, then the overrides laid over them. Returns what the ISO read returned (true for reads
        // that lie entirely in virtual sectors).
        bool read(uint64_t offset, size_t byteCount, void *destination) const;

        // Rescans the folder (control command `mods reload`). Returns a one-line summary.
        std::string reload();
        // `mods list`: the mods and their files, ";;" separated.
        std::string list() const;
        // Name of the gta3.img entry at this sector offset inside the archive as the game knows it, "" = none.
        std::string imgEntryAt(uint32_t sectorOffset) const;
        // Was this entry replaced by a mod at any time in this run (its streamed copy may still be a modded one)?
        bool touchedImg(const std::string &name) const;
        uint64_t servedReads() const { return m_servedReads.load(); }

        // [sa] Mod manager (sa_modmgr.h): what the last scan did with every file of every mod.
        enum class FileStatus
        {
            Loaded,      // laid over a disc file / archive entry
            Merged,      // a data file merged with others (or the disc's)
            Overridden,  // replaced by a mod with a higher priority (`by`)
            Duplicate,   // [sa] a second copy of a file inside the SAME mod: informational (the last copy is kept), never a conflict
            Script,      // a Lua script of the mod
            PcFormat,    // PC-format model / texture: not loaded (needs the host drawer) or loaded by it (detail says)
            Unsupported, // a PC program, CLEO script or archive: never run
            Unmatched,   // matches nothing on the disc
            Skipped,     // too big, unreadable, ignored by an ignore list or refused later
            Disabled,    // the mod is off
            Planned,     // a kind of mod the manager knows but the loader cannot use yet (loose textures, animation packs)
        };
        struct FileReport
        {
            std::string rel;    // path inside the mod folder
            std::string ext;    // ".dff"
            std::string what;   // "model" ...
            std::string target; // disc path / archive entry the file is for ("" if none)
            std::string detail; // why, in a sentence
            std::string by;     // Overridden: the mod that wins
            FileStatus status = FileStatus::Unmatched;
            uint64_t bytes = 0;
            bool restart = false; // [sa] the game reads this file once at start (a data file, a new archive, a new model): a change needs a restart
        };
        struct ModReport
        {
            std::string name;
            bool enabled = true;
            size_t files = 0; // files that took effect (loaded or merged)
            std::filesystem::path dir; // [sa] M3
            int priority = 50;
            std::string reason;       // why it is off ("modmanager.ini", "mod.ini enabled=0", "mods.ini disable", "priority 0")
            // from mod.ini: name= author= version= description= icon= (a preview image; else preview.png / icon.png in the folder) category=
            std::string title, author, version, description, preview, category, pack; // pack= the archive pack a mod was split from
            // [sa] mod.ini / mod.json: id= (a name other mods refer to), requires= (ids / names of mods this one needs), update_url=
            // (shown only: nothing is downloaded), homepage=; `missing` is what `requires` names that is not installed or is off
            std::string id, updateUrl, homepage;
            std::vector<std::string> needs, missing;
            bool hasScripts = false, scriptAccess = true; // [sa] CLEO or Lua scripts; the player did not take their access away
            // [sa] ships a PC copy of a whole game archive (over 2000 entries); wholeImgOn: mod.ini img_full says to use it
            bool wholeImg = false, wholeImgOn = false;
            std::string layout;       // "loose files (Mod Loader style)", "game tree (models/ data/ ...)", "scripts", ""
            std::vector<FileReport> entries;
        };
        struct Conflict
        {
            std::string target; // disc path / archive entry
            std::string winner;
            std::vector<std::string> losers;
            std::string note; // "merged: 2 lines differ" ...
            bool merged = false;
            // what decided: the load order, a single file against one in a game archive (core/mods/mod_rank.h), the player's choice between those
            enum class By { Order, Single, Choice } by = By::Order;
        };
        std::vector<ModReport> reports() const; // load order: lowest priority first, so the last of a conflict wins
        std::vector<Conflict> conflicts() const;
        // Manager state (mods/modmanager.ini); each call rewrites the file, `reload()` applies it.
        bool setEnabled(const std::string &mod, bool on);
        // [sa] grants / revokes a permission for one mod (modmanager.ini [allow]); false for an unknown mod
        bool setScriptAccess(const std::string &mod, bool on);
        bool movePriority(const std::string &mod, int direction); // +1 = load later (wins more), -1 = earlier; false at the end
        // The loose / archive files the game reads differ from those it booted with: a restart applies them.
        bool restartNeeded() const;
        // [sa] true when THIS mod ships a file that only a restart applies (a data file, a new archive or new model ids). A mod of
        // scripts, sounds, textures or models of existing ids is false even while another mod waits for a restart.
        bool modNeedsRestart(const std::string &mod) const;
        uint64_t generation() const { return m_gen.load(); } // changes with every scan


        // [sa] M3: the enabled mods in load order (later wins), for the script layer (sa_lua.h).
        struct ModEntry
        {
            std::string name;
            std::filesystem::path dir;
        };
        std::vector<ModEntry> enabledMods() const;
        // [sa] where each mod's text IPL lines place things (mapmods::Remapper::placed), by mod name; the trainer's Mod places page
        std::map<std::string, mapmods::Remapper::ModPlaced> placements() const;
        // [sa] the bounds of every collision entry the enabled mods serve, by the model's name key (CBaseModelInfo +4)
        std::unordered_map<uint32_t, std::array<float, 10>> colBounds() const;
        const std::filesystem::path &root() const { return m_root; }

        // [sa] PC-format models / texture dictionaries a mod ships for gta3.img entries (never served to the game: the host
        // model drawer, sa_moddraw.h, draws them in place of the disc's model). Lowercase entry name -> mod + bytes.
        struct PcFile
        {
            std::string mod;
            std::shared_ptr<const std::vector<uint8_t>> data; // null: not kept in memory, read `path` when needed
            std::filesystem::path path;
            uint64_t bytes = 0;
            int64_t stamp = 0; // the file's modification time (a changed file is read again after a rescan)
            bool loose = false; // a loose disc file (models/generic/vehicle.txd), not an archive entry
            // [sa] a file inside a mod's .img archive, read in place (sa_imgtxd.h readFileOrRange): `length` bytes of `path` from `offset` (0: the whole file)
            uint64_t offset = 0, length = 0;
            // [sa] TXDFILL: the other mods' dictionaries of this name, the next one in line first (null: none); sa_moddraw.cpp fills gaps from them
            std::shared_ptr<const std::vector<PcFile>> below;
            std::string belowId() const // which ones they are ("" for none)
            {
                std::string s;
                if (below)
                    for (const PcFile &f : *below)
                        s += f.id() + "|" + std::to_string(f.stamp) + "|";
                return s;
            }
            std::string id() const { return sa_util::u8(path) + (length ? "@" + std::to_string(offset) : std::string()); } // which file / entry it is
        };
        std::unordered_map<std::string, PcFile> pcFiles() const;
        // [sa] disc dictionary -> the mods' PC dictionary that holds its shared textures (`txdp` lines; sa_imgtxd.h), lowercase, no extension
        std::unordered_map<std::string, std::string> txdParents() const;
        // [sa] The disc's own bytes of a gta3.img entry (as on the ISO, whatever a mod replaced); `otherArchives`: else of an
        // entry of that name in one of the other archives (cutscene.img ...). false = no such entry.
        bool discImgEntry(const std::string &lowerName, std::vector<uint8_t> &out, bool otherArchives = false) const;
        // [sa] the texture dictionary the disc's map IDE files give a model (lowercase names, no extension); "" = none
        std::string discDictionaryOf(const std::string &lowerModel) const;
        // [sa] the dictionaries of a map model of `mod`, the nearest first: the one its IDE line names (the mod's own, else the disc's, else
        // another mod's), then the parents (txdp lines). Lowercase, no extension
        std::vector<std::string> dictionariesOf(const std::string &lowerModel, const std::string &mod) const;
        // [sa] the mods' new weapon models with a console stand-in dictionary: dictionary (discImgEntry(<it>.txd)), model name
        std::vector<std::pair<std::string, std::string>> newWeapons() const;
        bool isNewModel(const std::string &lowerName) const; // [sa] a mod's object the disc does not have (discImgEntry gives its stand-in)
        // [sa] CARLOGIC: the logic stand-in DFF served in place of that vehicle entry (sa_carlogic.h); false = the disc's entry is served
        bool logicStandIn(const std::string &lowerName, std::vector<uint8_t> &out) const;
        // [sa] Texture index (sa_texmod.h): the disc's gta3.img entry names ending in `ext` (".txd"), the disc's loose files
        // (normalized paths) ending in it, and a loose file's disc bytes.
        std::vector<std::string> discImgNames(const std::string &lowerExt) const;
        std::vector<std::string> discInteriorNames(const std::string &lowerExt) const; // the same of gta_int.img (names gta3.img lacks)
        std::vector<std::string> discCutsceneNames(const std::string &lowerExt) const; // [sa] CUTCAR: the entries of cutscene.img
        std::vector<std::string> discLooseFiles(const std::string &lowerExt) const;
        bool discLooseFile(const std::string &normalizedPath, std::vector<uint8_t> &out) const;
        // [sa] Text tables the disc lacks, served from the languages folder
        // true when the game can read TEXT/<file> ("FRENCH.GXT"): on the disc, or from the languages folder (scanned)
        bool hasLanguageTable(const std::string &file) const;
        // [sa] Sound mods (sa_sfxmod.h): `bytes` of a disc file from `offset` (false = no such file / out of range).
        bool discLooseRange(const std::string &normalizedPath, uint64_t offset, size_t bytes, std::vector<uint8_t> &out) const;

    private:
        std::shared_ptr<const mapmods::Remapper> discIdes() const; // [sa] the disc's map IDE files, read once
        struct File
        {
            std::string mod;
            std::filesystem::path path;
            std::shared_ptr<const std::vector<uint8_t>> data;
            bool whole = false; // [sa] M3: the mod's mod.ini says merge=0 (replaces data files whole)
        };
        using ModInfo = ModReport;
        struct Snapshot
        {
            std::unordered_map<std::string, File> img;   // key: entry name, lowercase
            std::unordered_map<std::string, File> added; // [sa] M4: new archive entries (names the disc does not have), lowercase
            std::unordered_map<std::string, File> loose; // key: IsoImage::normalizePath
            std::vector<ModInfo> mods;
            std::vector<std::string> unmatched; // "mod/relative path"
            std::vector<std::string> merges;    // [sa] M3: one line per merged data file (+ conflicts)
            std::unordered_map<std::string, PcFile> pc; // [sa] PC-format .dff / .txd for the host drawer
            std::unordered_map<std::string, std::string> txdParents; // [sa] child dictionary -> parent (sa_imgtxd.h)
            std::unordered_map<std::string, std::string> modTxdOf, modTxdParents; // [sa] Remapper::modDictionaries of the mods' IDE files
            std::unordered_map<std::string, std::shared_ptr<const std::vector<uint8_t>>> logic; // [sa] CARLOGIC: the stand-in DFF served as the disc entry (key: entry name)
            std::vector<Conflict> conflicts;    // [sa] mod manager
            // [sa] new IDs (sa_newids.h): the console stand-in the game reads for a new PC-format model (lowercase entry name),
            // and what the scan made of every new model (published by adopt)
            std::unordered_map<std::string, std::shared_ptr<const std::vector<uint8_t>>> standIn;
            std::vector<newids::NewModel> newModels;
            std::vector<owncars::Handling> carHandling; // [sa] added vehicles with a handling line / a sound line of their own (sa_owncars.h)
            std::vector<owncars::AudioRow> carSounds;
            std::vector<std::pair<std::string, std::string>> newWeapons; // [sa] stand-in dictionary -> model
            std::map<std::string, uint32_t> animPacks; // [sa] animation files the disc does not have: name -> animations
            std::vector<std::string> newNotes;
            std::vector<std::pair<int, int>> weaponSwaps; // [sa] a disc weapon's model id, the one a mod's weapon.dat line gives it
            std::vector<newweapons::Type> newWeaponTypes; // [sa] weapon.dat names the game does not have (sa_newweapons.h)
            std::map<std::string, mapmods::Remapper::ModPlaced> placed; // [sa] Mod places page
            std::unordered_map<uint32_t, std::array<float, 10>> colBounds; // [sa] the mods' collision entries' bounds, by the model's name key (sa_mapcol.cpp)
            std::unordered_map<std::string, File> side; // [sa] entries of the other archives (cutscene.img ...), lowercase
            struct SideRepl
            {
                int archive;
                uint32_t off, sectors; // the entry, sectors from its archive's start
                const File *file;      // in `side`
            };
            std::vector<SideRepl> sideRepl; // [sa] made by adopt(): the entries served in place, by archive and offset
        };
        struct ImgEntry
        {
            uint32_t off = 0, sectors = 0; // original, sectors from the archive start
            std::string name;              // lowercase
        };
        struct Ext // an entry moved behind the end of the archive
        {
            uint32_t rel, sectors;
            int img;
        };
        struct FileSlot // a loose file's virtual location
        {
            uint32_t lba, sectors;
            std::string key;
        };
        struct Archive // one of the two copies of gta3.img
        {
            std::string key;      // normalized disc path
            uint32_t realLba = 0; // on the image
            uint32_t lba = 0;     // where the game finds it (== realLba unless moved)
            uint32_t bytes = 0;   // size of the file
        };
        struct DirRec
        {
            uint64_t byteOffset; // of the record on the disc
            std::string key;     // normalized path of the file it names
        };

        // [sa] another archive matched by entry name (cutscene.img ...): entries replaced in place only
        struct SideArchive
        {
            std::string key;     // normalized disc path
            std::string label;   // "cutscene.img"
            uint32_t lba = 0, bytes = 0;
            std::vector<ImgEntry> entries;
            std::unordered_map<std::string, int> byName;
        };
        int sideOf(const std::string &lowerName) const; // the archive holding an entry of that name (-1 none)
        // [sa] the entry names of the side archive `label` ending in `lowerExt` (notInGta3: those gta3.img lacks)
        std::vector<std::string> sideNames(const char *label, const std::string &lowerExt, bool notInGta3) const;

        void loadArchives();
        void loadSideArchives();
        void loadDirectoryRecords();
        std::shared_ptr<Snapshot> scan(std::string &log) const;
        void adopt(const std::shared_ptr<Snapshot> &snap, bool initial, std::string &summary);
        void keepBootSet(Snapshot &snap, std::map<std::string, std::string> &wanted); // [sa] BOOTSET: what a reload must leave as it was at start
        std::string rescan(bool initial);
        bool target(const std::string &key, uint32_t &lba, uint32_t &size, const Snapshot &snap) const; // m_mutex held
        uint32_t windowSectors() const; // size of an archive in the game's address space
        void serveArchive(const Archive &a, const Snapshot &snap, uint64_t relByte, size_t count, uint8_t *dst) const;
        void serveEntryBytes(int img, const std::vector<uint8_t> *data, uint64_t at, size_t count, uint8_t *dst) const;

        void addLanguageTables(Snapshot &snap) const; // [sa] the languages folder's tables the disc lacks
        // [sa] effects of mods (sa_fxmod.h): the .fxs files (mod, path) into MODELS/EFFECTS.FXP, their new pictures into MODELS/EFFECTS.TXD
        void addEffects(Snapshot &snap, const std::vector<std::pair<std::string, std::filesystem::path>> &fx) const;
        const IsoImage &m_iso;
        std::filesystem::path m_root, m_langDir;
        std::atomic<bool> m_active{false};
        std::atomic<uint64_t> m_gen{1};
        mutable std::mutex m_mutex;
        std::shared_ptr<const Snapshot> m_snap; // guarded by m_mutex
        std::shared_ptr<const Snapshot> m_bootSnap; // [sa] BOOTSET: the scan the game started with
        uint32_t m_bootMapSum = 0;
        mapmods::SaveOrder m_bootSaveOrder;
        mutable std::atomic<uint64_t> m_servedReads{0};
        bool m_logTrace = false, m_logAll = false;

        // MODELS/GTA3.IMG and its second-layer copy MODELS/GTA3_1.IMG (the game reads from both)
        std::vector<Archive> m_arch;
        uint32_t m_imgSectors = 0;
        bool m_virtual = false; // the archives were moved behind the image (decided at startup)
        std::vector<ImgEntry> m_img;
        std::unordered_map<std::string, int> m_imgByName;
        std::vector<int> m_imgByOff; // indices sorted by original offset
        std::vector<int> m_imgExt;   // per entry: index into m_ext, or -1
        std::vector<Ext> m_ext;      // ascending by rel
        uint32_t m_extNext = 0;
        uint32_t m_origCount = 0; // directory entries of the disc's archive; more are entries added by mods
        std::set<std::string> m_touched; // entry names that had an override at some scan
        std::vector<SideArchive> m_side; // [sa]
        bool m_sideServed = false;       // [sa] some scan replaced an entry of them

        // loose files
        std::unordered_map<std::string, int> m_fileSlotOf; // normalized path -> index into m_fileSlots (the latest)
        std::vector<FileSlot> m_fileSlots;                 // ascending by lba
        uint32_t m_fileBase = 0, m_fileNext = 0; // virtual slots for loose files start behind the image (and the moved archives)
        std::vector<DirRec> m_dirRecs; // every disc file's ISO directory record, ascending by byteOffset
        std::unordered_map<std::string, std::vector<std::string>> m_basenames; // lowercase file name -> normalized disc paths
        uint32_t m_realTotal = 0;
        std::map<std::string, std::string> m_bootParts, m_curParts; // per loose file: "mod:size" the game booted with / of the last scan (restartNeeded)
    };
}
