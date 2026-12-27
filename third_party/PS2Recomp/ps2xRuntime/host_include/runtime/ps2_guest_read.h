// [sa] File reads into guest RAM. A game may write protect pages of its RAM to see which ones change (San Andreas, sa_pardraw_mem.h): its fault
// handler opens a page for our own writes, but the system does not fault when it writes for us. fread, istream::read, read, ReadFile and
// recv into such a page fail (EFAULT, ERROR_NOACCESS), "Load Failed!" for a save. So whoever reads a file into memory the guest gave uses these:
// into such memory in pieces through a buffer, everywhere else straight as before. tools/guest_read_check.py finds a read that does not.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <istream>
#include <memory>

namespace ps2_guest_read
{
    // all of [at, at + bytes) is memory with pages that may be protected. Not set: no such memory in this program. A range that runs out of
    // that memory is "no": the read fails as it always did, the copy would crash
    using Guarded = bool (*)(const void *at, size_t bytes);
    inline std::atomic<Guarded> g_guarded{nullptr};

    inline constexpr size_t kPiece = 64u << 10;

    // readSome(to, n) -> bytes read, fewer than n only at the end or for an error; returns their sum
    template <class ReadSome>
    size_t into(void *destination, size_t bytes, ReadSome &&readSome)
    {
        const Guarded guarded = g_guarded.load(std::memory_order_acquire);
        if (!guarded || bytes == 0u || !guarded(destination, bytes))
            return readSome(destination, bytes);
        const std::unique_ptr<uint8_t[]> piece(new uint8_t[std::min(bytes, kPiece)]);
        size_t done = 0u;
        while (done < bytes)
        {
            const size_t want = std::min(bytes - done, kPiece), got = readSome(static_cast<void *>(piece.get()), want);
            std::memcpy(static_cast<uint8_t *>(destination) + done, piece.get(), got);
            done += got;
            if (got < want)
                break;
        }
        return done;
    }
    // as std::fread(destination, 1, bytes, from); ferror and feof as after it
    inline size_t file(void *destination, size_t bytes, std::FILE *from)
    {
        return into(destination, bytes, [from](void *to, size_t n) { return std::fread(to, 1u, n, from); });
    }
    // as from.read and gcount; the stream's state as after it
    inline size_t stream(void *destination, size_t bytes, std::istream &from)
    {
        return into(destination, bytes, [&from](void *to, size_t n) {
            from.read(static_cast<char *>(to), static_cast<std::streamsize>(n));
            return static_cast<size_t>(from.gcount());
        });
    }
}
