// [sa] See bundle.h.
#include "debug/bundle.h"
#include "util/bytes.h" // putLe16 / putLe32
#include "util/file_io.h" // readFile
#include "util/u8path.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

namespace
{
    using sa_util::pathOf; // UTF-8 text as a path (util/u8path.h)
}

namespace sa_debug
{
    namespace
    {
        using sa_util::putLe16, sa_util::putLe32; // little endian into the header text (util/bytes.h)

        struct Central
        {
            std::string name;
            uint32_t crc, packed, size, offset;
            uint16_t method;
        };


        std::string lowerExt(const fs::path &p)
        {
            std::string e = p.extension().string();
            for (char &c : e)
                c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
            return e;
        }
    }

    std::string megabytesText(size_t bytes)
    {
        char b[32];
        std::snprintf(b, sizeof(b), "%.1f MB", static_cast<double>(bytes) / 1048576.0);
        return b;
    }

    bool writeZip(const std::string &path, const std::vector<Entry> &entries, DeflateFn deflate, std::string &error)
    {
        const std::string part = path + ".part";
        std::FILE *f = std::fopen(part.c_str(), "wb");
        if (!f)
        {
            error = "cannot write " + part;
            return false;
        }
        const std::time_t now = std::time(nullptr);
        std::tm tmv{};
#if defined(_WIN32)
        localtime_s(&tmv, &now);
#else
        localtime_r(&now, &tmv);
#endif
        const uint32_t dosTime = static_cast<uint32_t>((tmv.tm_hour << 11) | (tmv.tm_min << 5) | (tmv.tm_sec / 2));
        const uint32_t dosDate = static_cast<uint32_t>((std::max(0, tmv.tm_year - 80) << 9) | ((tmv.tm_mon + 1) << 5) | tmv.tm_mday);
        std::vector<Central> central;
        uint64_t offset = 0;
        bool ok = true;
        auto write = [&](const void *d, size_t n) {
            if (n && std::fwrite(d, 1, n, f) != n)
                ok = false;
            offset += n;
        };
        for (const Entry &e : entries)
        {
            std::vector<uint8_t> packed;
            uint16_t method = 0;
            if (!e.store && deflate && e.data.size() > 64 && deflate(e.data.data(), e.data.size(), packed) && packed.size() < e.data.size())
                method = 8;
            const std::vector<uint8_t> &body = method == 8 ? packed : e.data;
            Central c{e.name, crc32(e.data.data(), e.data.size()), static_cast<uint32_t>(body.size()), static_cast<uint32_t>(e.data.size()),
                      static_cast<uint32_t>(offset), method};
            std::string h;
            putLe32(h, 0x04034b50u);
            putLe16(h, 20);       // version needed
            putLe16(h, 0x0800);   // flags: names are UTF-8
            putLe16(h, method);
            putLe16(h, dosTime);
            putLe16(h, dosDate);
            putLe32(h, c.crc);
            putLe32(h, c.packed);
            putLe32(h, c.size);
            putLe16(h, static_cast<uint32_t>(e.name.size()));
            putLe16(h, 0);
            h += e.name;
            write(h.data(), h.size());
            write(body.data(), body.size());
            central.push_back(c);
        }
        const uint64_t dirStart = offset;
        for (const Central &c : central)
        {
            std::string h;
            putLe32(h, 0x02014b50u);
            putLe16(h, 20);
            putLe16(h, 20);
            putLe16(h, 0x0800);
            putLe16(h, c.method);
            putLe16(h, dosTime);
            putLe16(h, dosDate);
            putLe32(h, c.crc);
            putLe32(h, c.packed);
            putLe32(h, c.size);
            putLe16(h, static_cast<uint32_t>(c.name.size()));
            putLe16(h, 0);
            putLe16(h, 0);
            putLe16(h, 0);
            putLe16(h, 0);
            putLe32(h, 0);
            putLe32(h, c.offset);
            h += c.name;
            write(h.data(), h.size());
        }
        std::string end;
        putLe32(end, 0x06054b50u);
        putLe16(end, 0);
        putLe16(end, 0);
        putLe16(end, static_cast<uint32_t>(central.size()));
        putLe16(end, static_cast<uint32_t>(central.size()));
        putLe32(end, static_cast<uint32_t>(offset - dirStart));
        putLe32(end, static_cast<uint32_t>(dirStart));
        putLe16(end, 0);
        write(end.data(), end.size());
        if (std::fclose(f) != 0)
            ok = false;
        if (!ok)
        {
            error = "writing " + part + " failed (disk full?)";
            std::remove(part.c_str());
            return false;
        }
        std::error_code ec;
        fs::rename(pathOf(part), pathOf(path), ec);
        if (ec)
        {
            error = "cannot rename " + part + ": " + ec.message();
            std::remove(part.c_str());
            return false;
        }
        return true;
    }

    std::vector<Item> itemsFromFolder(const std::string &dir, const std::string &prefix)
    {
        std::vector<Item> items;
        std::error_code ec;
        std::vector<fs::path> files;
        for (fs::directory_iterator it(pathOf(dir), ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec))
                files.push_back(it->path());
        std::sort(files.begin(), files.end());
        for (const fs::path &p : files)
        {
            const std::string ext = lowerExt(p);
            Item::Kind kind;
            if (ext == ".png")
                kind = Item::Binary;
            else if (ext == ".ini")
                kind = Item::Ini;
            else if (ext == ".txt" || ext == ".log" || ext == ".json" || ext == ".csv" || ext == ".md")
                kind = Item::Text;
            else
                continue;
            const auto name = p.filename().u8string();
            items.push_back({prefix + std::string(name.begin(), name.end()), [&] {
                                 const auto s = p.u8string();
                                 return std::string(s.begin(), s.end());
                             }(),
                             kind});
        }
        return items;
    }

    Result makeBundle(const std::string &zipPath, const std::vector<Item> &items, const Options &opt)
    {
        Result r;
        std::vector<Entry> entries;
        size_t total = 0;
        for (const Item &it : items)
        {
            if (!allowedName(it.name))
            {
                r.notes.push_back(it.name + " left out: never in a bundle (disc, programs, saves, caches)");
                continue;
            }
            std::string raw;
            if (!sa_util::readFile(pathOf(it.path), raw)) // the whole file; false when it can't be opened (util/file_io.h)
            {
                r.notes.push_back(it.name + " could not be read");
                continue;
            }
            Entry e;
            e.name = it.name;
            if (it.kind == Item::Binary)
            {
                e.data.assign(raw.begin(), raw.end());
                e.store = true;
            }
            else
            {
                if (it.kind == Item::Text && raw.size() > opt.textTail)
                {
                    r.notes.push_back(it.name + ": the first " + megabytesText(raw.size() - opt.textTail) + " cut");
                    raw = "[... " + std::to_string(raw.size() - opt.textTail) + " bytes cut ...]\n" + raw.substr(raw.size() - opt.textTail);
                }
                const std::string text = it.kind == Item::Ini ? scrubIni(raw, opt.rules) : scrub(raw, opt.rules);
                e.data.assign(text.begin(), text.end());
            }
            total += e.data.size();
            entries.push_back(std::move(e));
        }
        // too big: the pictures go first (the last ones first), then the biggest text is cut from the front
        while (total > opt.maxBytes)
        {
            auto pic = std::find_if(entries.rbegin(), entries.rend(), [](const Entry &e) { return e.store; });
            if (pic == entries.rend())
                break;
            total -= pic->data.size();
            r.notes.push_back(pic->name + " left out: the bundle would be over " + megabytesText(opt.maxBytes));
            entries.erase(std::next(pic).base());
        }
        while (total > opt.maxBytes && !entries.empty())
        {
            auto big = std::max_element(entries.begin(), entries.end(),
                                        [](const Entry &a, const Entry &b) { return a.data.size() < b.data.size(); });
            const size_t keep = big->data.size() > total - opt.maxBytes + 4096 ? big->data.size() - (total - opt.maxBytes) - 4096 : 0;
            const std::string head = "[... cut to fit the bundle ...]\n";
            std::vector<uint8_t> cut(head.begin(), head.end());
            cut.insert(cut.end(), big->data.end() - static_cast<std::ptrdiff_t>(keep), big->data.end());
            total = total - big->data.size() + cut.size();
            r.notes.push_back(big->name + " cut to fit " + megabytesText(opt.maxBytes));
            big->data = std::move(cut);
            if (keep == 0)
                break;
        }
        std::string manifest = opt.title + " (nothing was uploaded; you send it yourself)\n" + (opt.intro.empty() ? "" : opt.intro + "\n") + "\nIN IT:\n";
        for (const Entry &e : entries)
            manifest += "  " + std::to_string(e.data.size()) + "  " + e.name + "\n";
        manifest += "\nNOT IN IT: your disc image or anything from it, the recompiled code, mod files, your memory card (saves), the\n"
                    "cache. Every text is scrubbed: your home folder becomes ~, your user name <user>, the disc image's path\n"
                    "<disc image>; file locations on a phone, document links and e-mail addresses are replaced too.\n";
        for (const std::string &n : r.notes)
            manifest += "\n" + n;
        Entry m;
        m.name = "MANIFEST.txt";
        m.data.assign(manifest.begin(), manifest.end());
        entries.insert(entries.begin(), std::move(m));
        for (const Entry &e : entries)
            r.files.emplace_back(e.name, e.data.size());
        r.ok = writeZip(zipPath, entries, opt.deflate, r.error);
        if (r.ok)
        {
            std::error_code ec;
            r.zipBytes = static_cast<size_t>(fs::file_size(pathOf(zipPath), ec));
        }
        return r;
    }
}
