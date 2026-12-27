// Mods that replace a disc's files, for any PS2 game: the disc image as the game sees it, with the files of the mods folder in place of
// the disc's own. The image itself is never written. The mods folder is the mod manager's (mod_install.h): one folder per mod,
// modmanager.ini for on, off and order; a higher priority wins, a tie goes to the later name, as in San Andreas' loader.
//
// What a mod may hold:
//   - a whole file of the disc, by its path ("Config/dat/object.dat") or, when only one file of the disc has that name, by its name;
//   - a whole archive, an .img with its .dir: compared with the disc's entry by entry, and only what it changes or adds is taken, so
//     two mods that each bring the same archive live together and the later one wins only where both changed the same entry;
//   - one entry of an archive as a loose file ("1_01.lur"). A new entry goes to the archive its folder is named after, or to the one
//     that takes its file type (Archive::takes).
// Nothing has to fit in the place of what it replaces: a replaced file or entry gets sectors behind the end of the disc, where the game's
// own reads (by sector) find it. Sizes are limited by the disk and by what the game does with a file (the game's own part lifts that).
//
// Not here: how a game reads an archive into memory. No game's name or path either: they come in with Rules.
#pragma once

#include "disc/iso_image.h"
#include "runtime/ps2_disc_image.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace core::discfiles
{
    // An archive in two files: the .dir holds 32 bytes per entry (first sector and sector count, from the archive's start, then a name of
    // up to 23 characters), the .img the data (GTA III and Vice City have the same kind).
    struct Archive
    {
        const char *dir, *img;       // paths on the disc, '/' between the folders
        const char *takes = "";      // new loose entries of these types belong here: " .lur " (mod_kinds.h Kinds::files has the form)
        const char *copies = "";     // more places of the same .img on the disc, "|" between them: they get the same bytes, each at its own sectors
        bool tight = false;          // the game reads it as a whole: written without the holes of what was replaced
    };
    // [core] A mod's file the game takes in another form (a script's source, compiled) or another way (by a script loader of its own)
    struct Converted
    {
        enum Kind
        {
            Keep,     // as it is
            Used,     // the game uses it in its own way: counted, nothing goes over the disc
            Replaced, // the game gets `path` in its place, named `rel` (below the mod, '/' between folders)
            Broken    // it cannot be used: `error` says why, in one line
        } kind = Keep;
        std::filesystem::path path;
        std::string rel, error;
    };
    // [core] A file of many entries with its own index at the start (a game's sound streams): a 4-byte tag, a u32 count, then per entry
    // {u32 key, u32 offset from the file's start, u32 bytes}, sorted by key; the data starts at a sector. A mod's loose file of a type it
    // `takes`, in a folder named `folder`, replaces the entry of the same key or is added; the index is rebuilt, the disc's data is used
    // where it lies. The key of an entry's name (as it is, the game says whether case counts) comes from the game.
    struct IndexedFile
    {
        const char *file;          // path on the disc
        const char *folder;        // lower case: "speech"
        const char *takes;         // " .rsm "
        const char *copies = "";   // more places of the same file on the disc, "|" between them (each at its own sectors)
        uint32_t (*key)(std::string_view name) = nullptr;
    };
    struct Rules
    {
        std::vector<Archive> archives;
        std::vector<std::vector<std::string>> copies; // plain files the disc has several times: a mod's one is all of them (each at its own sectors)
        std::vector<std::string> fixed;               // files and folders ("OLF/") a mod cannot replace: the program itself
        const char *otherSystem = ""; // " .nif .nft ": an archive with such entries is another system's version of the game. Nothing of it goes
                                      // over the disc, whatever its name; ModUse says where it is, for its pictures (texture_swap.h)
        // [core] asked for every file of a mod first (mod folder name, the file, its path below the mod); none: all are kept
        std::function<Converted(const std::string &mod, const std::filesystem::path &file, const std::string &rel)> convert;
        std::vector<IndexedFile> indexed; // [core] files with their own index (IndexedFile)
    };

    // [core] A folder laid over the disc like a mod, but not in the mods folder and below every mod: content a game made from the
    // player's own files once (Bully's Scholarship Edition pack). Its files follow the same rules as a mod's.
    struct Layer
    {
        std::string name, title; // `name` stands for the mod folder's name in ModUse::folder
        std::filesystem::path root;
        // [core] files below this folder of the layer ("Disc") are disc files at their path below it, new paths too ("Disc/TXD/X.TXD"
        // is found as \TXD\X.TXD;1 though the disc has no such file). Empty: as a mod
        std::string newFiles;
    };

    struct ModUse // what became of one mod
    {
        std::string folder, title;
        bool layer = false;            // [core] a Layer, not a mod of the mods folder
        int files = 0;                 // whole files and entries the game gets from it
        int same = 0;                  // brought, but exactly the disc's own
        std::vector<std::string> lost;  // files a later mod replaces, and `lostTo` which one, in step
        std::vector<std::string> lostTo;
        std::vector<std::string> unused; // files that fit nothing on this disc
        std::vector<std::string> fixed;  // files of the program: not possible
        std::vector<std::string> broken; // [core] files that cannot be used, with why ("main.lua:12: 'end' expected")
        std::vector<std::filesystem::path> pictures; // loose pictures, and files of Rules::otherSystem's types: for texture_swap.h
        std::vector<std::pair<std::filesystem::path, std::filesystem::path>> otherArchives; // .dir and .img of another system
        std::set<std::string> types;     // what it changes: the file types, lower case (".lur")
    };

    struct DirRecord // an entry of an archive's .dir
    {
        std::string name; // as written
        uint32_t at = 0, sectors = 0; // from the .img's start
    };
    std::vector<DirRecord> parseDir(const std::vector<uint8_t> &raw);

    class Overlay final : public IPS2DiscImage
    {
    public:
        // Reads the mods folder once; `modsRoot` may be missing. The image must outlive this. `under`: [core] layers below the mods,
        // the first lowest
        Overlay(const gtasa::IsoImage &iso, const Rules &rules, const std::filesystem::path &modsRoot, const std::vector<Layer> &under = {});
        ~Overlay() override;

        bool findFile(std::string_view path, uint32_t &lsn, uint32_t &size, bool &isDirectory) const override;
        bool readBytes(uint64_t offset, size_t n, void *dst) const override;
        uint32_t totalSectors() const override;
        bool listDirectory(std::string_view path, std::vector<DirEntry> &out) const override;

        const std::vector<ModUse> &mods() const { return m_mods; } // the switched-on ones, in load order (layers first)
        bool changesAnything() const { return !m_files.empty(); }
        // of an archive as the game gets it (by its .dir path): how many entries, how many of them are new, the largest entry and the
        // whole image in bytes. The disc's own when no mod touches it. All 0 when the disc has no such archive.
        struct ArchiveSize
        {
            uint32_t entries = 0, added = 0;
            uint64_t largest = 0, bytes = 0;
        };
        ArchiveSize archiveSize(std::string_view dir) const;
        // one line per mod, for the log and the control channel
        std::string report() const;

    private:
        struct Source;  // a file of a mod, opened once
        struct Span     // sectors behind the end of the disc
        {
            uint32_t first = 0, sectors = 0;
            const Source *source = nullptr; // null: the disc itself, or `bytes`
            uint64_t at = 0, length = 0;    // where in the source (or the disc), and how much of it is there: zeroes after
            std::shared_ptr<const std::vector<uint8_t>> bytes;
        };
        struct Placed
        {
            uint32_t lsn = 0, size = 0;
        };
        struct Work; // what the constructor collects

        uint32_t place(Span span, uint64_t length); // the first sector it got
        // [core] DISTINCTCOPIES: another place of the same bytes as the spans from `firstSpan` on (laid out from sector `start`): a copy
        // the disc has under another name gets its own first sector, as on the disc, where a game may tell its files apart by that
        Placed mirror(size_t firstSpan, uint32_t start, uint32_t size);
        void placeWhole(const std::string &path, const Source &source);
        void placeArchive(Work &work, size_t index);
        void placeIndexed(Work &work, const IndexedFile &file, size_t index); // [core]
        bool readDisc(uint64_t offset, size_t n, void *dst) const;
        bool readSpan(const Span &s, uint64_t at, size_t n, uint8_t *dst) const;

        const gtasa::IsoImage &m_iso;
        uint32_t m_next = 0; // the next free sector
        std::vector<Span> m_spans; // by first sector
        std::map<std::string, Placed> m_files; // normalised path -> where it is now
        std::map<std::string, ArchiveSize> m_archives;
        std::vector<std::unique_ptr<Source>> m_sources;
        std::vector<ModUse> m_mods;
    };

    // The switched-on mods in the order they are laid over the disc (the last wins): folder names below `modsRoot`
    std::vector<std::string> modsInOrder(const std::filesystem::path &modsRoot);
    // What the launcher's Mods page says about each mod (mod_status.h): written to the mods folder at every start
    void writeResults(const std::filesystem::path &modsRoot, const Overlay &overlay);
}
