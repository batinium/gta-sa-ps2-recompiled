// [sa] A deferred marker must still refer to the same live checkpoint at replay.
#include "game/sa_pardraw_marker.h"

#include <cstdio>
#include <cstring>
#include <vector>

int main()
{
    using namespace gtasa;
    std::vector<uint8_t> ram(addr::kCheckpoints + addr::kCheckpointCount * addr::kCheckpointSize);
    const uint32_t slot = addr::kCheckpoints + 3 * addr::kCheckpointSize;
    const uint32_t id = 0x00020000u, pos = slot + addr::kCheckpointPos;
    std::memcpy(ram.data() + slot + addr::kCheckpointId, &id, sizeof(id));
    int failures = 0;
    const auto check = [&](bool ok, const char *name) {
        if (!ok)
        {
            std::printf("FAIL %s\n", name);
            ++failures;
        }
    };
    check(!pardraw::checkpointMarker(ram.data(), pos, id), "unused checkpoint");
    ram[slot + addr::kCheckpointUsed] = 1;
    check(pardraw::checkpointMarker(ram.data(), pos, id), "live matching checkpoint");
    check(!pardraw::checkpointMarker(ram.data(), pos, id + 1), "reused checkpoint ID");
    check(!pardraw::checkpointMarker(ram.data(), pos + 1, id), "unaligned pointer");
    check(!pardraw::checkpointMarker(ram.data(), addr::kCheckpoints, id), "before first position");
    check(!pardraw::checkpointMarker(ram.data(), addr::kCheckpoints + addr::kCheckpointCount * addr::kCheckpointSize + addr::kCheckpointPos, id),
          "past last checkpoint");
    check(!pardraw::checkpointRenderReturn(addr::kCheckpointRenderBegin) &&
          pardraw::checkpointRenderReturn(addr::kCheckpointRenderBegin + 4) &&
          !pardraw::checkpointRenderReturn(addr::kCheckpointRenderEnd), "only checkpoint render callers");
    std::printf("SA marker handover: %s\n", failures ? "FAIL" : "ok");
    return failures ? 1 : 0;
}
