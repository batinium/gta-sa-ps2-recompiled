// [sa] The one place that asks the operating system about memory (docs/PLATFORM_RULES.md: no mach_* / /proc / Win32 calls in
// game code). Any thread; cheap enough to call once a second, not per draw.
#pragma once

#include <cstdint>

namespace platform
{
    struct MemoryInfo
    {
        uint64_t totalBytes = 0;     // physical RAM of the device (0: unknown)
        uint64_t availableBytes = 0; // what the system says this app can still take (iOS: os_proc_available_memory; others: free + reclaimable RAM); 0: unknown
        uint64_t processBytes = 0;   // this process's footprint / resident size (0: unknown; Windows: not filled in yet)
        bool phone = false;          // Android or iOS: small, hard memory limits (the system ends the app)
    };
    MemoryInfo memoryInfo();

    // Byte caps for the renderer's texture / mesh caches: 0 = no cap. Desktop: 0 (host RAM is plentiful, the player chose the
    // mods). Phone: a share of what the system lets the app hold. SA_TEX_CAP_MB / SA_MESH_CAP_MB (read by the renderer)
    // replace this default.
    struct MemoryCaps
    {
        uint64_t textureBytes = 0, meshBytes = 0;
    };
    MemoryCaps defaultMemoryCaps();
} // namespace platform
