// [sa] CJ's clothes from a PC player.img: see sa_clothestex.h.
#include "game/sa_clothestex.h"
#include "core/rw/teximage.h"
#include "util/bytes.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace sa::clothes
{
    namespace teximage = core::rw::teximage;
    namespace
    {
        constexpr uint32_t kColours = 256;
        // The game puts one picture of the torso or the legs on another by adding the highest index in use below, plus 1, to the indices of
        // the upper one, in 8 bits (0x892440). Before clothes go on, the body, tattoos included, is brought down to 256 - 108 colours
        // (0x890740, a3 = 0x6C). So more than 108 colours in a piece run past 255 and come out as specks of what is below. Up to 9 tattoos are
        // put together the same way; the disc's have 16 colours each. Smaller pictures (faces, hair, hats, shoes) are used alone.
        constexpr uint32_t kLayerColours = 108, kTattooColours = 16, kLayerPixels = 128 * 256;

        uint32_t channel(uint32_t c, int k) { return (c >> (8 * k)) & 0xFFu; }
        uint32_t colourDistance(uint32_t a, uint32_t b)
        {
            uint32_t d = 0;
            for (int k = 0; k < 4; ++k)
            {
                const int x = int(channel(a, k)) - int(channel(b, k));
                d += uint32_t(x * x);
            }
            return d;
        }

        // At most `most` colours for the pixels of an image (R G B A bytes): exact when it has no more, else median cut
        std::vector<uint32_t> makePalette(const std::vector<uint32_t> &px, size_t most)
        {
            std::unordered_map<uint32_t, uint32_t> hist;
            for (uint32_t c : px)
                ++hist[c];
            std::vector<std::pair<uint32_t, uint32_t>> col(hist.begin(), hist.end()); // colour, count
            std::sort(col.begin(), col.end());
            std::vector<uint32_t> pal;
            if (col.size() <= most)
            {
                for (const auto &c : col)
                    pal.push_back(c.first);
                return pal;
            }
            struct Box
            {
                size_t begin, end;
                int axis = 0;
                uint64_t score = 0; // range x pixels: what is split next
            };
            auto measure = [&](Box b) {
                uint32_t lo[4] = {255, 255, 255, 255}, hi[4] = {0, 0, 0, 0};
                uint64_t n = 0;
                for (size_t i = b.begin; i < b.end; ++i)
                {
                    n += col[i].second;
                    for (int k = 0; k < 4; ++k)
                        lo[k] = std::min(lo[k], channel(col[i].first, k)), hi[k] = std::max(hi[k], channel(col[i].first, k));
                }
                for (int k = 1; k < 4; ++k)
                    if (hi[k] - lo[k] > hi[b.axis] - lo[b.axis])
                        b.axis = k;
                b.score = b.end - b.begin > 1 ? uint64_t(hi[b.axis] - lo[b.axis]) * n : 0;
                return b;
            };
            std::vector<Box> boxes = {measure({0, col.size()})};
            while (boxes.size() < most)
            {
                auto it = std::max_element(boxes.begin(), boxes.end(), [](const Box &a, const Box &b) { return a.score < b.score; });
                if (!it->score)
                    break;
                const Box b = *it;
                std::sort(col.begin() + b.begin, col.begin() + b.end, [&](const auto &x, const auto &y) { return channel(x.first, b.axis) < channel(y.first, b.axis); });
                uint64_t n = 0, half = 0;
                for (size_t i = b.begin; i < b.end; ++i)
                    n += col[i].second;
                size_t cut = b.begin;
                while (cut < b.end - 1 && half < n / 2)
                    half += col[cut++].second;
                cut = std::max(cut, b.begin + 1);
                *it = measure({b.begin, cut});
                boxes.push_back(measure({cut, b.end}));
            }
            for (const Box &b : boxes)
            {
                uint64_t sum[4] = {0, 0, 0, 0}, n = 0;
                for (size_t i = b.begin; i < b.end; ++i)
                {
                    n += col[i].second;
                    for (int k = 0; k < 4; ++k)
                        sum[k] += uint64_t(channel(col[i].first, k)) * col[i].second;
                }
                uint32_t c = 0;
                for (int k = 0; k < 4; ++k)
                    c |= uint32_t((sum[k] + n / 2) / n) << (8 * k);
                pal.push_back(c);
            }
            return pal;
        }

        struct Image8 // one IMAGE payload of the pixel data and the PSMCT32 rectangle it is sent as
        {
            size_t offset, bytes;
            uint32_t width, height; // of the swizzled 8-bit buffer
        };
        // The level images from the GIF packets before the first payload: each is a tag, 3 register writes, an image tag
        bool levelImages(const std::vector<uint8_t> &d, size_t firstPayload, uint32_t levels, std::vector<Image8> &out)
        {
            if (firstPayload < 80)
                return false;
            size_t o = firstPayload - 80;
            while (out.size() < levels && o + 80 <= d.size())
            {
                uint64_t tag, imageTag, trx = 0;
                std::memcpy(&tag, &d[o], 8);
                std::memcpy(&imageTag, &d[o + 64], 8);
                if ((tag & 0x7FFFu) != 3 || ((tag >> 58) & 3u) != 0 || ((imageTag >> 58) & 3u) != 2)
                    break;
                for (size_t r = o + 16; r < o + 64; r += 16)
                    if (d[r + 8] == 0x52) // TRXREG
                        std::memcpy(&trx, &d[r], 8);
                const uint32_t rw = uint32_t(trx & 0xFFFu), rh = uint32_t((trx >> 32) & 0xFFFu);
                const size_t bytes = size_t(imageTag & 0x7FFFu) * 16u;
                if (!rw || !rh || size_t(rw) * rh * 4u != bytes || o + 80 + bytes > d.size())
                    break; // not a swizzled 8-bit level
                out.push_back({o + 80, bytes, rw * 2, rh * 2});
                o += 80 + bytes;
            }
            return !out.empty() && out.size() == levels;
        }

        bool patchOne(std::vector<uint8_t> &d, const teximage::Ps2Texture &t, const core::rw::pc::Texture &pc, std::string &why)
        {
            if (t.depth != 8 || t.clutBytes < kColours * 4 || !(t.rasterFormat & 0x20000u))
                return why = "not an 8-bit texture of the known layout", false;
            std::vector<Image8> levels;
            if (!levelImages(d, t.pixelOffset, t.mipLevels, levels))
                return why = "not a swizzled texture of the known layout", false;
            for (size_t l = 0; l < levels.size(); ++l)
                if (levels[l].width < std::max(1u, t.width >> l) || levels[l].height < std::max(1u, t.height >> l) ||
                    levels[l].width % 16 || levels[l].height % 4)
                    return why = "a mip level of an unexpected size", false;
            if (!pc.width || !pc.height || pc.rgba.size() != size_t(pc.width) * pc.height)
                return why = "the PC texture has no pixels", false;

            teximage::Image src;
            src.width = pc.width, src.height = pc.height, src.rgba = pc.rgba;
            std::vector<teximage::Image> scaled(levels.size());
            for (size_t l = 0; l < levels.size(); ++l)
            {
                teximage::resample(src, std::max(1u, t.width >> l), std::max(1u, t.height >> l), scaled[l]);
                for (uint32_t &c : scaled[l].rgba) // alpha 0..255 -> the PS2's 0..128
                    c = ((c << 8) >> 8) | ((((c >> 24) * 128u + 127u) / 255u) << 24);
            }
            uint32_t most = kColours;
            if (t.width * t.height >= kLayerPixels)
            {
                const auto disc = d.begin() + ptrdiff_t(levels[0].offset); // the disc's own picture, still in place
                most = *std::max_element(disc, disc + ptrdiff_t(levels[0].bytes)) < kTattooColours ? kTattooColours : kLayerColours;
            }
            const std::vector<uint32_t> pal = makePalette(scaled[0].rgba, most);
            std::unordered_map<uint32_t, uint8_t> nearest;
            auto indexOf = [&](uint32_t c) {
                if (const auto it = nearest.find(c); it != nearest.end())
                    return it->second;
                size_t best = 0;
                uint32_t bd = ~0u;
                for (size_t i = 0; i < pal.size(); ++i)
                    if (const uint32_t x = colourDistance(c, pal[i]); x < bd)
                        bd = x, best = i;
                return nearest[c] = uint8_t(best);
            };
            for (size_t l = 0; l < levels.size(); ++l)
            {
                const teximage::Image &img = scaled[l];
                const Image8 &lv = levels[l];
                for (uint32_t y = 0; y < lv.height; ++y) // past the picture (small levels are padded): the edge texel
                    for (uint32_t x = 0; x < lv.width; ++x)
                        d[lv.offset + swizzle8(x, y, lv.width)] =
                            indexOf(img.rgba[size_t(std::min(y, img.height - 1)) * img.width + std::min(x, img.width - 1)]);
            }
            for (uint32_t i = 0; i < kColours; ++i)
            {
                const uint32_t slot = (i & ~0x18u) | ((i & 0x08u) << 1) | ((i & 0x10u) >> 1); // CSM1 order
                const uint32_t c = i < pal.size() ? pal[i] : 0u;
                std::memcpy(&d[t.clutOffset + slot * 4u], &c, 4);
            }
            return true;
        }
    }

    size_t swizzle8(uint32_t x, uint32_t y, uint32_t width)
    {
        const size_t block = size_t(y & ~0xFu) * width + size_t(x & ~0xFu) * 2;
        const uint32_t select = (((y + 2) >> 2) & 1) * 4;
        const uint32_t posY = (((y & ~3u) >> 1) + (y & 1)) & 7;
        const size_t column = size_t(posY) * width * 2 + ((x + select) & 7) * 4;
        return block + column + ((y >> 1) & 1) + ((x >> 2) & 2);
    }

    size_t patchPs2Txd(std::vector<uint8_t> &ps2, const std::vector<core::rw::pc::Texture> &pc, std::vector<std::string> &notes)
    {
        std::vector<teximage::Ps2Texture> list;
        if (!teximage::listPs2Txd(ps2.data(), ps2.size(), list))
        {
            notes.push_back("the disc's entry is not a console texture dictionary");
            return 0;
        }
        size_t done = 0;
        for (const teximage::Ps2Texture &t : list)
        {
            const core::rw::pc::Texture *from = nullptr;
            for (const core::rw::pc::Texture &p : pc)
                if (p.name == t.name)
                    from = &p;
            if (!from && list.size() == 1 && pc.size() == 1)
                from = &pc.front();
            std::string why = "no PC texture of this name";
            if (from && patchOne(ps2, t, *from, why))
                ++done;
            else
                notes.push_back(t.name + ": " + why);
        }
        return done;
    }

    bool listImg(const IPS2DiscImage &disc, uint64_t base, uint64_t size, std::vector<ImgEntry> &out)
    {
        uint8_t head[8];
        if (size < 8 || !disc.readBytes(base, 8, head) || std::memcmp(head, "VER2", 4) != 0)
            return false;
        uint32_t n;
        std::memcpy(&n, head + 4, 4);
        if (!n || 8ull + 32ull * n > size)
            return false;
        std::vector<uint8_t> dir(size_t(n) * 32);
        if (!disc.readBytes(base + 8, dir.size(), dir.data()))
            return false;
        for (uint32_t i = 0; i < n; ++i)
        {
            const uint8_t *r = &dir[size_t(i) * 32];
            uint32_t off;
            uint16_t sectors;
            std::memcpy(&off, r, 4);
            std::memcpy(&sectors, r + 4, 2);
            ImgEntry e;
            e.number = i;
            e.name.assign(reinterpret_cast<const char *>(r + 8), strnlen(reinterpret_cast<const char *>(r + 8), 24));
            for (char &c : e.name)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            e.offset = base + uint64_t(off) * 2048u;
            e.bytes = uint64_t(sectors) * 2048u;
            if (e.bytes && uint64_t(off) * 2048u + e.bytes <= size)
                out.push_back(std::move(e));
        }
        std::sort(out.begin(), out.end(), [](const ImgEntry &a, const ImgEntry &b) { return a.offset < b.offset; });
        return true;
    }

    namespace
    {
        constexpr uint64_t kSector = 2048;
        constexpr size_t kGrownKept = 32u << 20; // bytes of grown entries kept in memory

        // The disc byte of the ISO 9660 directory record of `path` ("MODELS/PLAYER.IMG"); 0: not found
        uint64_t isoRecord(const IPS2DiscImage &disc, const std::string &path)
        {
            std::vector<uint8_t> dir(kSector);
            if (!disc.readBytes(16 * kSector, dir.size(), dir.data()) || std::memcmp(&dir[1], "CD001", 5) != 0)
                return 0;
            uint32_t at = sa_util::le32(&dir[156 + 2]), size = sa_util::le32(&dir[156 + 10]);
            for (size_t from = 0;;)
            {
                const size_t slash = path.find('/', from);
                const std::string want = path.substr(from, slash == std::string::npos ? slash : slash - from);
                if (!size || size > (4u << 20))
                    return 0;
                dir.assign(size, 0);
                if (!disc.readBytes(at * kSector, dir.size(), dir.data()))
                    return 0;
                size_t hit = 0;
                bool found = false;
                for (size_t p = 0; p + 34 <= dir.size() && !found;)
                {
                    const size_t length = dir[p];
                    if (!length) // records do not cross sectors
                    {
                        p = (p / kSector + 1) * kSector;
                        continue;
                    }
                    if (p + length > dir.size() || p + 33 + dir[p + 32] > dir.size())
                        return 0;
                    std::string name(reinterpret_cast<const char *>(&dir[p + 33]), dir[p + 32]);
                    name = name.substr(0, name.find(';'));
                    if (name == want)
                        hit = p, found = true;
                    p += length;
                }
                if (!found)
                    return 0;
                if (slash == std::string::npos)
                    return at * kSector + hit;
                const uint8_t *r = &dir[hit];
                at = sa_util::le32(r + 2), size = sa_util::le32(r + 10);
                from = slash + 1;
            }
        }

        // the part of [lo, hi) a read of `count` bytes at `offset` takes: f(first byte, bytes)
        template <class F>
        void forOverlap(uint64_t offset, size_t count, uint64_t lo, uint64_t hi, F f)
        {
            const uint64_t a = std::max(offset, lo), b = std::min(offset + count, hi);
            if (a < b)
                f(a, size_t(b - a));
        }
    }

    OverlayDisc::OverlayDisc(IPS2DiscImage &lower, const std::string &archive, Generation generation, Patch patch, Window window)
        : m_lower(lower), m_generation(std::move(generation)), m_patch(std::move(patch)), m_window(std::move(window))
    {
        bool dir = false;
        if (lower.findFile(archive, m_lsn, m_size, dir) && !dir)
            listImg(lower, uint64_t(m_lsn) * kSector, m_size, m_entries);
        const uint32_t own = uint32_t((m_size + kSector - 1) / kSector);
        if (m_window.at && !m_entries.empty() && own < Window::kSectors)
        {
            uint32_t count = 0;
            for (const ImgEntry &e : m_entries)
                count = std::max(count, e.number + 1);
            m_slot = std::min<uint32_t>((Window::kSectors - own) / count, 4095u); // the game keeps 12 bits of sectors
            m_record = isoRecord(lower, archive);
        }
        if (!m_record || !m_slot)
            m_window.at = 0;
    }

    uint32_t OverlayDisc::totalSectors() const
    {
        return moved() ? std::max(m_lower.totalSectors(), m_window.at + Window::kSectors) : m_lower.totalSectors();
    }

    bool OverlayDisc::findFile(std::string_view path, uint32_t &lsn, uint32_t &size, bool &dir) const
    {
        const bool found = m_lower.findFile(path, lsn, size, dir);
        if (found && moved() && !dir && lsn == m_lsn)
            lsn = m_window.at;
        return found;
    }

    bool OverlayDisc::listDirectory(std::string_view path, std::vector<DirEntry> &out) const
    {
        const bool found = m_lower.listDirectory(path, out);
        if (found && moved())
            for (DirEntry &e : out)
                if (!e.isDirectory && e.lsn == m_lsn)
                    e.lsn = m_window.at;
        return found;
    }

    void OverlayDisc::renew() const
    {
        if (const uint64_t gen = m_generation(); gen != m_gen)
        {
            m_gen = gen;
            m_cache.clear();
            m_grownBytes = 0;
            m_names = moved() && m_window.names ? m_window.names() : std::unordered_set<std::string>{};
        }
    }

    const OverlayDisc::Made &OverlayDisc::made(size_t index) const
    {
        const auto have = m_cache.find(index);
        if (have != m_cache.end() && (have->second.bytes || !have->second.grown))
            return have->second;
        const ImgEntry &e = m_entries[index];
        Made m;
        std::vector<uint8_t> bytes(size_t(e.bytes));
        if (m_lower.readBytes(e.offset, bytes.size(), bytes.data()) && m_patch(e.name, bytes))
        {
            if (bytes.size() < e.bytes && m_names.count(e.name))
                bytes.resize(size_t(e.bytes), 0);
            const uint32_t sectors = uint32_t((bytes.size() + kSector - 1) / kSector);
            if (bytes.size() == e.bytes || (m_names.count(e.name) && sectors <= m_slot))
            {
                if (bytes.size() > e.bytes)
                {
                    m.grown = sectors;
                    if (m_grownBytes + bytes.size() > kGrownKept) // a pack with every piece: made again when it is read
                    {
                        for (auto &[i, old] : m_cache)
                            if (old.grown)
                                old.bytes = nullptr;
                        m_grownBytes = 0;
                    }
                    m_grownBytes += bytes.size();
                }
                m.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
            }
        }
        return m_cache[index] = std::move(m);
    }

    void OverlayDisc::patchPlaces(uint64_t offset, size_t count, uint8_t *dst) const
    {
        const uint64_t end = offset + count;
        if (m_entries.empty() || end <= m_entries.front().offset || offset >= m_entries.back().offset + m_entries.back().bytes)
            return;
        auto it = std::upper_bound(m_entries.begin(), m_entries.end(), offset, [](uint64_t o, const ImgEntry &e) { return o < e.offset; });
        if (it != m_entries.begin())
            --it;
        std::lock_guard<std::mutex> lock(m_mutex);
        renew();
        for (; it != m_entries.end() && it->offset < end; ++it)
            forOverlap(offset, count, it->offset, it->offset + it->bytes, [&](uint64_t at, size_t n) {
                if (const Made &m = made(size_t(it - m_entries.begin())); m.bytes && !m.grown)
                    std::memcpy(dst + (at - offset), m.bytes->data() + (at - it->offset), n);
            });
    }

    void OverlayDisc::readWindow(uint64_t rel, size_t count, uint8_t *dst) const
    {
        const uint64_t base = m_lsn * kSector, slots = (m_size + kSector - 1) / kSector * kSector, slot = m_slot * kSector;
        forOverlap(rel, count, 0, m_size, [&](uint64_t at, size_t n) {
            m_lower.readBytes(base + at, n, dst + (at - rel));
            patchPlaces(base + at, n, dst + (at - rel));
        });
        std::lock_guard<std::mutex> lock(m_mutex);
        renew();
        for (size_t i = 0; i < m_entries.size(); ++i)
        {
            const ImgEntry &e = m_entries[i];
            const uint64_t row = 8 + 32ull * e.number, place = slots + e.number * slot;
            const bool grows = m_names.count(e.name) != 0;
            if (grows)
                forOverlap(rel, count, row, row + 6, [&](uint64_t, size_t) {
                    if (const uint32_t sectors = made(i).grown)
                    {
                        const uint32_t from = uint32_t(place / kSector);
                        const uint8_t word[6] = {uint8_t(from), uint8_t(from >> 8), uint8_t(from >> 16), uint8_t(from >> 24), uint8_t(sectors), uint8_t(sectors >> 8)};
                        forOverlap(rel, count, row, row + 6, [&](uint64_t at, size_t n) { std::memcpy(dst + (at - rel), word + (at - row), n); });
                    }
                });
            // the grown entry; when its mod was switched off after the game read the directory, the disc's own
            forOverlap(rel, count, place, place + slot, [&](uint64_t at, size_t n) {
                const Made none, &m = grows ? made(i) : none;
                if (m.bytes)
                    forOverlap(at, n, place, place + m.bytes->size(), [&](uint64_t a, size_t k) { std::memcpy(dst + (a - rel), m.bytes->data() + (a - place), k); });
                else
                    forOverlap(at, n, place, place + e.bytes, [&](uint64_t a, size_t k) { m_lower.readBytes(e.offset + (a - place), k, dst + (a - rel)); });
            });
        }
    }

    bool OverlayDisc::readBytes(uint64_t offset, size_t count, void *dst) const
    {
        auto *out = static_cast<uint8_t *>(dst);
        if (moved() && offset >= m_window.at * kSector && offset + count <= (m_window.at + uint64_t(Window::kSectors)) * kSector)
        {
            std::memset(out, 0, count);
            readWindow(offset - m_window.at * kSector, count, out);
            return true;
        }
        if (!m_lower.readBytes(offset, count, dst))
            return false;
        patchPlaces(offset, count, out);
        if (moved()) // the ISO directory, which the game reads itself: the archive is at its new place (little, then big endian)
        {
            const uint32_t at = m_window.at;
            const uint8_t word[8] = {uint8_t(at), uint8_t(at >> 8), uint8_t(at >> 16), uint8_t(at >> 24), uint8_t(at >> 24), uint8_t(at >> 16), uint8_t(at >> 8), uint8_t(at)};
            forOverlap(offset, count, m_record + 2, m_record + 10, [&](uint64_t a, size_t n) { std::memcpy(out + (a - offset), word + (a - m_record - 2), n); });
        }
        return true;
    }
}
