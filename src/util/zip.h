// [sa] Reading a .zip through its central directory, the parts every reader shares (header-only, standard C++): the
// end record, one directory record, where an entry's data starts. The policies (limits, unsafe names, what an error says,
// inflating) stay with each reader: the game's installer (sa_modmgr.cpp), the phone installer (sa_mod_install.cpp) and the
// launcher's pack check (launcher/model/pack_status.cpp). No zip64 (callers refuse its 0xFFFF / 0xFFFFFFFF markers).
#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <istream>
#include <string>
#include <vector>

#include "util/bytes.h"
#include "util/crc32.h"

namespace sa_util::zip
{
    constexpr uint32_t kEndSignature = 0x06054b50u;   // end of central directory
    constexpr uint32_t kDirSignature = 0x02014b50u;   // central directory record
    constexpr uint32_t kLocalSignature = 0x04034b50u; // local file header

    struct End
    {
        uint32_t entries = 0, dirSize = 0, dirOffset = 0;
    };

    // The end record, searched backwards in the last 64 KB + 22 bytes of `in` (`fileSize` bytes long, at least 22).
    // false when there is none. Leaves the stream's state as the tail read left it (a caller may check it).
    inline bool findEnd(std::istream &in, uint64_t fileSize, End &out)
    {
        const uint64_t tailN = std::min<uint64_t>(fileSize, 65557);
        std::vector<uint8_t> tail(static_cast<size_t>(tailN));
        in.seekg(static_cast<std::streamoff>(fileSize - tailN));
        in.read(reinterpret_cast<char *>(tail.data()), static_cast<std::streamsize>(tailN));
        for (long i = static_cast<long>(tail.size()) - 22; i >= 0; --i)
            if (le32(&tail[static_cast<size_t>(i)]) == kEndSignature)
            {
                const uint8_t *e = &tail[static_cast<size_t>(i)];
                out.entries = le16(e + 10);
                out.dirSize = le32(e + 12);
                out.dirOffset = le32(e + 16);
                return true;
            }
        return false;
    }

    struct DirEntry
    {
        uint16_t flags = 0, method = 0;
        uint32_t crc = 0, compressed = 0, size = 0;
        uint32_t externalAttributes = 0, localOffset = 0;
        std::string name; // as stored (bytes, either separator)
    };

    enum class DirRead
    {
        Ok,
        BadEntry, // fewer than 46 bytes left or no record signature
        PastEnd,  // the name / extra / comment run past the directory
    };

    // The directory record at `pos` of `dir` (the whole central directory). Ok: `e` filled, `pos` moved past the record.
    inline DirRead readDirEntry(const std::vector<uint8_t> &dir, size_t &pos, DirEntry &e)
    {
        if (pos + 46 > dir.size() || le32(&dir[pos]) != kDirSignature)
            return DirRead::BadEntry;
        const uint8_t *h = &dir[pos];
        e.flags = le16(h + 8);
        e.method = le16(h + 10);
        e.crc = le32(h + 16);
        e.compressed = le32(h + 20);
        e.size = le32(h + 24);
        const uint16_t nameLen = le16(h + 28), extraLen = le16(h + 30), commentLen = le16(h + 32);
        e.externalAttributes = le32(h + 38);
        e.localOffset = le32(h + 42);
        if (pos + 46ull + nameLen + extraLen + commentLen > dir.size())
            return DirRead::PastEnd;
        e.name.assign(reinterpret_cast<const char *>(h + 46), nameLen);
        pos += 46ull + nameLen + extraLen + commentLen;
        return DirRead::Ok;
    }

    // what a failed readDirEntry means, as an installer tells the player ("" for Ok)
    inline const char *dirReadText(DirRead r)
    {
        return r == DirRead::BadEntry ? "damaged zip (bad central directory entry)"
               : r == DirRead::PastEnd ? "damaged zip (entry runs past the directory)"
                                       : "";
    }

    // The central directory (`end` from findEnd) read into `dir`; false when the read fails.
    inline bool readDirectory(std::istream &in, const End &end, std::vector<uint8_t> &dir)
    {
        dir.assign(end.dirSize, 0);
        in.seekg(end.dirOffset);
        in.read(reinterpret_cast<char *>(dir.data()), end.dirSize);
        return static_cast<bool>(in);
    }

    // Where the data of the entry whose local header is at `local` starts (after the header, its name and extra field).
    // false on an unreadable or bad local header. Clears the stream's error state first.
    inline bool dataStart(std::istream &in, uint64_t local, uint64_t &start)
    {
        uint8_t h[30];
        in.clear();
        in.seekg(static_cast<std::streamoff>(local));
        in.read(reinterpret_cast<char *>(h), 30);
        if (!in || le32(h) != kLocalSignature)
            return false;
        start = local + 30 + le16(h + 26) + le16(h + 28);
        return true;
    }

    // ---- cleanup F6: the steps both mod installers (sa_modmgr.cpp, sa_mod_install.cpp) took the same way ----

    // An installer's archive check: `fileSize` measured, the end record found and checked (zip64 markers, more than
    // `maxEntries` entries, the directory over `maxDir` bytes or outside the file), the directory read into `dir`. "" or
    // the error the player sees; `zip64Text` is the zip64 refusal, which each installer words its own way.
    inline std::string openArchive(std::istream &in, uint64_t &fileSize, End &end, std::vector<uint8_t> &dir, uint64_t maxEntries,
                                   uint64_t maxDir, const char *zip64Text)
    {
        in.seekg(0, std::ios::end);
        fileSize = static_cast<uint64_t>(in.tellg());
        if (fileSize < 22)
            return "not a zip file (too small)";
        if (!findEnd(in, fileSize, end))
            return "not a zip file (no central directory)";
        const uint32_t total = end.entries, cdSize = end.dirSize, cdOff = end.dirOffset;
        if (total == 0xFFFF || cdSize == 0xFFFFFFFFu || cdOff == 0xFFFFFFFFu)
            return zip64Text;
        if (total > maxEntries)
            return "the zip has more than " + std::to_string(maxEntries) + " entries";
        if (cdSize > maxDir || static_cast<uint64_t>(cdOff) + cdSize > fileSize)
            return "damaged zip (central directory outside the file)";
        if (!readDirectory(in, end, dir))
            return "damaged zip (central directory unreadable)";
        return {};
    }

    // An entry's bytes (`rel` names it in the errors) into `data`: the local header at `local` in a `fileSize`-byte
    // archive, `csize` stored bytes, kept as they are (method 0) or unpacked with `inflate` (empty: "this build cannot
    // unpack ..."; inflate(data, size, limit, out) is raw deflate into `out`, at most `limit` bytes), then `usize` bytes long
    // with CRC-32 `crc`. "" or the error the player sees.
    inline std::string readEntry(std::istream &in, uint64_t fileSize, const std::string &rel, uint32_t local, uint16_t method,
                                 uint32_t csize, uint32_t usize, uint32_t crc,
                                 const std::function<bool(const uint8_t *, size_t, size_t, std::vector<uint8_t> &)> &inflate,
                                 std::vector<uint8_t> &data)
    {
        uint64_t start = 0;
        if (!dataStart(in, local, start))
            return "damaged zip (bad local header of " + rel + ")";
        if (start + csize > fileSize)
            return "damaged zip (" + rel + " runs past the end of the file)";
        std::vector<uint8_t> packed(csize);
        in.seekg(static_cast<std::streamoff>(start));
        if (csize)
            in.read(reinterpret_cast<char *>(packed.data()), csize);
        if (!in)
            return "damaged zip (" + rel + " unreadable)";
        if (method == 0)
            data = std::move(packed);
        else if (!inflate)
            return "this build cannot unpack compressed zip entries";
        else if (!inflate(packed.data(), packed.size(), usize, data))
            return "damaged zip (" + rel + " does not unpack)";
        if (data.size() != usize)
            return "damaged zip (" + rel + " has the wrong size)";
        if (crc32(data.data(), data.size()) != crc)
            return "damaged zip (checksum of " + rel + " differs)";
        return {};
    }
}
