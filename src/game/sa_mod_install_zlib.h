// [sa] The zlib inflater for sa_mod_install.h where the platform layer is not linked: the launcher (its mods code and the
// phone's libz) and the desktop test (tests/mod_install). The game passes platform::inflate instead. Header-only on purpose: the
// game's source glob compiles every src/**.cpp, and the game gets zlib through its platform library, not this header.
#pragma once

#include "util/zlib_util.h" // sa_util::zlibInflate (needs zlib)

#include <cstdint>
#include <vector>

namespace gtasa::modinstall
{
    // Raw deflate (zip method 8) into `out`, at most `limit` bytes.
    inline bool inflateZlib(const uint8_t *data, size_t size, size_t limit, std::vector<uint8_t> &out)
    {
        return sa_util::zlibInflate(data, size, true, limit, out);
    }
}
