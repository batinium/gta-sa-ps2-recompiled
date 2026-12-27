// [sa] Identify the checkpoint behind a deferred PlaceMarker call (sa_pardraw.cpp).
#pragma once

#include "game/sa_addr.h"

#include <cstdint>
#include <cstring>

namespace gtasa::pardraw
{
    inline bool checkpointMarker(const uint8_t *ram, uint32_t position, uint32_t id)
    {
        const uint32_t first = addr::kCheckpoints + addr::kCheckpointPos;
        if (position < first || (position - first) % addr::kCheckpointSize ||
            (position - first) / addr::kCheckpointSize >= addr::kCheckpointCount)
            return false;
        const uint32_t slot = position - addr::kCheckpointPos;
        uint32_t slotId;
        std::memcpy(&slotId, ram + slot + addr::kCheckpointId, sizeof(slotId));
        return ram[slot + addr::kCheckpointUsed] && slotId == id;
    }

    constexpr bool checkpointRenderReturn(uint32_t ra)
    {
        return ra > addr::kCheckpointRenderBegin && ra < addr::kCheckpointRenderEnd;
    }
}
