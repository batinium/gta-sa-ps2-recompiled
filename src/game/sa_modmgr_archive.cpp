// [sa] See sa_modmgr_archive.h.
#include "game/sa_modmgr_archive.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_mod_external.h"
#include "util/str.h" // lower: the shared string helpers

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

namespace gtasa::modmgr
{
    Progress &progress()
    {
        static Progress p;
        return p;
    }

    namespace
    {
    }

    bool safeRelativePath(std::string name, std::string &out)
    {
        for (char &c : name)
            if (c == '\\')
                c = '/';
        if (name.empty() || name[0] == '/' || (name.size() >= 2 && name[1] == ':'))
            return false;
        std::string result;
        for (const std::string &part : sa_util::splitParts(name, '/')) // no trailing empty part: empty parts are skipped anyway
        {
            if (part.empty() || part == ".")
                continue;
            if (part == "..")
                return false;
            for (unsigned char c : part)
                if (c < 0x20 || c == 0x7F || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
                    return false;
            result += (result.empty() ? "" : "/") + part;
        }
        if (result.empty())
            return false;
        out = result;
        return true;
    }

    std::string junkCategory(const std::string &rel)
    {
        const std::string l = sa_util::lower(rel);
        size_t p = 0;
        while (p < l.size())
        {
            size_t q = l.find('/', p);
            if (q == std::string::npos)
                q = l.size();
            const std::string part = l.substr(p, q - p);
            if (q < l.size() && (part == "necessary plugins" || part == "__macosx" || part == "plugins required" || part == "required plugins"))
                return "PC plugin folder";
            p = q + 1;
        }
        const size_t slash = l.rfind('/');
        const std::string leaf = slash == std::string::npos ? l : l.substr(slash + 1);
        if (leaf == "thumbs.db" || leaf == ".ds_store" || leaf == "desktop.ini")
            return "system file";
        const size_t dot = leaf.rfind('.');
        const std::string ext = dot == std::string::npos ? "" : leaf.substr(dot);
        if (ext == ".asi" || ext == ".dll" || ext == ".exe" || ext == ".bat" || ext == ".msi" || ext == ".lnk" || ext == ".cleo")
            return "PC plugin / program";
        if (ext == ".eml" || ext == ".md" || ext == ".url" || ext == ".nfo")
            return "PC-only or document file";
        return {};
    }

    namespace archive
    {
        namespace
        {
            struct la;
            struct le;
            using la_int64 = long long;
            struct Api
            {
                bool tried = false, ok = false;
                std::string why;
                la *(*read_new)() = nullptr;
                int (*support_filter_all)(la *) = nullptr;
                int (*support_format_all)(la *) = nullptr;
                int (*open_filename)(la *, const char *, size_t) = nullptr;
                int (*open_filename_w)(la *, const wchar_t *, size_t) = nullptr;
                int (*next_header)(la *, le **) = nullptr;
                const char *(*entry_pathname)(le *) = nullptr;
                la_int64 (*entry_size)(le *) = nullptr;
                unsigned (*entry_filetype)(le *) = nullptr;
                const char *(*entry_hardlink)(le *) = nullptr;
                int (*entry_is_encrypted)(le *) = nullptr;
                long long (*read_data)(la *, void *, size_t) = nullptr;
                int (*read_data_skip)(la *) = nullptr;
                la_int64 (*filter_bytes)(la *, int) = nullptr;
                int (*read_free)(la *) = nullptr;
                const char *(*error_string)(la *) = nullptr;
            } g_api;

            template <class F> bool sym(void *lib, const char *name, F &out)
            {
#if defined(_WIN32)
                out = reinterpret_cast<F>(GetProcAddress(static_cast<HMODULE>(lib), name));
#else
                out = reinterpret_cast<F>(dlsym(lib, name));
#endif
                return out != nullptr;
            }

            void load()
            {
                if (g_api.tried)
                    return;
                g_api.tried = true;
                if (sa_env::is1("SA_MODMGR_NOLIBARCHIVE"))
                {
                    g_api.why = "libarchive switched off (SA_MODMGR_NOLIBARCHIVE=1)";
                    return;
                }
                void *lib = nullptr;
#if defined(_WIN32)
                lib = LoadLibraryA("archive.dll");
#else
                for (const char *n : {"libarchive.2.dylib", "libarchive.13.dylib", "libarchive.dylib", "libarchive.so.13", "libarchive.so",
                                      "/opt/homebrew/lib/libarchive.13.dylib", "/usr/local/lib/libarchive.13.dylib"})
                    if (!lib)
                        lib = dlopen(n, RTLD_NOW | RTLD_LOCAL);
#endif
                if (!lib)
                {
                    g_api.why = "libarchive not found (needed for .7z / .rar)";
                    return;
                }
                bool ok = sym(lib, "archive_read_new", g_api.read_new) && sym(lib, "archive_read_support_filter_all", g_api.support_filter_all) &&
                          sym(lib, "archive_read_support_format_all", g_api.support_format_all) && sym(lib, "archive_read_next_header", g_api.next_header) &&
                          sym(lib, "archive_entry_pathname", g_api.entry_pathname) && sym(lib, "archive_entry_size", g_api.entry_size) &&
                          sym(lib, "archive_entry_filetype", g_api.entry_filetype) && sym(lib, "archive_read_data", g_api.read_data) &&
                          sym(lib, "archive_read_free", g_api.read_free) && sym(lib, "archive_error_string", g_api.error_string);
#if defined(_WIN32)
                ok = ok && sym(lib, "archive_read_open_filename_w", g_api.open_filename_w);
#else
                ok = ok && sym(lib, "archive_read_open_filename", g_api.open_filename);
#endif
                sym(lib, "archive_entry_hardlink", g_api.entry_hardlink);
                sym(lib, "archive_entry_is_encrypted", g_api.entry_is_encrypted);
                sym(lib, "archive_read_data_skip", g_api.read_data_skip);
                sym(lib, "archive_filter_bytes", g_api.filter_bytes);
                g_api.ok = ok;
                if (!ok)
                    g_api.why = "libarchive found but too old (missing functions)";
            }
        }

        bool available(std::string &why)
        {
            load();
            why = g_api.why;
            return g_api.ok;
        }

        std::string extract(const fs::path &archivePath, const fs::path &dest, const Limits &lim, std::vector<std::string> &notes)
        {
            load();
            if (!g_api.ok)
                return g_api.why;
            Progress &pg = progress();
            std::error_code ec;
            const uint64_t fileSize = fs::file_size(archivePath, ec);
            pg.total = fileSize;
            pg.done = 0;
            la *a = g_api.read_new();
            if (!a)
                return "libarchive could not start";
            g_api.support_filter_all(a);
            g_api.support_format_all(a);
            int rc;
#if defined(_WIN32)
            rc = g_api.open_filename_w(a, archivePath.wstring().c_str(), 1 << 17);
#else
            rc = g_api.open_filename(a, archivePath.string().c_str(), 1 << 17);
#endif
            if (rc < 0)
            {
                std::string err = g_api.error_string(a) ? g_api.error_string(a) : "unknown error";
                g_api.read_free(a);
                return "cannot read the archive: " + err;
            }
            std::string result;
            size_t entries = 0;
            uint64_t total = 0;
            std::map<std::string, int> junk;
            int links = 0;
            std::vector<char> buf(1 << 20);
            le *e = nullptr;
            while (result.empty())
            {
                if (pg.cancel.load())
                {
                    result = "cancelled";
                    break;
                }
                rc = g_api.next_header(a, &e);
                if (rc == 1) // ARCHIVE_EOF
                    break;
                if (rc < -20) // FAILED / FATAL
                {
                    result = std::string("damaged archive: ") + (g_api.error_string(a) ? g_api.error_string(a) : "?");
                    if (g_api.error_string(a) && modext::isLibarchiveFilterText(g_api.error_string(a)))
                        result = modext::filterError("the archive's headers");
                    break;
                }
                if (++entries > lim.maxEntries)
                {
                    result = "the archive has more than " + std::to_string(lim.maxEntries) + " entries";
                    break;
                }
                const char *pathname = g_api.entry_pathname(e);
                std::string name = pathname ? pathname : "";
                const unsigned type = g_api.entry_filetype(e) & 0170000u;
                std::string rel;
                if (name.find('\0') != std::string::npos || !safeRelativePath(name, rel))
                {
                    std::string probe = name;
                    for (char &c : probe)
                        if (c == '\\')
                            c = '/';
                    if (probe.empty() || probe == "./" || probe == "." || probe == "/")
                        continue;
                    result = "unsafe path in the archive (" + name.substr(0, 60) + "): refused";
                    break;
                }
                if (type == 0040000u) // directory: created when a file needs it; empty folders are not kept
                    continue;
                if (type != 0100000u && type != 0)
                {
                    ++links; // symbolic links, devices, sockets: never created
                    continue;
                }
                if (g_api.entry_hardlink && g_api.entry_hardlink(e))
                {
                    ++links;
                    continue;
                }
                if (g_api.entry_is_encrypted && g_api.entry_is_encrypted(e))
                {
                    result = "the archive is password protected";
                    break;
                }
                if (const std::string j = junkCategory(rel); !j.empty())
                {
                    ++junk[j];
                    pg.skipped++;
                    if (g_api.read_data_skip)
                        g_api.read_data_skip(a);
                    continue;
                }
                const la_int64 declared = g_api.entry_size(e);
                if (declared > 0 && static_cast<uint64_t>(declared) > lim.maxFileBytes)
                {
                    result = rel + " is larger than " + std::to_string(lim.maxFileBytes >> 20) + " MB";
                    break;
                }
                const fs::path target = dest / fs::u8path(rel);
                fs::create_directories(target.parent_path(), ec);
                std::ofstream out(target, std::ios::binary);
                if (!out)
                {
                    result = "cannot write " + rel;
                    break;
                }
                uint64_t written = 0;
                pg.set("Unpacking", rel);
                for (;;)
                {
                    const long long n = g_api.read_data(a, buf.data(), buf.size());
                    if (n == 0)
                        break;
                    if (n < 0)
                    {
                        // [sa] libarchive 3.7 (macOS) reports "Block checksum error" at the end of a large RAR5 entry that was
                        // read completely (Misterix's 35 MB myths.img): when every declared byte arrived, keep the file and say so.
                        // SA_MODS_ARCHIVE_STRICT=1 refuses it as before.
                        const char *es = g_api.error_string(a) ? g_api.error_string(a) : "?";
                        static const bool strict = sa_env::is1("SA_MODS_ARCHIVE_STRICT");
                        if (!strict && declared > 0 && written == static_cast<uint64_t>(declared) && std::string(es).find("checksum") != std::string::npos)
                        {
                            notes.push_back("checksum warning on " + rel + " (all bytes read, kept)");
                            break;
                        }
                        result = std::string("damaged archive (") + rel + "): " + es;
                        // [sa] RAR with a filter (delta / audio / x86 / ...): libarchive cannot read it. The installer tries an unpacker that
                        // is installed (sa_mod_external.h); without one it says how to get one.
                        if (modext::isLibarchiveFilterText(es) || std::string(es).find("filters") != std::string::npos)
                            result = modext::filterError(rel);
                        break;
                    }
                    written += static_cast<uint64_t>(n);
                    total += static_cast<uint64_t>(n);
                    if (written > lim.maxFileBytes || total > lim.maxTotalBytes)
                    {
                        result = "the archive unpacks to more than " + std::to_string(lim.maxTotalBytes >> 20) + " MB (or one file over " +
                                 std::to_string(lim.maxFileBytes >> 20) + " MB): refused";
                        break;
                    }
                    out.write(buf.data(), n);
                    if (g_api.filter_bytes)
                        pg.done = static_cast<uint64_t>(g_api.filter_bytes(a, -1));
                }
                pg.files++;
                if (result.empty() && (entries % 64) == 0)
                {
                    const fs::space_info sp = fs::space(dest, ec);
                    if (!ec && sp.available < (2ull << 30))
                        result = "the disk is nearly full (under 2 GB free)";
                }
            }
            g_api.read_free(a);
            if (!result.empty())
                return result;
            for (const auto &kv : junk)
                notes.push_back("skipped " + std::to_string(kv.second) + " x " + kv.first + " (never used here)");
            if (links)
                notes.push_back("skipped " + std::to_string(links) + " link / special entries");
            return {};
        }
    }
}
