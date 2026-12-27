// [sa] PC map and object mods: model ids by name (docs/MODS_MAPS.md).
//
// A PC map mod's IDE and IPL files use the PC game's model ids, and the PS2 game's ids differ (the disc numbers its models in its
// own order: LAe's `laeskateparkLA` is 5390 on the PC and 5310 on the PS2). Names are the same, so the mods layer rewrites the id of
// every IDE line and every text IPL `inst` line by the MODEL NAME:
//   - a name the disc has: the disc's id (an IDE line then changes that model's draw distance / flags as the PC mod meant, an IPL
//     line places that model);
//   - a name the disc does not have (a new object): a free PS2 slot when the mod ships a model the game can load (the mods layer
//     says so through `newModelOk`); else an IDE line is left out and an IPL line is placed on a harmless placeholder model (the
//     lines after it keep their LOD index).
// Pure text functions: no game, no disc image. SA_MAPMODS=0 turns the whole layer off.
#pragma once

#include "game/sa_wideids.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gtasa::mapmods
{
    bool enabled(); // SA_MAPMODS=0: off
    // [sa] number of text IPL `inst` lines of the enabled mods (set once the mods' files are scanned; 0: none): sa_limits.cpp sizes the
    // game's ptr node pools from it (a mod that replaces the city's IPLs puts every LOD and building of an area in the world at once)
    size_t modIplInstLines();
    void setModIplInstLines(size_t n);
    // a number that stands for the enabled mods' own map placements, the same for the same files in any order; 0: none (multiplayer compares it)
    uint32_t mapSum();
    void setMapSum(uint32_t sum);
    // SA_MAPMODS_OBJECTS=0: no new objects (names the disc does not have get no slot, a mod's own IDE / IPL / COL files are not
    // served as new disc files); the id remap of disc names stays on
    bool objectsEnabled();
    bool animEnabled(); // [sa] SA_MAPMODS_ANIM=0: new `anim` objects (animated ones) are left out, as before
    // The PS2 model-info store for `objs` lines (CModelInfo::AddAtomicModel) holds 13980 entries and the disc uses 13899 of them; the
    // game's store is enlarged by at least this many entries for new objects (follows wideids::kIdExtra + disc gaps; SA_NEWIDS_ATOMS_MAX overrides in sa_newids.cpp)
    constexpr int kExtraAtomicModels = std::max(512, static_cast<int>(::gtasa::wideids::kIdExtra) + 512);

    // [sa] MAPSAVE (docs/MODS_MAPS.md "Saves and map mods"): a save names buildings by their place in the game's pools and spray tags by
    // their number, both in the order of the text IPL lines. The served IPL files mark the lines the disc does not have, in bits of the
    // area field the game does not use; src/game/sa_mapsave.cpp takes the marks off when the line is loaded and puts those entities
    // behind the disc's. SA_MAPSAVE=0: no marks, the old order.
    bool saveOrderEnabled();
    constexpr uint32_t kMarkGapShift = 16u, kMarkGapMax = 128u; // bits 16..22: which of SaveOrder::gaps (with kMarkGap)
    constexpr uint32_t kMarkNew = 1u << 24;     // a line the disc does not have
    constexpr uint32_t kMarkMoved = 1u << 25;   // the disc's line, moved by the mod (builds up to 0.1.1 placed both)
    constexpr uint32_t kMarkGap = 1u << 26;     // first line of a file that is not the disc's: the disc's lines are left out here
    constexpr uint32_t kMarkKeepTag = 1u << 27; // new line whose spray tag still counts (a file that is not the disc's)
    constexpr uint32_t kMarkAny = 0x0FFF0000u;
    struct SaveOrder
    {
        std::vector<std::vector<int>> gaps; // model ids of the disc's lines a mod's file leaves out, in the disc's order
        size_t newLines = 0;
    };
    // the served text IPL with the marks; `disc`: the disc's file of that name (nullptr: none). Same line count. Pure text.
    std::vector<uint8_t> markSaveOrder(const std::vector<uint8_t> &served, const std::vector<uint8_t> *disc, SaveOrder &order);
    void setSaveOrder(SaveOrder order); // once the mods' files are scanned
    SaveOrder saveOrder();

    struct NewModel
    {
        std::string name; // lower case
        std::string mod;
        std::string txd; // the IDE line's texture dictionary
        std::string sec; // IDE section: objs, tobj, anim
        int pcId = -1, id = -1;
    };

    class Remapper
    {
    public:
        // the disc's IDE files (every one but vehicles / peds): name -> id of objs, tobj, anim lines, ids in use
        void addDiscIde(const std::vector<uint8_t> &bytes);
        // a mod's IDE file: its objs / tobj / anim lines (PC id, name, txd), in load order. Call for every file before assign().
        void addModIde(const std::string &mod, const std::vector<uint8_t> &bytes);
        // [sa] The dictionaries of the mods' lines: "model" and "model\nmod" -> the line's dictionary, child -> parent of the txdp lines (lowercase).
        void modDictionaries(std::unordered_map<std::string, std::string> &ofModel, std::unordered_map<std::string, std::string> &parents) const;
        // [sa] The dictionaries a model's textures come from, as in the game: the one its line names, then that one's parents, the nearest first.
        static std::vector<std::string> dictionaryChain(std::string first, const std::function<std::string(const std::string &)> &parentOf);
        // Gives every mod name the disc does not have a free slot when newModelOk(name, txd) says its model can be loaded.
        // `slots`: the PS2's model table size (15080); `reserved`: ids no mod model may take (ids a vehicle took).
        void assign(int slots, const std::function<bool(const std::string &name, const std::string &txd)> &newModelOk,
                    const std::vector<bool> *reserved = nullptr);

        // text IDE: objs / tobj / anim / 2dfx lines with the PS2 id; lines of names without a slot are left out
        std::vector<uint8_t> rewriteIde(const std::string &mod, const std::vector<uint8_t> &bytes);
        // [sa] the `objs` lines of NEW models (names this remapper gave a slot) whose texture dictionary is a key of `txdTo` name the
        // mapped dictionary instead (a disc dictionary the host drawer's PC textures replace), so the game needs no slot of its own for
        // it. Returns the text unchanged when nothing matches; `changed` counts the lines.
        std::vector<uint8_t> substituteTxd(const std::vector<uint8_t> &bytes, const std::unordered_map<std::string, std::string> &txdTo, size_t &changed) const;
        // [sa] dictionaries the game has no file for (docs/MODS_MAPS.md "Dictionary files the game does not have"): a PC mod's `txdp`
        // line gives a disc dictionary a parent that is only in the mod, in PC format, or its objs / tobj / anim line moves a model to
        // one. The game makes an empty slot for such a name and asks the disc for it: a read of no sectors that fails for ever ("Error
        // reading the disc"). Returns the IDE text with the disc's own parent in those txdp lines (no such line when it has none) and the
        // disc's own dictionary (else `generic`) in those model lines; unchanged when there are none. `hasFile(name)`: an archive the game reads has <name>.txd (names the disc's own IDE
        // files use are fine too). `missing` gets each such name once per line. Call after every other rewrite of the file. Pure text.
        std::vector<uint8_t> dropMissingTxds(const std::vector<uint8_t> &bytes, const std::function<bool(const std::string &)> &hasFile, std::map<std::string, size_t> &missing) const;
        // [sa] `anim` lines (disc models and new ones) whose animation file `hasAnim` does not know: `null` in its place, the object then
        // stands still (the game would look for the animation in a block that does not exist). `missing` counts the lines per file.
        std::vector<uint8_t> checkAnimFiles(const std::vector<uint8_t> &bytes, const std::function<bool(const std::string &)> &hasAnim, std::map<std::string, size_t> &missing) const;
        // text IPL: `inst` lines with the PS2 id (a binary `bnry` IPL is returned as it is); same line count
        // `indexMap` (optional): for each `inst` line of `bytes`, its index in the result (-1: left out); binary stream IPLs name
        // their LOD by that index (translateBinary)
        std::vector<uint8_t> rewriteIpl(const std::string &mod, const std::vector<uint8_t> &bytes, std::vector<int> *indexMap = nullptr);

        // [sa] JEFFBUILD: a mod's text IPL that replaces a disc IPL (rewriteIpl already ran on `mod`). The disc's binary stream IPLs
        // name their LOD by its index in that text file, so the mod's order (the PC game's, with its own entries inserted) paired the
        // buildings with other buildings' LODs. When most of the disc's `inst` lines are in the mod's file (same model name, within
        // 0.5 m: a retexture / tweak of the same map, `kIplAlignMin`), the result lists the disc's lines at the disc's indices (the
        // mod's line where it has one, the disc's own where it has not) and the mod's other lines after them, LOD indices of the mod's
        // lines moved to match. Returned unchanged otherwise. `kept` = disc-only lines kept; `moved` = lines whose index changed.
        // SA_MAPMODS_IPLALIGN=0: off (mods' IPLs as shipped). Pure text.
        // `indexMap` (optional): the new index of each `inst` line of `mod`; left empty when the file is returned unchanged
        static std::vector<uint8_t> alignIplToDisc(const std::vector<uint8_t> &mod, const std::vector<uint8_t> &disc, size_t &kept, size_t &moved,
                                                   std::vector<int> *indexMap = nullptr);
        static bool iplAlignEnabled();
        static constexpr double kIplAlignMin = 0.5;
        static constexpr float kIplMovedMax = 10.0f; // m: an unmatched line this near to the disc's is that line, moved (SA_MAPSAVE)

        // [sa] binary stream IPLs (`bnry`, docs/MODS_MAPS.md "Binary stream IPLs"): PC model ids -> PS2 ids through the names of the
        // mods' IDE lines (`pcNames(mod)`: that mod's own lines first, then the other mods' in load order). An instance whose PC id no
        // IDE line names, or whose name has no PS2 slot, is left out. LOD index: through `lodMap` (index in the mod's text IPL of that
        // area -> index in the served one; nullptr: the same index), then checked against `lodPos` (the served text IPL's `inst`
        // positions; nullptr: not checked): a LOD that is missing or farther than kBinLodMax (2D) becomes -1 (no LOD).
        struct BinInst
        {
            float pos[3] = {0, 0, 0};
            float rot[4] = {0, 0, 0, 1};
            int32_t id = -1, area = 0, lod = -1;
        };
        struct BinStats
        {
            size_t in = 0, placed = 0, unknownId = 0, noSlot = 0, lodKept = 0, lodLost = 0, cars = 0;
            std::map<int, size_t> unknownIds; // PC id -> count
        };
        static constexpr float kBinLodMax = 600.0f;
        static constexpr double kBinAreaMin = 0.8; // sa_mods.cpp: an area's translated placements against the disc's, below: the disc's stay
        std::unordered_map<int, std::string> pcNames(const std::string &mod) const;
        std::vector<BinInst> translateBinary(const std::unordered_map<int, std::string> &pcName, const std::vector<BinInst> &in,
                                             const std::vector<int> *lodMap, const std::vector<std::array<float, 3>> *lodPos, BinStats &st) const;
        // the instances of a `bnry` file (false: not one, or cut short); `cars`: its parked-car entries (not read: the PS2's stream
        // IPLs carry none)
        static bool readBinaryIpl(const std::vector<uint8_t> &bytes, std::vector<BinInst> &out, size_t *cars = nullptr);
        // a `bnry` file of these instances only (the disc's layout: 76-byte header, 40 bytes an instance)
        static std::vector<uint8_t> writeBinaryIpl(const std::vector<BinInst> &in);
        // [sa] The PS2 keeps each stream file's area (the rectangle the game loads it in) from the disc: it never works it out again
        // from a served file. So each placement goes into the disc file of its area whose placements' box holds it (the smallest such
        // box), else into the one whose box is nearest; the mod's order is kept inside each file. `disc`: the instances of the area's
        // disc files, in file order; the result has one list per disc file. `outside` counts the placements no box held.
        static std::vector<std::vector<BinInst>> splitLikeDisc(const std::vector<BinInst> &placed, const std::vector<std::vector<BinInst>> &disc, size_t &outside);
        // x y z of every `inst` line of a text IPL, in order (an unreadable line: 0 0 0)
        static std::vector<std::array<float, 3>> instPositions(const std::vector<uint8_t> &textIpl);

        int idOf(const std::string &lowerName) const; // -1: none
        // a texture dictionary name an IDE line of the disc uses
        bool discHasTxd(const std::string &lowerTxd) const { return m_discTxd.count(lowerTxd) != 0; }
        // a disc map object's dictionary, and a dictionary's parent in the disc's txdp lines ("": none)
        std::string discTxdOf(const std::string &lowerModel) const { return entryIn(m_discTxdOf, lowerModel); }
        std::string discParentOf(const std::string &lowerTxd) const { return entryIn(m_discTxdParent, lowerTxd); }
        const std::vector<NewModel> &newModels() const { return m_new; }
        std::vector<std::string> notes; // one line each, for `newids notes`
        // [sa] where each mod's text IPL `inst` lines put things (the trainer's Mod places page, sa_modplaces.h): x y z of the lines
        // that were kept (outdoors), and the counts of the others. Filled by rewriteIpl().
        struct ModPlaced
        {
            std::vector<std::array<float, 3>> pts;
            std::vector<int> ids; // [sa] the PS2 model id of each pts entry (same order): sa_mapcol.cpp asks the game for these models' collision
            size_t interior = 0; // kept lines inside an interior (their x y z are interior-local)
            size_t leftOut = 0;  // lines with a model name the game has no slot for
            size_t binary = 0;   // [sa] of pts: placements from the mod's binary stream IPLs (sa_mods.cpp adds them)
        };
        std::map<std::string, ModPlaced> placed; // by mod name
        // counters of the rewrite calls
        size_t ideLines = 0, ideChanged = 0, ideDropped = 0, iplLines = 0, iplChanged = 0, iplPlaceholder = 0;

    private:
        struct Def
        {
            int pcId;
            std::string name, txd, mod, sec;
        };
        std::unordered_set<std::string> m_discTxd;
        static std::string entryIn(const std::unordered_map<std::string, std::string> &names, const std::string &key)
        {
            const auto it = names.find(key);
            return it == names.end() ? std::string() : it->second;
        }
        std::unordered_map<std::string, std::string> m_discTxdOf; // lower model name -> its disc dictionary
        std::unordered_map<std::string, std::string> m_discTxdParent; // lower dictionary name -> its parent in the disc's txdp lines
        std::unordered_map<std::string, std::string> m_modTxdParent; // the same of the mods' txdp lines (both lowercase)
        std::unordered_map<std::string, int> m_disc;  // lower name -> disc id
        std::vector<bool> m_taken;                    // ids the disc uses
        std::vector<Def> m_defs;                      // mod IDE lines in order
        std::unordered_map<std::string, int> m_newId; // lower name -> assigned slot
        std::unordered_map<uint32_t, int> m_idOfKey;  // [sa] the game's name key -> id, for placements that name a model hash_<hex>
        std::vector<NewModel> m_new;
        int m_placeholder = -1;
    };
}
