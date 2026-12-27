#pragma once
// [gta-recomp] How many fields a second the console makes. SetGsCrt says which television the game wants: NTSC and the
// progressive modes make 60, PAL makes 50. A PAL game counts its time in these fields, so with 60 it runs a fifth too fast.
#include <atomic>
#include <chrono>
#include <cstdint>

namespace ps2x
{
    inline std::atomic<uint32_t> g_fieldMicroseconds{16667u};

    inline uint32_t fieldMicroseconds() { return g_fieldMicroseconds.load(std::memory_order_relaxed); }

    // the kernel's mode numbers: 2 NTSC, 3 PAL, 0x50 and up progressive; a game that never says keeps 60
    inline void setVideoMode(int mode) { g_fieldMicroseconds.store(mode == 3 ? 20000u : 16667u, std::memory_order_relaxed); }
}
