// [sa] Limit adjuster: more EE RAM for the game's heap, larger entity / list pools, pool-full and heap-low reports
// (sa_limits.cpp; the part every game shares: core/limits/limits.h).
#pragma once

#include <cstdint>
#include <string>

class PS2Runtime;

namespace gtasa::limits
{
    // A full pool's lines and toasts (kFullLogLines, fullHitLogged, fullToastDue), the counting and `limits`: core/limits/limits.h

    // Main thread, after the ELF is loaded and before the game runs: hooks the heap set-up and the pool constructors,
    // the pool-full checks, and adds the `limits` control command. Reads SA_RAM_MB / SA_LIMITS.
    void install(PS2Runtime &runtime);
    // The size of the game's memory (SA_RAM_MB) and pools (SA_LIMITS), and F2 Support > Capacity in use.
    void registerSettings();

    // The top of the EE RAM the game is given: 32 MB (the PS2's), 64, 128 or 256 MB (the default). The main thread's
    // stack sits just below it; EndOfHeap (sa_overrides.cpp) reports the stack base as the sbrk ceiling.
    uint32_t guestRamTop();
    // Bytes the game's main heap (CMemoryMgr, 0x66CC80) gets over the PS2's 23.3 MB (0 with 32 MB).
    uint32_t extraHeapBytes();
    // [sa] Bytes of the main heap (0x66CC80): its real size once the game made it, else what it will get (23.3 MB + extraHeapBytes()).
    uint32_t heapBytes();
    // MB added to the streaming budget by default on this device (the drawdist module's model memory setting).
    int defaultExtraModelMemoryMb();
    // The main heap's free list walked now: core::limits::heapFreeNow (core/limits/limits.h).
}
