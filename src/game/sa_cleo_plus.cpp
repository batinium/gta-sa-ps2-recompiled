// [sa] CLEO+ and plug-in commands (see sa_cleo_plus.h). Behaviour follows the public command lists named in docs/CLEO.md.
#include "game/sa_cleo_plus.h"

#include "core/mods/mod_limits.h" // the disk's reserve
#include "game/sa_addr.h"
#include "game/sa_modsettings.h"
#include "util/env.h"
#include "util/str.h"
#include "util/file_io.h"
#include "util/u8path.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

namespace gtasa::cleo::plus
{
    namespace
    {
        namespace fs = std::filesystem;
        constexpr size_t kMaxLists = 64, kMaxEntries = 16384;
        constexpr uint32_t kMaxCases = 75;

        uint32_t labelOffset(uint32_t raw) { const int32_t v = static_cast<int32_t>(raw); return static_cast<uint32_t>(v < 0 ? -v : v); }

        bool readText(const fs::path &p, std::string &out)
        {
            std::error_code ec;
            const auto size = fs::file_size(p, ec);
            if (ec || size > kMaxFileBytes)
                return false;
            std::ifstream in(p, std::ios::binary);
            std::ostringstream ss;
            ss << in.rdbuf();
            out = ss.str();
            return true;
        }

        // the text operand of a path / section / key
        bool three(Env &e, size_t first, std::string &path, std::string &sec, std::string &key)
        {
            return e.text(first, path) && e.text(first + 1, sec) && e.text(first + 2, key);
        }

        // SCAN_STRING: sscanf with every field read into a buffer of our own, 255 characters at most. The variables are operands 3 and up. A number
        // goes into a number variable, %s %[ and %c with a width are text (Env cuts it to the variable). %n and %p are refused
        bool scanString(Env &e, const std::string &in, const std::string &f, uint32_t &got, size_t *usedAll = nullptr)
        {
            const char *p = in.c_str();
            struct Used // [sa] 0ADA: how far the text was read, whichever way the scan ends
            {
                const char *&p;
                const char *from;
                size_t *to;
                ~Used() { if (to) *to = static_cast<size_t>(p - from); }
            } used{p, in.c_str(), usedAll};
            const auto space = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
            size_t to = 3;
            got = 0;
            for (size_t i = 0; i < f.size();)
            {
                if (space(f[i]))
                {
                    while (space(*p))
                        ++p;
                    ++i;
                    continue;
                }
                if (f[i] != '%' || (i + 1 < f.size() && f[i + 1] == '%'))
                {
                    if (f[i] == '%')
                    {
                        ++i;
                        while (space(*p))
                            ++p;
                    }
                    if (*p != f[i])
                        return true; // the text is another one from here on
                    ++p, ++i;
                    continue;
                }
                ++i;
                const bool skip = i < f.size() && f[i] == '*';
                i += skip;
                int width = 0;
                const bool hasWidth = i < f.size() && std::isdigit(static_cast<unsigned char>(f[i]));
                for (; i < f.size() && std::isdigit(static_cast<unsigned char>(f[i])); ++i)
                    width = std::min(255, width * 10 + (f[i] - '0'));
                while (i < f.size() && std::strchr("hlLqjzt", f[i]))
                    ++i;
                if (i >= f.size())
                    return e.err = "the format ends inside a % field", false;
                std::string conv(1, f[i]);
                const bool real = std::strchr("aAeEfFgG", f[i]), text = f[i] == 's' || f[i] == '[' || (f[i] == 'c' && width > 1), whole = std::strchr("dioxXu", f[i]);
                if (f[i] == '[')
                {
                    size_t end = i + 1;
                    end += end < f.size() && f[end] == '^';
                    end = f.find(']', end + 1); // one that comes first is a letter of the set
                    if (end == std::string::npos)
                        return e.err = "the format has a %[ without its ]", false;
                    conv = f.substr(i, end - i + 1);
                    i = end;
                }
                else if (!real && !text && !whole && f[i] != 'c')
                    return e.err = std::string("%") + f[i] + " is not supported", false;
                ++i;
                if (!skip && to >= e.count())
                    return e.err = "fewer variables than % fields", false;
                if (hasWidth && !width)
                    return e.err = "a % field of width 0", false;
                const std::string spec = "%" + std::to_string(width ? width : f[i - 1] == 'c' ? 1 : 255) + (real || !whole ? "" : "ll") + conv + "%n";
                int used = 0;
                char buf[256] = {};
                long long number = 0;
                float value = 0.0f;
                if ((real ? std::sscanf(p, spec.c_str(), &value, &used) : whole ? std::sscanf(p, spec.c_str(), &number, &used) : std::sscanf(p, spec.c_str(), buf, &used)) < 1 || used <= 0)
                    return true;
                p += used;
                if (skip)
                    continue;
                if (!(text ? e.storeText(to, buf) : e.store(to, real ? fBits(value) : whole ? static_cast<uint32_t>(number) : static_cast<uint8_t>(buf[0]))))
                    return false;
                ++to, ++got;
            }
            return true;
        }

        // COPY_FILE from to: the condition says whether it was copied (an existing file is replaced)
        bool copyFile(Env &e)
        {
            std::string from, to;
            fs::path a, b;
            if (!e.text(0, from) || !e.text(1, to))
                return false;
            std::error_code ec;
            bool ok = e.resolve(from, false, a) && e.resolve(to, true, b) && fs::is_regular_file(a, ec) &&
                      core::modinstall::spaceProblem(fs::file_size(a, ec), b).empty() && !ec;
            if (ok && fs::exists(b, ec) && fs::equivalent(a, b, ec))
                ok = true; // a file onto itself: nothing to do
            else if (ok)
                ok = fs::copy_file(a, b, fs::copy_options::overwrite_existing, ec) && !ec;
            e.cond(ok);
            return true;
        }

        // ---- [sa] CLEO 4's text files, file search, folders (docs/CLEO.md "Files") ----
        constexpr size_t kMaxLine = 65536, kScanAhead = 65536, kMaxSearches = 16, kMaxNames = 4096;
        constexpr uintmax_t kMaxCopyDir = 64u << 20;
        bool scriptFileWrite(Env &e, Env::File &f, const std::string &t)
        {
            f.io->clear();
            if (fileFull(f.dir, f.io->tellp(), t.size()))
                return e.err = "no room for the file", false;
            f.io->write(t.data(), static_cast<std::streamsize>(t.size()));
            f.io->flush();
            return true;
        }
        // fgets: up to size - 1 characters, up to and with the line end; false: nothing was read (the end of the file)
        bool readLine(Env::File &f, uint32_t size, std::string &line)
        {
            line.clear();
            const size_t room = size ? std::min<size_t>(size - 1, kMaxLine) : 0;
            if (!size)
                return false;
            f.io->clear();
            while (line.size() < room)
            {
                const int c = f.io->get();
                if (c == std::char_traits<char>::eof())
                {
                    *f.eof = true;
                    f.io->clear();
                    break;
                }
                if (c == '\r' && f.text && f.io->peek() == '\n')
                    continue;
                line += static_cast<char>(c);
                if (c == '\n')
                    break;
            }
            f.io->clear();
            return !line.empty() || room == 0;
        }
        // the folder and the mask of a search ("cleo\\saves\\*.txt"); false: the folder is not there or not inside the mod
        bool findFiles(Env &e, const std::string &mask, std::vector<std::string> &names)
        {
            std::string m = sa_util::eightBitToUtf8(mask);
            std::replace(m.begin(), m.end(), '\\', '/');
            const size_t cut = m.rfind('/');
            const std::string folder = cut == std::string::npos ? "" : m.substr(0, cut), pattern = cut == std::string::npos ? m : m.substr(cut + 1);
            fs::path dir;
            std::error_code ec;
            if (pattern.empty() || !e.resolveDir(folder, dir) || !fs::is_directory(dir, ec))
                return false;
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end && names.size() < kMaxNames; it.increment(ec))
            {
                const std::string n = sa_util::u8(it->path().filename());
                if (n != "." && n != ".." && sa_util::wildcard(pattern == "*.*" ? "*" : pattern, n))
                    names.push_back(n);
            }
            std::sort(names.begin(), names.end());
            return !names.empty();
        }
        // a folder below the mod folder for a move or a copy: the folder itself is never moved, never into itself
        bool withinFolder(const fs::path &inner, const fs::path &outer)
        {
            std::error_code ec;
            const std::string i = sa_util::u8Generic(fs::weakly_canonical(inner, ec)), o = sa_util::u8Generic(fs::weakly_canonical(outer, ec));
            return i == o || (i.size() > o.size() && i.compare(0, o.size(), o) == 0 && i[o.size()] == '/');
        }
        bool moveOrCopy(Env &e, uint16_t id)
        {
            std::string from, to;
            if (!e.text(0, from) || !e.text(1, to))
                return false;
            fs::path a, b, root;
            std::error_code ec;
            bool ok = e.resolve(to, true, b) && e.resolveDir("", root);
            if (ok && id == 0x0B02) // a file of the script's own mod, never over another one
                ok = e.resolve(from, true, a) && fs::is_regular_file(a, ec) && !fs::exists(b, ec) && fs::is_directory(b.parent_path(), ec) &&
                     (fs::rename(a, b, ec), !ec);
            else if (ok)
            {
                ok = e.resolveDir(from, a) && fs::is_directory(a, ec) && !withinFolder(root, a) && !withinFolder(b, a);
                if (ok && id == 0x0B03)
                    ok = !fs::exists(b, ec) && fs::is_directory(b.parent_path(), ec) && (fs::rename(a, b, ec), !ec);
                else if (ok)
                {
                    const uint64_t bytes = sa_util::treeBytes(a);
                    ok = bytes <= kMaxCopyDir && core::modinstall::spaceProblem(bytes, b.parent_path()).empty() && (fs::create_directories(b, ec), fs::is_directory(b, ec));
                    if (ok)
                        fs::copy(a, b, fs::copy_options::recursive | fs::copy_options::overwrite_existing | fs::copy_options::skip_symlinks, ec), ok = !ec;
                }
            }
            e.cond(ok);
            return true;
        }
        // 0AED: a format with at most one field, of a float (%f %.2f %e %g %a, flags and width); anything else is refused
        bool floatFormat(const std::string &f, std::string &err)
        {
            if (f.size() > 255)
                return err = "the format is longer than 255 characters", false;
            int fields = 0;
            for (size_t i = 0; i < f.size(); ++i)
            {
                if (f[i] != '%')
                    continue;
                if (++i < f.size() && f[i] == '%')
                    continue;
                while (i < f.size() && std::strchr("-+ #0", f[i]))
                    ++i;
                while (i < f.size() && (std::isdigit(static_cast<unsigned char>(f[i])) || f[i] == '.'))
                    ++i;
                if (i >= f.size() || !std::strchr("fFeEgGaA", f[i]) || ++fields > 1)
                    return err = "the format may have one float field only (%f, %.2f, %e, %g)", false;
            }
            return true;
        }

        bool entityDistance(Env &e, const float a[3], const float b[3], float r)
        {
            const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
            (void)e;
            return dx * dx + dy * dy + dz * dz <= r * r;
        }
    } // namespace

    bool fileFull(const fs::path &dir, std::streamoff pos, size_t n)
    {
        const uint64_t at = pos > 0 ? static_cast<uint64_t>(pos) : 0, end = at + n;
        return end > kMaxFileBytes || (at >> 16 != end >> 16 && core::modinstall::diskRunsOut(end, dir));
    }

    bool moreCommandsOff(uint16_t id)
    {
        static const bool on = sa_env::defaultOn("SA_CLEO_MORE_OPS");
        if (on)
            return false;
        switch (id)
        {
        case 0x0ABD: case 0x0ABF: case 0x0AD5: case 0x0AD6: case 0x0AD7: case 0x0AD8: case 0x0AD9: case 0x0ADA: case 0x0AE6: case 0x0AE7:
        case 0x0AE8: case 0x0AED: case 0x0B02: case 0x0B03: case 0x0B05: case 0x0B1E:
            return true;
        default:
            return false;
        }
    }

    Res run(Env &e, State &st, uint16_t id)
    {
        uint32_t x = 0, y = 0, z = 0;
        auto fail = [&](const std::string &m) { e.err = m; return Res::Fail; };
        if (moreCommandsOff(id))
            return fail("not supported (SA_CLEO_MORE_OPS=0)");
        auto getList = [&](size_t i, List *&l) {
            uint32_t h = 0;
            if (!e.num(i, h))
                return false;
            if (h == 0 || h > st.lists->slots.size() || !st.lists->slots[h - 1].owner)
                return e.err = "list handle " + std::to_string(static_cast<int32_t>(h)) + " is not a list", false;
            l = &st.lists->slots[h - 1].list;
            return true;
        };
        switch (id)
        {
        case 0x0872: // only meaningful behind a 0871, which reads it
            return Res::Ok;
        case 0x0871:
        {
            uint32_t value = 0, count = 0, hasDef = 0;
            if (!e.num(0, value) || !e.num(1, count) || !e.num(2, hasDef))
                return Res::Fail;
            if (count > kMaxCases)
                return fail("switch with " + std::to_string(count) + " cases (at most 75)");
            const uint32_t defLabel = e.label(3);
            std::vector<std::pair<uint32_t, uint32_t>> cases; // (case value, target)
            for (uint32_t k = 0; k < std::min<uint32_t>(7, count); ++k)
            {
                uint32_t v = 0;
                if (!e.num(4 + 2 * k, v))
                    return Res::Fail;
                cases.push_back({v, e.label(5 + 2 * k)});
            }
            uint32_t pos = e.next();
            for (int guard = 0; cases.size() < count && guard < 9; ++guard)
            {
                std::vector<uint32_t> vals;
                uint32_t len = 0;
                if (!e.operandsAt(pos, 0x0872, vals, len) || vals.size() < 18)
                    return fail("a switch table of " + std::to_string(count) + " cases is not followed by its SWITCH_CONTINUED lines");
                for (int k = 0; k < 9 && cases.size() < count; ++k)
                    cases.push_back({vals[2 * k], labelOffset(vals[2 * k + 1])});
                pos += len;
            }
            if (cases.size() < count)
                return fail("switch table is incomplete");
            for (const auto &c : cases)
                if (c.first == value)
                    return e.jump(c.second) ? Res::Jumped : Res::Fail;
            return e.jump(hasDef ? defLabel : pos) ? Res::Jumped : Res::Fail;
        }
        case 0x0AD4: // SCAN_STRING text format -> how many, values ...; the test: every variable got one
        {
            std::string in, format;
            if (!e.text(0, in) || !e.text(1, format) || !scanString(e, in, format.c_str(), x) || !e.store(2, x))
                return Res::Fail;
            e.cond(e.count() > 3 && x == e.count() - 3);
            return Res::Ok;
        }
        case 0x0AF0: case 0x0AF2: case 0x0AF4: // read
        {
            std::string path, sec, key, text, value;
            if (!three(e, 0, path, sec, key))
                return Res::Fail;
            fs::path p;
            const bool have = e.resolve(path, false, p) && readText(p, text) && modsettings::iniRead(text, sec + ":" + key, value);
            if (!have)
            {
                if (id == 0x0AF4 ? !e.storeText(3, "") : !e.store(3, 0))
                    return Res::Fail;
                e.cond(false);
                return Res::Ok;
            }
            bool ok = true;
            if (id == 0x0AF0)
                ok = e.store(3, static_cast<uint32_t>(static_cast<int32_t>(std::strtol(value.c_str(), nullptr, 0))));
            else if (id == 0x0AF2)
                ok = e.store(3, fBits(std::strtof(value.c_str(), nullptr)));
            else
                ok = e.storeText(3, value);
            if (!ok)
                return Res::Fail;
            e.cond(true);
            return Res::Ok;
        }
        case 0x0AF1: case 0x0AF3: case 0x0AF5: // write
        {
            std::string path, sec, key, value, text;
            if (!three(e, 1, path, sec, key))
                return Res::Fail;
            if (id == 0x0AF5)
            {
                if (!e.text(0, value))
                    return Res::Fail;
            }
            else
            {
                if (!e.num(0, x))
                    return Res::Fail;
                char b[48];
                if (id == 0x0AF1)
                    std::snprintf(b, sizeof b, "%d", static_cast<int32_t>(x));
                else
                    std::snprintf(b, sizeof b, "%g", static_cast<double>(bitsF(x)));
                value = b;
            }
            fs::path p;
            if (!e.resolve(path, true, p))
            {
                e.cond(false);
                return Res::Ok;
            }
            std::error_code ec;
            if (fs::exists(p, ec) && !readText(p, text))
            {
                e.cond(false);
                return Res::Ok;
            }
            const std::string out = modsettings::iniWith(text, sec + ":" + key, value);
            if (out.size() > kMaxFileBytes || core::modinstall::diskRunsOut(out.size(), p))
                return fail("the ini file does not fit on the disk");
            std::ofstream f(p, std::ios::binary | std::ios::trunc);
            f.write(out.data(), static_cast<std::streamsize>(out.size()));
            e.cond(static_cast<bool>(f));
            return Res::Ok;
        }
        case 0x0AD5: case 0x0AD6: case 0x0AD7: case 0x0AD8: case 0x0AD9: case 0x0ADA: // [sa] CLEO 4's text files
        {
            Env::File f;
            if (!e.num(0, x))
                return Res::Fail;
            if (!e.file(x, f) || !f.io || !f.eof)
            {
                if (id != 0x0AD6)
                    return Res::Fail;
                e.cond(true); // a handle that is not open: "an error happened"
                return Res::Ok;
            }
            std::iostream &io = *f.io;
            if (id == 0x0AD5) // offset from 0 the start, 1 the place now, 2 the end; a place before the start is refused
            {
                if (!e.num(1, y) || !e.num(2, z))
                    return Res::Fail;
                const std::ios::seekdir from = z == 1 ? std::ios::cur : z == 2 ? std::ios::end : std::ios::beg;
                io.clear();
                io.seekg(static_cast<std::streamoff>(static_cast<int32_t>(y)), from);
                const bool ok = !io.fail();
                if (ok)
                    *f.eof = false;
                io.clear();
                e.cond(ok && z <= 2);
                return Res::Ok;
            }
            if (id == 0x0AD6)
            {
                e.cond(*f.eof || io.bad());
                return Res::Ok;
            }
            if (id == 0x0AD7)
            {
                std::string line;
                if (!e.num(2, y))
                    return Res::Fail;
                const bool got = readLine(f, y, line);
                if (got && !e.storeText(1, line))
                    return Res::Fail;
                e.cond(got);
                return Res::Ok;
            }
            if (id == 0x0ADA) // fscanf: the scan reads from the file's place on and leaves the place after what it used
            {
                std::string format, rest(kScanAhead, '\0');
                if (!e.text(1, format))
                    return Res::Fail;
                io.clear();
                const std::streamoff at = io.tellg();
                io.read(rest.data(), static_cast<std::streamsize>(rest.size()));
                rest.resize(static_cast<size_t>(io.gcount()));
                io.clear();
                size_t used = 0;
                if (rest.empty())
                    x = ~0u, *f.eof = true; // C's EOF (-1): nothing left before the first field
                else if (!scanString(e, rest, format, x, &used))
                    return Res::Fail;
                if (!rest.empty() && used >= rest.size())
                    *f.eof = true;
                io.seekg(at + static_cast<std::streamoff>(used));
                io.clear();
                if (!e.store(2, x))
                    return Res::Fail;
                e.cond(e.count() > 3 && x == e.count() - 3);
                return Res::Ok;
            }
            std::string t, out;
            if (!e.text(1, t) || (id == 0x0AD9 && !e.format(t, 2, out)) || !scriptFileWrite(e, f, id == 0x0AD9 ? out : t))
                return Res::Fail;
            if (id == 0x0AD8)
                e.cond(!io.fail());
            return Res::Ok;
        }
        case 0x0AE6: // [sa] FIND_FIRST_FILE mask -> handle, name: inside the script's own mod
        {
            std::string mask;
            State::Search found;
            if (!e.text(0, mask))
                return Res::Fail;
            if (st.searches.size() >= kMaxSearches)
                return fail("more than 16 file searches open (0AE8 closes one)");
            const bool any = findFiles(e, mask, found.names);
            uint32_t h = 0;
            if (any)
            {
                h = st.nextSearch++;
                found.next = 1;
                st.searches[h] = found;
            }
            if (!e.store(1, h) || (any && !e.storeText(2, found.names[0])))
                return Res::Fail;
            e.cond(any);
            return Res::Ok;
        }
        case 0x0AE7: case 0x0AE8:
        {
            if (!e.num(0, x))
                return Res::Fail;
            const auto it = st.searches.find(x);
            if (id == 0x0AE8)
            {
                if (it != st.searches.end())
                    st.searches.erase(it);
                return Res::Ok;
            }
            const bool more = it != st.searches.end() && it->second.next < it->second.names.size();
            if (more && !e.storeText(1, it->second.names[it->second.next++]))
                return Res::Fail;
            e.cond(more);
            return Res::Ok;
        }
        case 0x0AED: // [sa] STRING_FLOAT_FORMAT number format -> text
        {
            std::string f;
            if (!e.num(0, x) || !e.text(1, f))
                return Res::Fail;
            if (!floatFormat(f, e.err))
                return Res::Fail;
            char b[512];
            std::snprintf(b, sizeof b, f.c_str(), static_cast<double>(bitsF(x)));
            return e.storeText(2, b) ? Res::Ok : Res::Fail;
        }
        case 0x0B02: case 0x0B03: case 0x0B05: // [sa] move a file, move / copy a folder: inside the script's own mod
            if (static const bool on = sa_env::defaultOn("SA_CLEO_FOLDERS"); !on)
                return fail("not supported (SA_CLEO_FOLDERS=0)");
            return moveOrCopy(e, id) ? Res::Ok : Res::Fail;
        case 0x0AE4: case 0x0AE5: // [sa] folders and copies inside the mod folder (SA_CLEO_FOLDERS=0: refused as before)
        case 0x0B00: case 0x0B01: case 0x0B04:
        {
            if (static const bool on = sa_env::defaultOn("SA_CLEO_FOLDERS"); !on)
                return fail("not supported (SA_CLEO_FOLDERS=0)");
            if (id == 0x0B04)
                return copyFile(e) ? Res::Ok : Res::Fail;
            std::string path;
            fs::path p;
            if (!e.text(0, path))
                return Res::Fail;
            std::string norm = sa_util::eightBitToUtf8(path); // a Windows path must be UTF-8
            std::replace(norm.begin(), norm.end(), '\\', '/');
            const fs::path rel = sa_util::pathOf(norm).lexically_normal();
            const bool below = !rel.empty() && rel != "." && *rel.begin() != ".."; // never the mod folder itself
            std::error_code ec;
            const bool here = e.resolve(path, true, p);
            bool ok = false;
            if (id == 0x0AE4)
                ok = here && fs::is_directory(p, ec);
            else if (id == 0x0AE5)
                ok = here && below && (fs::create_directories(p, ec), fs::is_directory(p, ec));
            else if (id == 0x0B00)
                ok = here && fs::is_regular_file(p, ec) && fs::remove(p, ec);
            else
            {
                uint32_t all = 0;
                if (!e.num(1, all))
                    return Res::Fail;
                ok = here && below && fs::is_directory(p, ec) && (all ? fs::remove_all(p, ec) > 0 : fs::remove(p, ec)) && !ec;
            }
            e.cond(ok);
            return Res::Ok;
        }
        case 0x0A4A:
            return e.store(0, fBits(0.0f)) && e.store(1, fBits(0.0f)) ? Res::Ok : Res::Fail;
        case 0x0A4B:
            e.cond(e.padInUse());
            return Res::Ok;
        case 0x0EFE: // GET_LOADED_LIBRARY: a PC plug-in (.asi / .dll / .cleo) is never loaded here; a few have a stand-in (Env::library)
        {
            std::string name;
            if (!e.text(0, name))
                return Res::Fail;
            const bool have = e.library(sa_util::lower(name), x);
            e.cond(have);
            return e.store(1, have ? x : 0) ? Res::Ok : Res::Fail;
        }
        case 0x0E25: case 0x0EB7:
            e.cond(false);
            return Res::Ok;
        case 0x0E1D:
        {
            const uint32_t ofs = e.rd32(addr::kOnMissionOfsVar);
            e.cond(ofs < 0x10000u && e.rd32(addr::kScriptSpace + ofs) != 0);
            return Res::Ok;
        }
        case 0x0E40:
        {
            const uint32_t h = e.rd32(addr::kClockHours) & 0xFFu;
            return e.store(0, h) ? Res::Ok : Res::Fail;
        }
        case 0x0E4D:
        {
            if (!e.num(0, x))
                return Res::Fail;
            st.rng ^= st.rng << 13;
            st.rng ^= st.rng >> 17;
            st.rng ^= st.rng << 5;
            e.cond(static_cast<int32_t>(x) > 0 && st.rng % 100u < x);
            return Res::Ok;
        }
        case 0x0EBC:
        {
            if (!e.num(0, x) || !e.num(1, y) || !e.num(2, z))
                return Res::Fail;
            const int32_t lo = static_cast<int32_t>(y), hi = static_cast<int32_t>(z);
            uint64_t h = (static_cast<uint64_t>(x) + 0x9E3779B97F4A7C15ull) * 0xBF58476D1CE4E5B9ull;
            h ^= h >> 29;
            h *= 0x94D049BB133111EBull;
            h ^= h >> 32;
            const int32_t r = hi > lo ? lo + static_cast<int32_t>(h % static_cast<uint64_t>(static_cast<int64_t>(hi) - lo)) : lo;
            return e.store(3, static_cast<uint32_t>(r)) ? Res::Ok : Res::Fail;
        }
        case 0x0E3D:
        {
            if (!e.num(0, x))
                return Res::Fail;
            const uint32_t k = x & 0xFFu;
            const uint64_t f = e.frame();
            if (st.keyFrame[k] != f + 1)
            {
                st.keyPrev[k] = st.keyNow[k];
                st.keyNow[k] = e.keyDown(x);
                st.keyFrame[k] = f + 1;
            }
            e.cond(st.keyNow[k] && !st.keyPrev[k]);
            return Res::Ok;
        }
        case 0x0EBE:
        {
            uint32_t r = 0;
            if (!e.num(0, x) || !e.num(1, y) || !e.num(2, z) || !e.num(3, r))
                return Res::Fail;
            float cam[3], at[3] = {bitsF(x), bitsF(y), bitsF(z)};
            for (int i = 0; i < 3; ++i)
                cam[i] = bitsF(e.rd32(addr::kCameraMatrix + 0x30u + 4u * i));
            e.cond(std::isfinite(cam[0]) && std::isfinite(cam[1]) && std::isfinite(cam[2]) && entityDistance(e, cam, at, bitsF(r)));
            return Res::Ok;
        }
        case 0x0EEA: case 0x0EEB: case 0x0EEC:
        {
            uint32_t h = 0, r = 0, cx = 0, cy = 0, cz = 0;
            if (!e.num(0, h) || !e.num(1, cx) || !e.num(2, cy) || !e.num(3, cz) || !e.num(4, r))
                return Res::Fail;
            float p[3], at[3] = {bitsF(cx), bitsF(cy), bitsF(cz)};
            e.cond(e.entityPos(id == 0x0EEA ? 'c' : id == 0x0EEB ? 'v' : 'j', h, p) && entityDistance(e, p, at, bitsF(r)));
            return Res::Ok;
        }
        case 0x0EE4: case 0x0EE5: case 0x0EE6: case 0x0EE7: case 0x0EE8: case 0x0EE9:
        {
            const char ka = id == 0x0EE4 || id == 0x0EE5 || id == 0x0EE6 ? 'c' : id == 0x0EE9 ? 'j' : 'v';
            const char kb = id == 0x0EE4 ? 'c' : id == 0x0EE5 || id == 0x0EE8 ? 'v' : 'j';
            uint32_t a = 0, b = 0, r = 0;
            if (!e.num(0, a) || !e.num(1, b) || !e.num(2, r))
                return Res::Fail;
            float pa[3], pb[3];
            e.cond(e.entityPos(ka, a, pa) && e.entityPos(kb, b, pb) && entityDistance(e, pa, pb, bitsF(r)));
            return Res::Ok;
        }
        case 0x0E72:
        {
            auto &slots = st.lists->slots;
            size_t slot = slots.size(), mine = 0;
            for (size_t i = slots.size(); i-- > 0;)
            {
                mine += slots[i].owner == st.owner;
                if (!slots[i].owner)
                    slot = i;
            }
            if (mine >= kMaxLists)
                return fail("more than 64 lists in one script");
            if (slot == slots.size())
                slots.emplace_back();
            slots[slot] = {{}, st.owner};
            return e.store(1, static_cast<uint32_t>(slot + 1)) ? Res::Ok : Res::Fail;
        }
        case 0x0E73:
        {
            List *l;
            if (!getList(0, l))
                return Res::Fail;
            uint32_t h = 0;
            e.num(0, h);
            st.lists->slots[h - 1] = {};
            return Res::Ok;
        }
        case 0x0E74: case 0x0E7B:
        {
            List *l;
            if (!getList(0, l))
                return Res::Fail;
            if (std::max(l->nums.size(), l->strs.size()) >= kMaxEntries)
                return fail("list with more than 16384 entries");
            if (id == 0x0E74)
            {
                if (!e.num(1, x))
                    return Res::Fail;
                l->nums.push_back(x);
            }
            else
            {
                std::string t;
                if (!e.text(1, t))
                    return Res::Fail;
                l->strs.push_back(t);
            }
            return Res::Ok;
        }
        case 0x0E75: case 0x0E7C:
        {
            List *l;
            if (!getList(0, l))
                return Res::Fail;
            if (id == 0x0E75)
            {
                if (!e.num(1, x))
                    return Res::Fail;
                l->nums.erase(std::remove(l->nums.begin(), l->nums.end(), x), l->nums.end());
            }
            else
            {
                std::string t;
                if (!e.text(1, t))
                    return Res::Fail;
                l->strs.erase(std::remove(l->strs.begin(), l->strs.end(), t), l->strs.end());
            }
            return Res::Ok;
        }
        case 0x0E76: case 0x0E7D:
        {
            List *l;
            uint32_t from = 0, to = 0;
            if (!getList(0, l) || !e.num(1, from) || (id == 0x0E7D && !e.num(2, to)))
                return Res::Fail;
            if (id == 0x0E76)
                to = from;
            // the index applies to the number entries (strings have their own commands); out of range: nothing removed
            if (from <= to && from < l->nums.size())
                l->nums.erase(l->nums.begin() + from, l->nums.begin() + std::min<size_t>(l->nums.size(), static_cast<size_t>(to) + 1));
            return Res::Ok;
        }
        case 0x0E77:
        {
            List *l;
            if (!getList(0, l))
                return Res::Fail;
            return e.store(1, static_cast<uint32_t>(std::max(l->nums.size(), l->strs.size()))) ? Res::Ok : Res::Fail;
        }
        case 0x0E78: case 0x0E7A:
        {
            List *l;
            if (!getList(0, l) || !e.num(1, x))
                return Res::Fail;
            const size_t n = id == 0x0E78 ? l->nums.size() : l->strs.size();
            if (x >= n) // [sa] an empty answer, not a stop: Urbanize's beach counts its list from 1 and asks for one entry too many
                return (id == 0x0E78 ? e.store(2, 0) : e.storeText(2, "")) ? Res::Ok : Res::Fail;
            return (id == 0x0E78 ? e.store(2, l->nums[x]) : e.storeText(2, l->strs[x])) ? Res::Ok : Res::Fail;
        }
        case 0x0E79:
        {
            List *l;
            if (!getList(0, l))
                return Res::Fail;
            *l = {};
            return Res::Ok;
        }
        default:
            return runExt(e, st, id);
        }
    }

    void Lists::release(uint64_t owner)
    {
        for (Slot &s : slots)
            if (s.owner == owner)
                s = {};
    }
}
