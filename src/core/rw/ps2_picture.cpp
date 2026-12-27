#include "core/rw/ps2_picture.h"

#include "runtime/gs/ps2_gs_memory.h"

#include <algorithm>
#include <cstring>

namespace core::rw::teximage
{
    bool decodePs2(const uint8_t *d, size_t size, const Ps2Texture &t, Image &out)
    {
        const uint32_t w = t.width, h = t.height;
        const uint8_t *px = d + t.pixelOffset, *clut = d + t.clutOffset;
        const bool indexed = t.depth == 8 || t.depth == 4;
        if (t.pixelOffset + t.pixelBytes > size || t.clutOffset + t.clutBytes > size)
            return false;
        if (!w || !h || w > 1024 || h > 1024 || (!indexed && t.depth != 32) || (indexed && t.clutBytes < (4u << t.depth)))
            return false;
        uint32_t rw = w, rh = h;
        if ((t.rasterFormat & 0x20000u) && t.pixelOffset >= 80)
            for (const uint8_t *r = px - 64; r < px - 16; r += 16)
                if (r[8] == 0x52) // TRXREG
                {
                    uint64_t v;
                    std::memcpy(&v, r, 8);
                    rw = uint32_t(v & 0xFFFu), rh = uint32_t((v >> 32) & 0xFFFu);
                }
        const size_t texels = size_t(w) * h, sent = size_t(rw) * rh;
        const bool linear = rw == w && rh == h && t.pixelBytes >= texels * t.depth / 8;
        const uint32_t unit = linear ? 0 : sent && t.pixelBytes == sent * 4 ? 4 : sent && t.pixelBytes == sent * 2 ? 2 : 0;
        if (!linear && (!indexed || !unit || t.pixelBytes < texels * t.depth / 8))
            return false;
        std::vector<uint8_t> vram;
        const uint32_t bw = std::max(2u, (w + 127) / 128 * 2); // buffer width in 64 texels, whole pages of indices
        if (!linear)
        {
            vram.resize(GSMem::MEMORY_SIZE);
            for (uint32_t y = 0; y < rh; ++y)
                for (uint32_t x = 0; x < rw; ++x)
                {
                    uint32_t v = 0;
                    std::memcpy(&v, px + (size_t(y) * rw + x) * unit, unit);
                    unit == 4 ? GSMem::WriteCT32(vram.data(), 0, bw / 2, x, y, v) : GSMem::WriteCT16(vram.data(), 0, bw / 2, x, y, v);
                }
        }
        out.width = w, out.height = h, out.hasAlpha = false;
        out.rgba.resize(texels);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x)
            {
                const size_t i = size_t(y) * w + x;
                const uint8_t *c = px + i * 4;
                if (indexed)
                {
                    uint32_t n = !linear ? (t.depth == 8 ? GSMem::ReadP8(vram.data(), 0, bw, x, y) : GSMem::ReadP4(vram.data(), 0, bw, x, y))
                                 : t.depth == 8 ? px[i] : (px[i / 2] >> (i & 1 ? 4 : 0)) & 15u;
                    if (t.depth == 8)
                        n = (n & ~0x18u) | ((n & 0x08u) << 1) | ((n & 0x10u) >> 1); // CSM1 order
                    c = clut + n * 4u;
                }
                const uint32_t a = std::min(255u, (c[3] * 255u + 64u) / 128u);
                out.hasAlpha |= a < 255u;
                out.rgba[i] = c[0] | (c[1] << 8) | (c[2] << 16) | (a << 24);
            }
        return true;
    }
}
