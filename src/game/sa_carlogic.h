// [sa] CARLOGIC stage S1: the "logic stand-in" DFF of a PC-format vehicle (internal design: CARLOGIC_DESIGN.md; public text
// docs/MODS.md "Vehicle logic follows the PC model").
//
// The host model drawer draws a PC vehicle (HD Universe pack ...) but the guest game keeps running the DISC car's collision, wheel,
// seat, door, lamp and exhaust positions, because all of them are made by the game's own loader from the disc's console DFF. The
// stand-in is that console DFF with
//   (a) the local matrix of every frame the PC file also has (matched by name) rewritten so that the frame sits where the PC file
//       puts it (absolute position and orientation), and
//   (b) the clump's embedded collision (extension chunk 0x253F2FA) replaced by the PC file's COL3, converted to the console's embedded
//       format: a COLL (version 1) body WITHOUT the 32-byte header, read by the guest's parser 0x3C7D70 (see below).
// The game's own loader then derives the col model, bounds, sphere, wheel / suspension positions, dummy array, upgrade positions and
// part pivots from it. Nothing here touches game state: pure functions over bytes (unit test: tools/tests/carlogic_test.cpp,
// runner tools/carlogic_check.py).
//
// Console embedded COLL body (verified by an exact length fit against all 213 collision chunks of the disc's DFFs, and the
// header against the guest parser's loads/stores at 0x3C7D94..0x3C7DE0; the 'lines' record size is not verified, it is 0 on
// the whole disc and written as 0 here), all little endian:
//   float radius; float centre[3]; float min[3]; float max[3];                       (40 bytes)
//   u32 nSpheres; { float radius; float centre[3]; u8 surface[4]; } * n              (20 bytes each)
//   u32 nLines (0)
//   u32 nBoxes;   { float min[3]; float max[3]; u8 surface[4]; } * n                 (28 bytes each)
//   u32 nVertices; { float x, y, z; } * n                                            (12 bytes each)
//   u32 nFaces;   { u32 a, b, c; u8 surface[4]; } * n                                (16 bytes each)
#pragma once

#include "game/sa_rwpc.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sa::carlogic
{
    // The guest reads the chunk body into the 16 KB scratchpad (read callback 0x4D62B0): a body of more bytes is refused.
    constexpr size_t kMaxColBytes = 16384;

    struct ColInfo
    {
        float radius = 0, centre[3] = {0, 0, 0}, min[3] = {0, 0, 0}, max[3] = {0, 0, 0};
        uint32_t spheres = 0, boxes = 0, lines = 0, vertices = 0, faces = 0;
        size_t bytes = 0; // the COLL body (0 for a PC collision that was not converted)
    };

    // Reference parser of a console COLL body (exact fit: the body must end where its last record ends). false + err.
    bool parseCollBody(const uint8_t *data, size_t size, ColInfo &out, std::string &err);

    // COL2 / COL3 / COL4 record of a PC DFF ("COL3", size, name, id, bounds, counts, offsets ...) -> console COLL body. Shadow mesh,
    // face groups and cones (lines) are dropped; int16 / 128 vertices become floats; the vertex block is the PC's first
    // (highest face index + 1) vertices. `pc` gets the PC record's own counts and bounds. false + err when malformed / insane
    // (non-finite or inverted bounds, a shape with a non-positive size or far outside the bounds, nothing in it) or the body
    // would be over kMaxColBytes.
    bool convertCol3ToColl(const uint8_t *col, size_t size, std::vector<uint8_t> &body, ColInfo &pc, std::string &err);

    // What buildStandIn did (filled on success and, as far as it got, on failure).
    struct Report
    {
        // frames
        int pcFrames = 0, discFrames = 0;
        int matched = 0;                  // names in both (the roots are not counted: their matrix is the clump's placement)
        int moved = 0;                    // matched frames whose local matrix changed (more than 1e-5)
        int damAtOk = 0;                  // [sa] PC `_dam` frames taken at their `_ok` sibling's place (damOkEnabled())
        std::vector<std::string> matchedNames, discOnlyNames, pcOnlyNames; // sorted by frame index
        // collision
        bool colReplaced = false;         // false: the disc's collision was kept (frames only), see colNote
        std::string colNote;
        ColInfo discCol;                  // the disc's body
        ColInfo pcCol;                    // the PC record (as parsed; bytes = 0)
        ColInfo outCol;                   // the body written (the disc's when colReplaced is false)
        bool body = false;                // the PC body box (non-wheel atomics) below
        float bodyMin[3] = {0, 0, 0}, bodyMax[3] = {0, 0, 0};
        float bodyGap = 0;                // the sanity gate: how far the PC collision box (length, width) is from both the body box and the disc car's collision box (m, limit 1.5)
        size_t outBytes = 0;
        // the line for `mods report`: "logic from PC file: 31 frames, COL3 -> COLL (25 spheres, 52 faces)"
        std::string summary() const;
    };

    // Builds the stand-in of one vehicle. pcDff: the PC file as it is on disk; discEntry: the disc's entry (console DFF, sector
    // padding allowed); name: the model name (log only). Output: the stand-in padded with zeros to a whole number of 2048 byte
    // sectors (the size of an IMG entry). false + why (one sentence) = use the unmodified disc DFF; the disc entry is never altered.
    // Deterministic: the same inputs give the same bytes.
    bool buildStandIn(const std::vector<uint8_t> &pcDff, const std::vector<uint8_t> &discEntry, const std::string &name,
                      std::vector<uint8_t> &out, Report *report, std::string &why);

    // [sa] HDPARTS: HD packs keep a part's damaged variant beside the car in the file (majestic: bump_front_dam, bonnet_dam,
    // door_*_dam ... 3 m to the right of their `_ok`). The game shows a `_dam` atomic on its `_ok` frame (the drawer does the
    // same: sa_moddraw damagedAtOk), so the stand-in's `_dam` frames take the `_ok` sibling's local matrix: the guest's
    // damaged part, and the HD part the drawer places from it, stay on the car (before: a damaged bumper / bonnet drawn 3 m
    // beside the car, the engine showing). SA_CARLOGIC_DAMOK=0: the file's own `_dam` frame, as before.
    bool damOkEnabled();
    // The `_ok` sibling (same parent) of a `_dam` frame, -1 none. damagedAtOk: every such `_dam` frame takes its sibling's local
    // matrix, the absolute matrices (ltm) below are recomputed; returns how many frames it changed.
    int okSibling(const sa::rwpc::Clump &c, int frame);
    int damagedAtOk(sa::rwpc::Clump &c);
}
