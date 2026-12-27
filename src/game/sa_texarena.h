// [sa] Dedicated guest-address arena for TXD pixel buffers (Option A, SA_TEX_ARENA=0: off)
// sized 96 MB on the 256 MB heap (SA_TEX_ARENA_STREAM=0: 64 MB). Arena bytes are not charged to CStreaming::ms_memoryUsed.
#pragma once

#include <cstdint>

class PS2Runtime;

namespace gtasa::texarena
{
    constexpr uint32_t kArenaEnd = 0x0FFFC000u;     // ends before top 16 KB main stack

    bool enabled();
    bool streamDiscountEnabled();
    void setRamMb(int mb);                          // the game memory as decided (called before arenaBase is used)
    uint32_t arenaBase();                           // 0x0A000000 (96 MB: 256 MB heap, SA_TEX_ARENA_STREAM unset / 1), else 0x0C000000 (64 MB)
    inline uint32_t arenaHeapObj() { return arenaBase(); }
    inline uint32_t arenaStart() { return arenaBase() + 0x100u; }

    void install(PS2Runtime &runtime);
    bool inArena(uint32_t addr);
    void stats(uint32_t &usedBytes, uint32_t &freeBytes, uint32_t &largestFree);
} // namespace gtasa::texarena
