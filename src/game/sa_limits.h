// [sa] Limit adjuster: more EE RAM for the game's heap, larger entity / list pools, pool-full and heap-low reports
// (sa_limits.cpp).
#pragma once

#include <cstdint>
#include <string>

class PS2Runtime;

namespace gtasa::limits
{
    // Main thread, after the ELF is loaded and before the game runs: hooks the heap set-up and the pool constructors,
    // the pool-full checks, and adds the `limits` control command. Reads SA_RAM_MB / SA_LIMITS (or the settings).
    void install(PS2Runtime &runtime);
    // F2 Game > Limits: game.ram_mb (SA_RAM_MB), game.limits (SA_LIMITS). Both apply at the next start.
    void registerSettings();

    // The top of the EE RAM the game is given: 32 MB (the PS2's), 64, 128 or 256 MB (SA_RAM_MB; 128 default). The main thread's
    // stack sits just below it; EndOfHeap (sa_overrides.cpp) reports the stack base as the sbrk ceiling.
    uint32_t guestRamTop();
    // Bytes the game's main heap (CMemoryMgr, 0x66CC80) gets over the PS2's 23.3 MB (0 with 32 MB).
    uint32_t extraHeapBytes();
    // [sa] Bytes of the main heap (0x66CC80): its real size once the game made it, else what it will get (23.3 MB + extraHeapBytes()).
    uint32_t heapBytes();
    // MB added to the streaming budget by default for this RAM size (the drawdist module's model memory setting).
    int defaultExtraModelMemoryMb();
    // [sa] The main heap's free list walked now (game thread): free bytes in all and the largest block. False before the
    // heap exists or when the list does not end where it should (the caller keeps its last value).
    bool heapFreeNow(uint32_t &freeBytes, uint32_t &largestBytes);
}
