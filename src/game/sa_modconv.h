// [sa] Mod file checks and conversions for animation (.ifp) and collision (.col) files (docs/MODS.md "Animations",
// "Collision"). Pure functions over bytes: no game state, no disc access (the loader, sa_mods.cpp, hands in the disc's copy).
//
// Animations: the PC and the PS2 game read the same ANP3 layout (CAnimManager::LoadAnimFile 0x108A90). The loader takes the
// animation count of the first file it reads for a block and, on a later load of the same block, writes as many animations as
// the file has from the block's first slot on: a file with more animations than the disc's overwrites the next block's. A mod
// file is therefore merged by name into the disc's: the disc's animations in the disc's order, each one replaced by the mod's
// animation of the same name; the disc keeps what the mod lacks, the mod's extra animations are dropped (no animation group
// names them on the console game).
//
// Collision: the PS2 game reads COLL and COL2 entries only (CFileLoader::LoadCollisionFile 0x3C78A0); the first COL3 / COL4
// entry ends the file, every model after it has no collision. COL3 / COL4 entries are rewritten as COL2: the same spheres,
// boxes, vertices, face groups and faces, without the shadow mesh.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gtasa::mods::conv
{
    // ---- .ifp ----
    struct IfpAnim
    {
        std::string name;        // as stored (the game compares names without case)
        size_t offset = 0;       // of the animation header in the file
        size_t bytes = 0;        // header + sequences + frames
        uint32_t sequences = 0;
        uint32_t frameBytes = 0; // the frame data the sequences hold
        bool compressed = true;  // every sequence uses the compressed frame types (3 / 4)
    };
    struct Ifp
    {
        std::string pack;                // the block name (header + 8): ped, car_chat ...
        std::vector<IfpAnim> anims;
        size_t end = 0;                  // size field + 8
        std::vector<int32_t> unknownBones; // bone ids outside the San Andreas skeleton (sorted, unique)
        int emptySequences = 0;          // sequences without frames
    };
    // Walks the whole file (ANP3). false + `err` (one sentence) when it is malformed: a field runs past the end, a frame type
    // other than 1-4, frame data larger than the size the animation header gives (the game writes it into a buffer of that
    // size), a name without its terminating zero, implausible counts.
    bool parseIfp(const uint8_t *data, size_t size, Ifp &out, std::string &err);

    struct IfpMerge
    {
        std::vector<uint8_t> data;            // the file the game reads: the disc's pack name and animation list
        int fromMod = 0;                      // disc animations taken from the mod
        int changed = 0;                      // ... whose content differs from the disc's
        int keptDisc = 0;                     // disc animations the mod does not have
        int dropped = 0;                      // mod animations the disc file does not have
        int uncompressed = 0;                 // mod animations taken in the uncompressed frame types (1 / 2)
        bool packRenamed = false;             // the mod's block name differs from the disc's (the disc's is kept)
        std::vector<std::string> keptNames;   // the first few, for the report
        std::vector<std::string> droppedNames;
        std::string note() const;             // "294 animations from the mod (12 differ from the disc), 0 kept from the disc ..."
    };
    // Merges `mod` into `disc` by animation name (see the top). false + `err` when either file is malformed or the mod has
    // none of the disc file's animations.
    bool mergeIfp(const std::vector<uint8_t> &disc, const std::vector<uint8_t> &mod, IfpMerge &out, std::string &err);

    // ---- .col ----
    struct ColScan
    {
        int coll = 0, col2 = 0, col3 = 0, col4 = 0; // entries by version
        size_t end = 0;                             // where the walk stopped (padding after it is ignored)
        int shadowFaces = 0;                        // COL3 / COL4 shadow mesh faces (dropped by convertCol)
        int linesDropped = 0;                       // COL3 / COL4 entries whose lines were dropped by convertCol
        std::string firstName;                      // name of the first entry
    };
    // Walks every entry of a collision file and checks COL2 / COL3 / COL4 bodies (counts, offsets, face indices against the
    // vertex block, face groups). COLL (version 1) entries are bounds-checked only. false + `err` when malformed.
    bool scanCol(const uint8_t *data, size_t size, ColScan &out, std::string &err);
    // COL3 / COL4 entries -> COL2 (shadow mesh and its header fields dropped, offsets rebuilt, shadow flag cleared); COLL / COL2
    // entries are copied unchanged. The result is checked with scanCol. false + `err` when the input is malformed.
    bool convertCol(const std::vector<uint8_t> &in, std::vector<uint8_t> &out, ColScan &scan, std::string &err);
    // [sa] new objects: the game loads a COLFILE line's file through a fixed 32 KB buffer, entry by entry (fileload.nm 0x8923a0, no
    // bound check): an entry (header included) over `maxEntryBytes` is taken out of the file. Returns the names of the entries
    // taken out; `data` is the file as it was when none is too big, else the file without them (padding after the last entry kept
    // out). Not a collision file: nothing changes.
    std::vector<std::string> limitColEntries(std::vector<uint8_t> &data, size_t maxEntryBytes);
    // the names (as written, up to 22 characters) of the entries of a collision file
    std::vector<std::string> colEntryNames(const std::vector<uint8_t> &data);
}
