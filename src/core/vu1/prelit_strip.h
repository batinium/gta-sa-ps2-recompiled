// [core] A prelit native strip with per-vertex checks against the GS output.
// The adapter decodes its own VU layout and packet. Only validated geometry
// reaches the submission callback, so a refusal can replay the original GIF.
#pragma once

#include "core/vu1/vu1_window.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace core::vu1
{
    struct alignas(16) PrelitVertex
    {
        float xyz[3], stq[3];
        uint32_t rgba, unused;
    };
    static_assert(sizeof(PrelitVertex) == 32 && offsetof(PrelitVertex, rgba) == 24);

    struct StripSample
    {
        uint16_t x, y; // GS fixed point, 1/16 pixel
        uint32_t z;
        float stq[3];
        bool skip; // ADC
    };

    struct StripTolerance
    {
        float minW, maxW, xySixteenths, texcoords;
    };

    enum class StripResult
    {
        InvalidCount, Projection, Depth, Texcoords, Empty, Refused, Sent
    };

    // One synchronous draw. The scratch vector belongs to the caller and
    // retains storage across batches. Only the draw callback may consume it.
    template <size_t Capacity, class Decode, class Submit>
    StripResult submitPrelitStrip(uint32_t count, const float *k, StripTolerance tolerance,
                                  std::vector<PrelitVertex> &vertices, Decode decode, Submit submit)
    {
        vertices.clear();
        if (count < 3 || count > Capacity)
            return StripResult::InvalidCount;
        std::array<PrelitVertex, Capacity> input;
        std::array<bool, Capacity> skip;
        for (uint32_t i = 0; i < count; ++i)
        {
            auto &v = input[i];
            v.unused = 0;
            const StripSample sample = decode(i, v);
            skip[i] = sample.skip;
            float h[3];
            vu1win::homXYW(k, v.xyz[0], v.xyz[1], v.xyz[2], h);
            if (!(h[2] > tolerance.minW && h[2] < tolerance.maxW))
                return StripResult::Projection;
            const float q = 1 / h[2];
            if (!(std::abs(h[0] * q * 16 - sample.x) < tolerance.xySixteenths &&
                  std::abs(h[1] * q * 16 - sample.y) < tolerance.xySixteenths))
                return StripResult::Projection;
            const float z = (k[2] * v.xyz[0] + k[6] * v.xyz[1] + k[10] * v.xyz[2] + k[14]) * q;
            if (!(std::floor(z) == float(sample.z)))
                return StripResult::Depth;
            for (int lane = 0; lane < 3; ++lane)
                if (!(std::abs(sample.stq[lane] - v.stq[lane] * q) <= tolerance.texcoords * q))
                    return StripResult::Texcoords;
        }
        vu1win::bridgeStrip(vertices, count, [&](unsigned i) { return skip[i]; }, [&](unsigned i) { return input[i]; });
        if (vertices.empty())
            return StripResult::Empty;
        GSNativeDraw draw{};
        vu1win::transientStrip(draw, vertices.data(), static_cast<uint32_t>(vertices.size()), 0);
        vu1win::windowTex(draw.constants, k);
        vu1win::colourFinal(draw.constants);
        vu1win::clip(draw.constants, nullptr, k, false); // no clip loop, open near/far
        draw.constantCount = 60;
        return submit(draw) ? StripResult::Sent : StripResult::Refused;
    }
}
