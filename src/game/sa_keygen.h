// [sa] The game's name keys (CKeyGen): the key a model info keeps at CBaseModelInfo +4. Header-only, host side.
#pragma once

#include "util/crc32.h"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>

namespace gtasa::keygen
{
    // CKeyGen::GetUppercaseKey: CRC-32 (0xEDB88320) of the upper-case name, start 0xFFFFFFFF, no final xor; that is the
    // complement of the standard CRC-32 (util/crc32.h, which starts from ~0 and xors at the end).
    // The one copy: sa_moddraw.cpp modelKey() calls it.
    inline uint32_t uppercaseKey(const std::string &name)
    {
        std::string upper(name.size(), '\0');
        for (size_t i = 0; i < name.size(); ++i)
            upper[i] = static_cast<char>(std::toupper(uint8_t(name[i])));
        return ~sa_util::crc32(reinterpret_cast<const uint8_t *>(upper.data()), upper.size());
    }
} // namespace gtasa::keygen
