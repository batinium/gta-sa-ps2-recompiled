// [sa] CRC-32 (IEEE, reflected polynomial 0xEDB88320: zip, PNG, gzip), header-only standard C++. ONE copy here instead
// of one per file (docs/HELPERS.md).
#pragma once

#include <cstddef>
#include <cstdint>

namespace sa_util
{
    // the CRC-32 of `size` bytes; pass the previous result as `crc` to continue over more data (0 to start)
    inline uint32_t crc32(const uint8_t *data, size_t size, uint32_t crc = 0)
    {
        struct Table
        {
            uint32_t v[256];
            Table()
            {
                for (uint32_t i = 0; i < 256; ++i)
                {
                    uint32_t c = i;
                    for (int k = 0; k < 8; ++k)
                        c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                    v[i] = c;
                }
            }
        };
        static const Table table; // built once, thread-safe
        crc = ~crc;
        for (size_t i = 0; i < size; ++i)
            crc = table.v[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
        return ~crc;
    }
}
