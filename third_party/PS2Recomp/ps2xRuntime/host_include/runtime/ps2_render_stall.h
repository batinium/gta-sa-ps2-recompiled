// [gta-recomp] Host-only diagnostics for the render worker. Not part of the game pack interface.
#pragma once

#include <cstdint>

namespace ps2_render_worker
{
    // [gta-recomp] PS2X_RENDER_STALLS=1: attribute a completed wait to the existing bounded stall ring.
    // With tracing off the scope reads no clock and takes no lock. The stage name must have static lifetime.
    class StallScope
    {
    public:
        explicit StallScope(const char *stage);
        ~StallScope();
        StallScope(const StallScope &) = delete;
        StallScope &operator=(const StallScope &) = delete;

    private:
        const char *m_stage;
        uint64_t m_start;
        int64_t m_cpu;
    };
}
