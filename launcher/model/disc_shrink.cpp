#include "disc_shrink.h"

#include "core/i18n.h"
#include "disc_check.h" // sizeLabel
#include "system.h"     // pathText

#include "disc/iso_image.h"
#include "util/sha1.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <thread>
#include <vector>

#include "core/mods/mod_limits.h" // freeBytesAt

namespace fs = std::filesystem;

namespace launcher
{
    namespace
    {
        constexpr uint32_t kBlock = 2048;
        constexpr uint32_t kHeader = 124;
        constexpr uint32_t kBatch = 8192; // blocks worked on at a time (16 MB)

        // how a block is kept (the numbers of the format)
        enum : uint8_t
        {
            kPacked = 0,
            kPlain = 4,
            kSame = 5, // the same bytes as an earlier block
            kRepeatShort = 7,
            kRepeatLong = 8,
            kSameAsLast = 9,
            kSameNext = 10,
        };

        struct Entry
        {
            uint8_t kind = kPacked;
            uint16_t crc = 0;
            uint32_t length = 0;
            uint64_t at = 0; // place in the file; of kSame: the earlier block
        };

        void big(uint8_t *p, uint64_t v, int bytes)
        {
            for (int i = 0; i < bytes; ++i)
                p[i] = static_cast<uint8_t>(v >> (8 * (bytes - 1 - i)));
        }

        // CRC-16 of the format: polynomial 0x1021, starts at 0xFFFF
        uint16_t crc16(const uint8_t *p, size_t n, uint16_t crc = 0xFFFF)
        {
            static const std::array<uint16_t, 256> table = [] {
                std::array<uint16_t, 256> t{};
                for (uint32_t i = 0; i < 256; ++i)
                {
                    uint32_t c = i << 8;
                    for (int b = 0; b < 8; ++b)
                        c = c & 0x8000 ? (c << 1) ^ 0x1021 : c << 1;
                    t[i] = static_cast<uint16_t>(c);
                }
                return t;
            }();
            while (n--)
                crc = static_cast<uint16_t>(crc << 8 ^ table[(crc >> 8 ^ *p++) & 0xFF]);
            return crc;
        }

        // work(from, to, worker) on all processor cores
        template <class F>
        void onAllCores(uint32_t count, unsigned workers, F &&work)
        {
            std::vector<std::thread> threads;
            for (unsigned w = 1; w < workers; ++w)
                threads.emplace_back([&, w] { work(uint32_t(uint64_t(count) * w / workers), uint32_t(uint64_t(count) * (w + 1) / workers), w); });
            work(0u, uint32_t(uint64_t(count) / workers), 0u);
            for (std::thread &t : threads)
                t.join();
        }

        // The blocks seen so far by their SHA-1 (its first 16 bytes), to keep equal ones once.
        class Seen
        {
        public:
            explicit Seen(uint32_t count)
            {
                size_t n = 1024;
                while (n < size_t(count) * 2)
                    n *= 2;
                m_places.assign(n, UINT32_MAX);
                m_keys.resize(count);
            }
            // the earlier block with this key, or `block` itself, which is then remembered
            uint32_t find(const std::array<uint8_t, 16> &key, uint32_t block)
            {
                uint64_t h;
                std::memcpy(&h, key.data(), 8);
                for (size_t i = h & (m_places.size() - 1);; i = (i + 1) & (m_places.size() - 1))
                {
                    if (m_places[i] == UINT32_MAX)
                    {
                        m_places[i] = block;
                        m_keys[block] = key;
                        return block;
                    }
                    if (m_keys[m_places[i]] == key)
                        return m_places[i];
                }
            }

        private:
            std::vector<uint32_t> m_places;
            std::vector<std::array<uint8_t, 16>> m_keys;
        };

        class BitWriter
        {
        public:
            void put(uint64_t value, int bits)
            {
                for (int i = bits - 1; i >= 0; --i)
                {
                    m_byte = static_cast<uint8_t>(m_byte << 1 | (value >> i & 1));
                    if (++m_used == 8)
                        bytes.push_back(m_byte), m_used = 0;
                }
            }
            void finish()
            {
                if (m_used)
                    put(0, 8 - m_used);
            }
            std::vector<uint8_t> bytes;

        private:
            uint8_t m_byte = 0;
            int m_used = 0;
        };

        int bitsFor(uint64_t v)
        {
            int n = 0;
            while (v)
                ++n, v >>= 1;
            return n;
        }

        // The list of blocks in its packed form: the kinds (runs shortened, Huffman coded), then each block's length and checksum.
        std::vector<uint8_t> packList(const std::vector<Entry> &entries, uint64_t firstAt)
        {
            uint16_t crc = 0xFFFF;
            uint32_t longest = 0;
            uint64_t lastSame = 0, farthest = 0;
            std::vector<uint8_t> kinds(entries.size());
            for (size_t i = 0; i < entries.size(); ++i)
            {
                const Entry &e = entries[i];
                uint8_t raw[12];
                raw[0] = e.kind;
                big(raw + 1, e.length, 3);
                big(raw + 4, e.at, 6);
                big(raw + 10, e.crc, 2);
                crc = crc16(raw, sizeof raw, crc);
                kinds[i] = e.kind;
                if (e.kind == kPacked)
                    longest = std::max(longest, e.length);
                if (e.kind != kSame)
                    continue;
                if (e.at == lastSame)
                    kinds[i] = kSameAsLast;
                else if (e.at == lastSame + 1)
                    kinds[i] = kSameNext;
                else
                    farthest = std::max(farthest, e.at);
                lastSame = e.at;
            }
            std::vector<uint8_t> symbols;
            for (size_t i = 0; i < kinds.size();)
            {
                size_t run = 1;
                while (i + run < kinds.size() && kinds[i + run] == kinds[i])
                    ++run;
                i += run;
                const uint8_t kind = kinds[i - 1];
                symbols.push_back(kind);
                for (--run; run >= 3;) // "once more, and N more"
                    if (run < 19)
                    {
                        symbols.insert(symbols.end(), {kRepeatShort, static_cast<uint8_t>(run - 3)});
                        run = 0;
                    }
                    else
                    {
                        const size_t n = std::min<size_t>(run - 19, 255);
                        symbols.insert(symbols.end(), {kRepeatLong, static_cast<uint8_t>(n >> 4), static_cast<uint8_t>(n & 15)});
                        run -= n + 19;
                    }
                symbols.insert(symbols.end(), run, kind);
            }

            // Huffman code lengths for the 16 symbols, at most 8 bits: halve the counts until it fits
            std::array<uint64_t, 16> counts{};
            for (uint8_t s : symbols)
                ++counts[s];
            for (int i = 0; std::count(counts.begin(), counts.end(), 0u) > 14; ++i)
                counts[static_cast<size_t>(i)] += counts[static_cast<size_t>(i)] == 0; // a code needs two symbols
            std::array<int, 16> length;
            for (;;)
            {
                struct Node { uint64_t count; std::vector<int> symbols; };
                std::vector<Node> nodes;
                length.fill(0);
                for (int s = 0; s < 16; ++s)
                    if (counts[static_cast<size_t>(s)])
                        nodes.push_back({counts[static_cast<size_t>(s)], {s}});
                while (nodes.size() > 1)
                {
                    std::sort(nodes.begin(), nodes.end(), [](const Node &a, const Node &b) { return a.count > b.count; });
                    Node a = std::move(nodes.back());
                    nodes.pop_back();
                    nodes.back().count += a.count;
                    nodes.back().symbols.insert(nodes.back().symbols.end(), a.symbols.begin(), a.symbols.end());
                    for (int s : nodes.back().symbols)
                        ++length[static_cast<size_t>(s)];
                }
                if (*std::max_element(length.begin(), length.end()) <= 8)
                    break;
                for (uint64_t &c : counts)
                    c = (c + 1) / 2;
            }
            std::array<uint32_t, 16> code{};
            uint32_t next = 0;
            for (int bits = 8; bits > 0; --bits)
            {
                for (size_t s = 0; s < 16; ++s)
                    if (length[s] == bits)
                        code[s] = next++;
                next >>= 1;
            }

            const int lengthBits = bitsFor(longest), sameBits = bitsFor(farthest);
            BitWriter out;
            for (size_t s = 0; s < 16; ++s)
            {
                out.put(static_cast<uint64_t>(length[s]), 4);
                if (length[s] == 1)
                    out.put(1, 4); // a lone 1 starts a run; 1 1 is a 1
            }
            for (uint8_t s : symbols)
                out.put(code[s], length[s]);
            for (size_t i = 0; i < entries.size(); ++i)
            {
                if (kinds[i] == kPacked)
                    out.put(entries[i].length, lengthBits);
                if (kinds[i] == kPacked || kinds[i] == kPlain)
                    out.put(entries[i].crc, 16);
                if (kinds[i] == kSame)
                    out.put(entries[i].at, sameBits);
            }
            out.finish();

            std::vector<uint8_t> list(16);
            big(&list[0], out.bytes.size(), 4);
            big(&list[4], firstAt, 6);
            big(&list[10], crc, 2);
            list[12] = static_cast<uint8_t>(lengthBits);
            list[13] = static_cast<uint8_t>(sameBits);
            list.insert(list.end(), out.bytes.begin(), out.bytes.end());
            return list;
        }

        struct Packer // one for each core
        {
            z_stream z{};
            bool ready = false;
            std::vector<uint8_t> out; // the packed blocks of this core's part, one after the other
            ~Packer()
            {
                if (ready)
                    deflateEnd(&z);
            }
        };

        // holds while `paused` (the phone's app in the background); false when told to stop meanwhile
        bool waitWhilePaused(ShrinkProgress &progress)
        {
            while (progress.paused && !progress.stop)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            return !progress.stop;
        }

        bool writeChd(const gtasa::IsoImage &iso, std::ofstream &file, ShrinkProgress &progress)
        {
            const uint32_t blocks = iso.totalSectors();
            std::vector<Entry> entries(blocks);
            Seen seen(blocks);
            gtasa::Sha1 all;

            // the header comes last, when the checksums are known; behind it one note: "this is a DVD"
            const uint8_t note[] = {'D', 'V', 'D', ' ', 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            std::vector<uint8_t> head(kHeader, 0);
            file.write(reinterpret_cast<const char *>(head.data()), kHeader);
            file.write(reinterpret_cast<const char *>(note), sizeof note);
            const uint64_t firstAt = kHeader + sizeof note;
            uint64_t at = firstAt;

            const unsigned cores = std::clamp(std::thread::hardware_concurrency(), 1u, 32u);
            std::vector<Packer> packers(cores);
            for (Packer &p : packers)
            {
                if (deflateInit2(&p.z, Z_BEST_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
                    return false;
                p.ready = true;
            }
            std::vector<uint8_t> data(size_t(kBatch) * kBlock);
            std::vector<std::array<uint8_t, 16>> keys(kBatch);
            for (uint32_t first = 0; first < blocks && file && waitWhilePaused(progress); first += kBatch)
            {
                const uint32_t n = std::min(kBatch, blocks - first);
                if (!iso.readSectors(first, n, data.data()))
                    return false;
                std::thread whole([&] { all.update(data.data(), size_t(n) * kBlock); });
                onAllCores(n, cores, [&](uint32_t from, uint32_t to, unsigned) {
                    for (uint32_t i = from; i < to; ++i)
                    {
                        gtasa::Sha1 h;
                        h.update(&data[size_t(i) * kBlock], kBlock);
                        const auto digest = h.digest();
                        std::copy_n(digest.begin(), 16, keys[i].begin());
                        entries[first + i].crc = crc16(&data[size_t(i) * kBlock], kBlock);
                    }
                });
                whole.join();
                for (uint32_t i = 0; i < n; ++i)
                    if (const uint32_t earlier = seen.find(keys[i], first + i); earlier != first + i)
                        entries[first + i] = {kSame, 0, 0, earlier};
                onAllCores(n, cores, [&](uint32_t from, uint32_t to, unsigned w) {
                    Packer &p = packers[w];
                    p.out.clear();
                    uint8_t packed[kBlock];
                    for (uint32_t i = from; i < to; ++i)
                    {
                        Entry &e = entries[first + i];
                        if (e.kind == kSame)
                            continue;
                        const uint8_t *block = &data[size_t(i) * kBlock];
                        deflateReset(&p.z);
                        p.z.next_in = const_cast<Bytef *>(block);
                        p.z.avail_in = kBlock;
                        p.z.next_out = packed;
                        p.z.avail_out = kBlock - 1; // not smaller: kept as it is
                        const bool smaller = deflate(&p.z, Z_FINISH) == Z_STREAM_END;
                        e.kind = smaller ? kPacked : kPlain;
                        e.length = smaller ? kBlock - 1 - p.z.avail_out : kBlock;
                        const uint8_t *bytes = smaller ? packed : block;
                        p.out.insert(p.out.end(), bytes, bytes + e.length);
                    }
                });
                for (uint32_t i = 0; i < n; ++i)
                    if (Entry &e = entries[first + i]; e.kind != kSame)
                    {
                        e.at = at;
                        at += e.length;
                    }
                for (const Packer &p : packers)
                    file.write(reinterpret_cast<const char *>(p.out.data()), static_cast<std::streamsize>(p.out.size()));
                progress.done += uint64_t(n) * kBlock;
            }
            if (progress.stop || !file)
                return false;

            const std::vector<uint8_t> list = packList(entries, firstAt);
            file.write(reinterpret_cast<const char *>(list.data()), static_cast<std::streamsize>(list.size()));

            const auto rawHash = all.digest();
            gtasa::Sha1 noteHash, sum;
            noteHash.update(note + 16, 1);
            const auto noteDigest = noteHash.digest();
            sum.update(rawHash.data(), rawHash.size());
            sum.update(note, 4);
            sum.update(noteDigest.data(), noteDigest.size());
            const auto sumHash = sum.digest();
            std::memcpy(&head[0], "MComprHD", 8);
            big(&head[8], kHeader, 4);
            big(&head[12], 5, 4); // version
            std::memcpy(&head[16], "zlib", 4);
            big(&head[32], uint64_t(blocks) * kBlock, 8);
            big(&head[40], at, 8);      // the list
            big(&head[48], kHeader, 8); // the note
            big(&head[56], kBlock, 4);
            big(&head[60], kBlock, 4);
            std::copy(rawHash.begin(), rawHash.end(), head.begin() + 64);
            std::copy(sumHash.begin(), sumHash.end(), head.begin() + 84);
            file.seekp(0);
            file.write(reinterpret_cast<const char *>(head.data()), kHeader);
            file.close();
            return bool(file);
        }

        // every sector of the new file, through the game's reader, against the .iso's
        bool holdsTheSame(const gtasa::IsoImage &iso, const fs::path &chd, ShrinkProgress &progress)
        {
            gtasa::IsoImage copy;
            if (!copy.open(chd) || !copy.isCompressed() || copy.totalSectors() != iso.totalSectors())
                return false;
            constexpr uint32_t kAtOnce = 1024;
            std::vector<uint8_t> a(size_t(kAtOnce) * kBlock), b(a.size());
            for (uint32_t first = 0; first < iso.totalSectors() && waitWhilePaused(progress); first += kAtOnce)
            {
                const uint32_t n = std::min(kAtOnce, iso.totalSectors() - first);
                if (!iso.readSectors(first, n, a.data()) || !copy.readSectors(first, n, b.data()) || std::memcmp(a.data(), b.data(), size_t(n) * kBlock) != 0)
                    return false;
                progress.done += uint64_t(n) * kBlock;
            }
            return true;
        }
    }

    uint64_t shrinkSpaceNeeded(uint64_t isoBytes) { return isoBytes * 2 / 3 + (256ull << 20); }

    std::string shrinkSpaceProblem(uint64_t isoBytes, uint64_t freeBytes)
    {
        const uint64_t need = shrinkSpaceNeeded(isoBytes);
        if (freeBytes >= need)
            return {};
        return trf("Not enough free space: this needs {0} and {1} is free. Free up {2} more.", {sizeLabel(need), sizeLabel(freeBytes), sizeLabel(need - freeBytes)});
    }

    bool shrinkDisc(const fs::path &isoPath, const fs::path &out, ShrinkProgress &progress, std::string &error)
    {
        error.clear();
        progress.done = 0;
        progress.checking = false;
        gtasa::IsoImage iso;
        if (!iso.open(isoPath) || iso.isCompressed() || iso.sizeBytes() % kBlock != 0)
        {
            error = tr("This disc image can't be made smaller.");
            return false;
        }
        progress.total = iso.sizeBytes() * 2; // written, then read back
        std::error_code ec;
        if (fs::exists(out, ec))
        {
            error = trf("{0} is already there. Nothing was changed.", {pathText(out)});
            return false;
        }
        fs::path part = out;
        part += ".part";
        fs::remove(part, ec); // one left by a run that was cut off (the app closed, the power went): its space counts as free
        fs::create_directories(out.parent_path(), ec); // a phone's disc folder in the app's storage may not be there yet
        if (error = shrinkSpaceProblem(iso.sizeBytes(), core::modinstall::freeBytesAt(out.parent_path())); !error.empty())
            return false;
        bool ok = false;
        {
            std::ofstream file(part, std::ios::binary | std::ios::trunc);
            ok = file && writeChd(iso, file, progress);
        }
        if (!ok && !progress.stop)
            error = trf("Couldn't write {0}. Is the drive full or read-only?", {pathText(out)});
        if (ok && !progress.stop)
        {
            progress.checking = true;
            ok = holdsTheSame(iso, part, progress);
            if (!ok && !progress.stop)
                error = tr("The smaller copy didn't match your disc image, so it was removed. Your disc image is unchanged.");
        }
        if (ok && !progress.stop)
        {
            fs::rename(part, out, ec);
            ok = !ec;
            if (!ok)
                error = trf("Couldn't write {0}. Is the drive full or read-only?", {pathText(out)});
        }
        if (!ok || progress.stop)
        {
            fs::remove(part, ec);
            return false;
        }
        return true;
    }
}
