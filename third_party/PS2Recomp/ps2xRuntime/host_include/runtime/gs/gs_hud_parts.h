#pragma once
// [bully] More HUD parts than gs_hw.h's eight (0 radar, 1 cluster, 2..7 by GSHwAnchorPartIndex): one more bit of the anchor, or'ed in,
// makes the number 8 higher, so 8..15. Here and not in gs_hw.h: that header belongs to the interface of the players' game packs.
#include "runtime/gs/gs_hw.h"

constexpr uint16_t GSHwAnchorPartMore = 0x1000;
// [sa] Or'ed in: a piece of a whole 640x448 picture (a script's own screen). In a wide frame it is squeezed about the middle even when it
// spans the full width, and cut at the squeezed picture's edges, as the PS2's screen edge cut it.
constexpr uint16_t GSHwAnchorFrame = 0x2000;
constexpr int GSHwHudPartsAll = 2 * GSHwHudParts; // gsHwSetHudPart takes 0..15

// part 1..15 as anchor bits
constexpr uint16_t gsHwHudPartAnchor(int part)
{
    return static_cast<uint16_t>(((part & 7) << GSHwAnchorPartShift) | (part & 8 ? GSHwAnchorPartMore : 0));
}
