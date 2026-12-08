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
    // SA_MAPMODS_OBJECTS=0: no new objects (names the disc does not have get no slot, a mod's own IDE / IPL / COL files are not
    // served as new disc files); the id remap of disc names stays on
    bool objectsEnabled();
    // The PS2 model-info store for `objs` lines (CModelInfo::AddAtomicModel) holds 13980 entries and the disc uses 13899 of them; the
    // game's store is enlarged by at least this many entries for new objects (follows wideids::kIdExtra + disc gaps; SA_NEWIDS_ATOMS_MAX overrides in sa_newids.cpp)
    constexpr int kExtraAtomicModels = std::max(512, static_cast<int>(::gtasa::wideids::kIdExtra) + 512);

    struct NewModel
    {
        std::string name; // lower case
        std::string mod;
        std::string txd; // the IDE line's texture dictionary
        std::string sec; // IDE section: objs (supported), tobj / anim (the PS2's stores have no room: not assigned)
        int pcId = -1, id = -1;
    };

    class Remapper
    {
    public:
        // the disc's IDE files (every one but vehicles / peds): name -> id of objs, tobj, anim lines, ids in use
        void addDiscIde(const std::vector<uint8_t> &bytes);
        // a mod's IDE file: its objs / tobj / anim lines (PC id, name, txd), in load order. Call for every file before assign().
        void addModIde(const std::string &mod, const std::vector<uint8_t> &bytes);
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
        // text IPL: `inst` lines with the PS2 id (a binary `bnry` IPL is returned as it is); same line count
        std::vector<uint8_t> rewriteIpl(const std::string &mod, const std::vector<uint8_t> &bytes);

        // [sa] JEFFBUILD: a mod's text IPL that replaces a disc IPL (rewriteIpl already ran on `mod`). The disc's binary stream IPLs
        // name their LOD by its index in that text file, so the mod's order (the PC game's, with its own entries inserted) paired the
        // buildings with other buildings' LODs. When most of the disc's `inst` lines are in the mod's file (same model name, within
        // 0.5 m: a retexture / tweak of the same map, `kIplAlignMin`), the result lists the disc's lines at the disc's indices (the
        // mod's line where it has one, the disc's own where it has not) and the mod's other lines after them, LOD indices of the mod's
        // lines moved to match. Returned unchanged otherwise. `kept` = disc-only lines kept; `moved` = lines whose index changed.
        // SA_MAPMODS_IPLALIGN=0: off (mods' IPLs as shipped). Pure text.
        static std::vector<uint8_t> alignIplToDisc(const std::vector<uint8_t> &mod, const std::vector<uint8_t> &disc, size_t &kept, size_t &moved);
        static bool iplAlignEnabled();
        static constexpr double kIplAlignMin = 0.5;

        int idOf(const std::string &lowerName) const; // -1: none
        // a texture dictionary name an IDE line of the disc uses
        bool discHasTxd(const std::string &lowerTxd) const { return m_discTxd.count(lowerTxd) != 0; }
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
        std::unordered_map<std::string, int> m_disc;  // lower name -> disc id
        std::vector<bool> m_taken;                    // ids the disc uses
        std::vector<Def> m_defs;                      // mod IDE lines in order
        std::unordered_map<std::string, int> m_newId; // lower name -> assigned slot
        std::vector<NewModel> m_new;
        int m_placeholder = -1;
    };
}
