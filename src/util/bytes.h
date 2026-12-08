// [sa] Little / big endian integers in a byte buffer (file formats: zip, PNG, IMG, TXD ...), header-only standard C++.
// Not the guest RAM accessors (src/game/sa_guest.h). ONE copy here instead of one per file (docs/HELPERS.md).
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace sa_util
{
    // little endian 16 / 32 bits at p
    inline uint16_t le16(const uint8_t *p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
    inline uint32_t le32(const uint8_t *p)
    {
        return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    }
    // big endian 32 bits at p (PNG)
    inline uint32_t be32(const uint8_t *p)
    {
        return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | p[3];
    }
    // v appended little endian, 2 / 4 bytes, to a byte vector or a std::string (zip headers, RenderWare chunks)
    template <class Out>
    inline void putLe16(Out &out, uint32_t v)
    {
        out.push_back(static_cast<typename Out::value_type>(v & 0xFF));
        out.push_back(static_cast<typename Out::value_type>((v >> 8) & 0xFF));
    }
    template <class Out>
    inline void putLe32(Out &out, uint32_t v)
    {
        putLe16(out, v & 0xFFFF);
        putLe16(out, v >> 16);
    }
    // v appended little endian, 8 bytes
    template <class Out>
    inline void putLe64(Out &out, uint64_t v)
    {
        putLe32(out, static_cast<uint32_t>(v));
        putLe32(out, static_cast<uint32_t>(v >> 32));
    }
    // a float's IEEE bits appended little endian, 4 bytes (RenderWare / COL fields)
    template <class Out>
    inline void putLeF32(Out &out, float v)
    {
        uint32_t u;
        std::memcpy(&u, &v, 4);
        putLe32(out, u);
    }
    // v appended big endian (PNG)
    inline void putBe32(std::vector<uint8_t> &out, uint32_t v)
    {
        out.push_back(static_cast<uint8_t>(v >> 24));
        out.push_back(static_cast<uint8_t>(v >> 16));
        out.push_back(static_cast<uint8_t>(v >> 8));
        out.push_back(static_cast<uint8_t>(v));
    }
}
