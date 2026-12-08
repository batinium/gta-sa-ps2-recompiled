// [sa] Small numeric helpers (header-only, standard C++): the Halton low-discrepancy sequence (the temporal upscaler's
// sub-pixel jitter, docs/UPSCALING.md) and IEEE half floats (GPU RG16F read-backs).
#pragma once

#include <cstdint>
#include <cstring>

namespace sa_util
{
    // the index-th element (index >= 1) of the Halton sequence in `base` (2, 3, ...): 0..1, evenly spread for any prefix
    inline float halton(uint32_t index, uint32_t base)
    {
        float f = 1.0f, r = 0.0f;
        while (index > 0u)
        {
            f /= static_cast<float>(base);
            r += f * static_cast<float>(index % base);
            index /= base;
        }
        return r;
    }

    // an IEEE 754 half (binary16) as a float: zero, subnormals, infinities and NaN kept
    inline float halfToFloat(uint16_t h)
    {
        const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
        uint32_t exp = (h >> 10) & 0x1Fu, man = h & 0x3FFu, bits;
        if (exp == 0u)
        {
            if (man == 0u)
                bits = sign;
            else
            {
                exp = 113u; // 127 - 15 + 1, normalised below
                while (!(man & 0x400u))
                    man <<= 1, --exp;
                bits = sign | (exp << 23) | ((man & 0x3FFu) << 13);
            }
        }
        else if (exp == 31u)
            bits = sign | 0x7F800000u | (man << 13);
        else
            bits = sign | ((exp + 112u) << 23) | (man << 13);
        float f;
        std::memcpy(&f, &bits, 4);
        return f;
    }
}
