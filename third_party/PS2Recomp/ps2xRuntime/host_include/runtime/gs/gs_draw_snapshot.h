// [gta-recomp] Optional, one-frame renderer diagnostics. No renderer objects or guest memory leave the render thread.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace gsdrawsnapshot
{
    constexpr uint32_t kMaxDraws = 8192;

    struct Draw
    {
        uint64_t mesh = 0, texture = 0;
        // kind == UINT32_MAX denotes a GS draw. Flags: textured, world mesh, transient, indexed, one-pass, solid.
        uint32_t command = 0, kind = 0, count = 0, flags = 0;
        uint32_t fbp = 0, zbp = 0, textureWidth = 0, textureHeight = 0;
        uint8_t zte = 0, ztst = 0, zmsk = 0, ate = 0, atst = 0, aref = 0, afail = 0, abe = 0;
        uint8_t ba = 0, bb = 0, bc = 0, bd = 0, fix = 0;
        // Native draw constant row 12..14 (not necessarily world coordinates); zero for GS.
        float position[4] = {};
    };

    struct Frame
    {
        uint64_t token = 0;
        int64_t requestedNs = 0, gameStampNs = 0, hostStartNs = 0, executedNs = 0;
        uint32_t candidates = 0, dropped = 0;
        std::vector<Draw> draws;

        Draw *append()
        {
            ++candidates;
            if (draws.size() >= kMaxDraws)
            {
                ++dropped;
                return nullptr;
            }
            return &draws.emplace_back();
        }
    };

    // Main thread: request an eligible executor frame started after this call. A new request supersedes the old one.
    uint64_t request();
    // Writer thread only: wait for this exact token. An expired/superseded/missing result is unavailable.
    std::shared_ptr<const Frame> wait(uint64_t token, unsigned timeoutMs);
}
