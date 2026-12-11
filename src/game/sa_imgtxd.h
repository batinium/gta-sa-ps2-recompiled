// [sa] Texture dictionaries read from inside a mod's .img archive, without unpacking it (docs/MODS.md "`.img` inside a mod"):
// the directory of a PC VER2 archive of any size, one entry's bytes, and a dictionary's texture names from its chunk headers.
// A texture pack such as RoSA Project Evolved ships gigabytes of dictionaries in three archives; reading an archive whole, or
// unpacking it beside itself, is out of the question. Header-only, standard C++ (tests/imgtxd, tools/imgtxd_check.py).
#pragma once

#include "util/bytes.h"
#include "util/str.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace sa::imgtxd
{
    constexpr uint64_t kSector = 2048;

    struct Entry
    {
        std::string name; // lowercase
        uint64_t offset = 0, bytes = 0; // in the archive file
    };

    // `n` bytes of `path` from `offset`; false (out empty) when the file does not hold them
    inline bool readRange(std::ifstream &in, uint64_t offset, uint64_t n, std::vector<uint8_t> &out)
    {
        out.resize(static_cast<size_t>(n));
        in.clear();
        in.seekg(static_cast<std::streamoff>(offset));
        if (in && in.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(n)))
            return true;
        out.clear();
        return false;
    }
    // The bytes of a file, or of `length` bytes of it from `offset` (length 0: the whole file); false when over `limit`
    inline bool readFileOrRange(const std::filesystem::path &path, uint64_t offset, uint64_t length, uint64_t limit, std::vector<uint8_t> &out)
    {
        out.clear();
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in)
            return false;
        const uint64_t size = static_cast<uint64_t>(in.tellg());
        const uint64_t n = length ? length : size;
        if (n == 0 || n > limit || offset > size || n > size - offset)
            return false;
        return readRange(in, offset, n, out);
    }

    // The directory of a VER2 archive. Entries outside the file or with an unusable name are left out; false: not a VER2 archive.
    inline bool readArchiveDirectory(const std::filesystem::path &path, std::vector<Entry> &out)
    {
        out.clear();
        std::error_code ec;
        const uint64_t size = std::filesystem::file_size(path, ec);
        std::ifstream in(path, std::ios::binary);
        std::vector<uint8_t> b;
        if (ec || !in || size < 8 || !readRange(in, 0, 8, b) || std::memcmp(b.data(), "VER2", 4) != 0)
            return false;
        const uint32_t n = sa_util::le32(&b[4]);
        if (n == 0 || n > 100000 || 8ull + 32ull * n > size || !readRange(in, 8, 32ull * n, b))
            return false;
        for (uint32_t i = 0; i < n; ++i)
        {
            const uint8_t *r = &b[32 * size_t(i)];
            uint64_t sectors = sa_util::le16(r + 4);
            if (sectors == 0) // the PC's second size field (archive size) when the streaming size is 0
                sectors = sa_util::le16(r + 6);
            Entry e;
            const char *name = reinterpret_cast<const char *>(r + 8);
            e.name = sa_util::lower(std::string(name, strnlen(name, 24)));
            e.offset = uint64_t(sa_util::le32(r)) * kSector;
            if (e.name.empty() || e.name.find_first_of("/\\") != std::string::npos || sectors == 0 || e.offset >= size)
                continue;
            e.bytes = std::min(sectors * kSector, size - e.offset); // the last entry may end before its last sector does
            out.push_back(std::move(e));
        }
        return true;
    }

    // A dictionary entry without the padding to the sector: its own chunk's size (the entry's when that does not fit)
    inline uint64_t dictionaryBytes(const std::vector<uint8_t> &head, uint64_t entryBytes)
    {
        if (head.size() < 12)
            return entryBytes;
        const uint64_t n = 12ull + sa_util::le32(&head[4]);
        return n <= entryBytes ? n : entryBytes;
    }

    // The texture names (lowercase) of a dictionary file, or of the dictionary at [offset, offset + length) of `path` (length 0: the
    // whole file), reading only the chunk headers (a pack's dictionaries are gigabytes). false: not a dictionary.
    inline bool textureNames(const std::filesystem::path &path, uint64_t offset, uint64_t length, std::vector<std::string> &out)
    {
        out.clear();
        std::ifstream in(path, std::ios::binary);
        const uint64_t end = length ? offset + length : ~0ull;
        uint64_t at = offset;
        uint8_t h[12];
        auto header = [&](uint64_t pos) {
            in.clear();
            in.seekg(static_cast<std::streamoff>(pos));
            return pos + 12 <= end && in && in.read(reinterpret_cast<char *>(h), 12);
        };
        if (!in || !header(at) || sa_util::le32(h) != 0x16u || !header(at + 12) || sa_util::le32(h) != 0x01u)
            return false;
        at += 24ull + sa_util::le32(h + 4);
        for (int guard = 0; guard < 4096 && header(at); ++guard)
        {
            const uint32_t type = sa_util::le32(h), size = sa_util::le32(h + 4);
            if (type == 0x15u)
            {
                char body[40];
                if (header(at + 12) && sa_util::le32(h) == 0x01u && in.read(body, sizeof(body)))
                    out.push_back(sa_util::lower(std::string(body + 8, strnlen(body + 8, 32))));
            }
            else if (size > (1u << 28))
                break;
            at += 12ull + size;
        }
        return true;
    }

    // ---- `txdp` lines of an IDE file: child dictionary, parent dictionary ----
    // The PC game looks for a texture in the child first, then in its parent; a pack puts the textures many dictionaries share into
    // parents of its own (vegase_gene). The console would need a dictionary slot for each parent, and has about six free: lines whose
    // parent `hostOwned(parent)` says the host reads are collected in `parentOf` and taken out of the text, the others stay.
    template <class F>
    std::vector<uint8_t> takeTxdParents(const std::vector<uint8_t> &ide, F &&hostOwned, std::vector<std::pair<std::string, std::string>> &parentOf)
    {
        std::vector<uint8_t> out;
        out.reserve(ide.size());
        bool in = false;
        for (size_t at = 0; at < ide.size();)
        {
            size_t nl = at;
            while (nl < ide.size() && ide[nl] != '\n')
                ++nl;
            const size_t next = nl < ide.size() ? nl + 1 : nl;
            std::string line(ide.begin() + static_cast<std::ptrdiff_t>(at), ide.begin() + static_cast<std::ptrdiff_t>(nl));
            line = sa_util::lower(sa_util::trim(line.substr(0, line.find('#'))));
            bool keep = true;
            if (line == "txdp")
                in = true;
            else if (line == "end")
                in = false;
            else if (in && !line.empty())
            {
                const size_t sep = line.find_first_of(", \t");
                const size_t second = sep == std::string::npos ? sep : line.find_first_not_of(", \t", sep);
                if (second != std::string::npos)
                {
                    const size_t stop = line.find_first_of(", \t", second);
                    const std::string child = line.substr(0, sep);
                    const std::string parent = line.substr(second, stop == std::string::npos ? stop : stop - second);
                    if (child != parent && hostOwned(parent))
                    {
                        parentOf.emplace_back(child, parent);
                        keep = false;
                    }
                }
            }
            if (keep)
                out.insert(out.end(), ide.begin() + static_cast<std::ptrdiff_t>(at), ide.begin() + static_cast<std::ptrdiff_t>(next));
            at = next;
        }
        return out;
    }
}
