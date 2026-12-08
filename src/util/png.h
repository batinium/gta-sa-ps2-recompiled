// [sa] PNG pieces the decoders share (header-only, standard C++): undoing a scanline's filter. The decoders themselves
// (the launcher's readPng, launcher/core/png.cpp; the Mod Bay's thumbnails, src/game/sa_modmgr_catalog.cpp decodePng) keep
// their own limits and colour handling. Chunk lengths: be32 in util/bytes.h; chunk CRCs: util/crc32.h.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "bytes.h" // putBe32
#include "crc32.h" // the chunk CRC

namespace sa_util
{
    // One PNG chunk appended to `out`: length (big-endian), the 4-letter type, the data, the CRC of type + data.
    // The one copy: the launcher's writePng (launcher/core/png.cpp) and the game's screenshot writer (platform_sdl3.cpp).
    inline void pngChunk(std::vector<uint8_t> &out, const char *type, const std::vector<uint8_t> &data)
    {
        putBe32(out, static_cast<uint32_t>(data.size()));
        const size_t start = out.size();
        out.insert(out.end(), type, type + 4);
        out.insert(out.end(), data.begin(), data.end());
        putBe32(out, crc32(out.data() + start, out.size() - start));
    }

    // One scanline unfiltered: `src` = the row's `stride` filtered bytes (after the filter byte `filter`), `dst` = the
    // unfiltered row written here, `up` = the unfiltered row above (nullptr for the top row: zeros), `bpp` = bytes per pixel.
    // Filters 1 Sub, 2 Up, 3 Average, 4 Paeth; any other value copies the bytes.
    // The one copy: src/game/sa_teximage.cpp decodePng and the Mod Bay thumbnails call it.
    inline void pngUnfilterRow(int filter, const uint8_t *src, uint8_t *dst, const uint8_t *up, size_t stride, size_t bpp)
    {
        for (size_t x = 0; x < stride; ++x)
        {
            const int a = x >= bpp ? dst[x - bpp] : 0;
            const int b = up ? up[x] : 0;
            const int c = (up && x >= bpp) ? up[x - bpp] : 0;
            int v = src[x];
            switch (filter)
            {
            case 1: v += a; break;
            case 2: v += b; break;
            case 3: v += (a + b) / 2; break;
            case 4:
            {
                const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
                break;
            }
            default: break;
            }
            dst[x] = static_cast<uint8_t>(v);
        }
    }
}
