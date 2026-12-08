// [sa] zlib inflate into a byte vector with a size limit: ONE copy (was platform_sdl3.cpp's platform::inflate and
// game/sa_mod_install_zlib.h's inflateZlib, line for line the same). Header-only; needs zlib's <zlib.h>, so only code that
// links zlib includes it (the platform layer, the launcher, the mod-install test), never the standard-C++-only util headers.
#pragma once

#include <zlib.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sa_util
{
    // `raw` deflate (a .zip entry's, method 8) or a zlib stream into `out`, at most `limit` bytes; false on bad or
    // truncated data or when the result would be larger than `limit`
    inline bool zlibInflate(const uint8_t *data, size_t size, bool raw, size_t limit, std::vector<uint8_t> &out)
    {
        out.clear();
        z_stream z{};
        if (inflateInit2(&z, raw ? -MAX_WBITS : MAX_WBITS) != Z_OK)
            return false;
        z.next_in = const_cast<Bytef *>(data);
        z.avail_in = static_cast<uInt>(size);
        uint8_t buf[1 << 15];
        int rc = Z_OK;
        while (rc == Z_OK)
        {
            z.next_out = buf;
            z.avail_out = sizeof(buf);
            rc = ::inflate(&z, Z_NO_FLUSH);
            if (rc != Z_OK && rc != Z_STREAM_END)
                break;
            out.insert(out.end(), buf, buf + (sizeof(buf) - z.avail_out));
            if (out.size() > limit)
            {
                rc = Z_BUF_ERROR;
                break;
            }
            if (rc == Z_OK && z.avail_in == 0 && z.avail_out != 0)
                break; // truncated input
        }
        inflateEnd(&z);
        return rc == Z_STREAM_END;
    }

    // `data` as raw deflate (a .zip entry's, method 8), level 6, into `out`; false when zlib refuses
    inline bool zlibDeflateRaw(const uint8_t *data, size_t size, std::vector<uint8_t> &out)
    {
        z_stream z{};
        if (deflateInit2(&z, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
            return false;
        out.resize(deflateBound(&z, uLong(size)));
        z.next_in = const_cast<Bytef *>(data);
        z.avail_in = uInt(size);
        z.next_out = out.data();
        z.avail_out = uInt(out.size());
        const int rc = ::deflate(&z, Z_FINISH);
        if (rc == Z_STREAM_END)
            out.resize(z.total_out);
        deflateEnd(&z);
        return rc == Z_STREAM_END;
    }
}
