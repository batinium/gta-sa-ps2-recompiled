// [sa] External unpackers for the mod installers (docs/MODS.md "Archives"): when libarchive cannot read a RAR (RAR 3 / 5 with a
// compression filter: "Parsing filters is unsupported") or is not there at all, the installers try an unpacker that is
// already installed on this computer: unar, 7zz / 7z / 7za, unrar, bsdtar. Nothing is downloaded and nothing else is run.
//
// Header-only, plain C++17 and the OS (no game, no SDL), shared by src/game/sa_modmgr.cpp (the game's installer),
// src/game/sa_mod_install.cpp (the launcher's / phone installer) and tests/mod_install. tools/mods.py has the same logic in
// Python (tools/mods_parity_check.py keeps them together).
//
// How it runs a tool: the program is looked up by name in PATH (plus the usual install folders) and started with an argument
// vector (posix_spawn / CreateProcess), never through a shell; its stdin is the null device, its output goes to a log file.
// The archive is unpacked into a folder `.sa-ext` inside the (empty) staging folder, so a tool that writes "../x" lands in the
// staging folder and is noticed. After the run the tree gets the same checks as the libarchive path: entry count, size of one
// file and of everything, unsafe names refuse the archive, links and special files are dropped, files the game never uses
// (plug-ins, programs, thumbnails) are not kept. While it runs, the folder is watched: past a limit the tool is killed.
// Android and iOS: no tool is run, the message says what to do on a computer.
#pragma once

#include <algorithm>
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/str.h" // lower: the shared string helpers
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#ifndef SA_MODEXT_RUNS // (a test may define it as 0 to check the phone behaviour on a computer)
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
#define SA_MODEXT_RUNS 0
#else
#define SA_MODEXT_RUNS 1
#endif
#endif

#if SA_MODEXT_RUNS
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
extern char **environ;
#endif
#endif

namespace gtasa::modext
{
    namespace fs = std::filesystem;

    struct Limits
    {
        size_t maxEntries = 50000;
        uint64_t maxFileBytes = 1024ull * 1024 * 1024;
        uint64_t maxTotalBytes = 6ull * 1024 * 1024 * 1024;
    };

    struct Tool
    {
        std::string name; // "unar", "7zz" ...
        fs::path path;
    };

    // ---- messages ----
    // The text libarchive's RAR reader gives for a filter it does not implement ("Parsing filters is unsupported.").
    inline bool isLibarchiveFilterText(const std::string &s)
    {
        const std::string l = sa_util::lower(s);
        return l.find("filters is unsupported") != std::string::npos || l.find("parsing filters") != std::string::npos;
    }
    // The error the game's libarchive path returns for such a RAR; the installers look for it to start an external unpacker.
    inline std::string filterError(const std::string &rel)
    {
        return "this RAR uses a compression filter the built-in unpacker cannot read (" + rel + ")";
    }
    inline bool isFilterError(const std::string &err) { return err.find("uses a compression filter the built-in unpacker cannot read") != std::string::npos; }
    // The error extract() gives when every unpacker found failed on the archive; the launcher keeps such an item in the inbox.
    inline const char *allFailedText() { return "no unpacker on this computer could open it"; }
    inline bool isAllFailedError(const std::string &err) { return err.find(allFailedText()) != std::string::npos; }

    // The one-line fix for this computer.
    inline const char *fixForThisOs()
    {
#if defined(_WIN32)
        return "install 7-Zip: winget install 7zip.7zip";
#elif defined(__APPLE__)
        return "install The Unarchiver: brew install unar";
#else
        return "install unar: sudo apt install unar";
#endif
    }
    // `what`: why the built-in unpacker was not enough ("this RAR uses a compression filter ..." / "RAR archives need libarchive").
    inline std::string noToolMessage(const std::string &what)
    {
#if SA_MODEXT_RUNS
        return what + ", and no other unpacker was found on this computer (looked for unar, 7zz, 7z, 7za, unrar, bsdtar). To fix: " + fixForThisOs() +
               " (macOS: brew install unar; Windows: winget install 7zip.7zip; Linux: sudo apt install unar), then install the file again. "
               "Or repack it as a .zip and install that";
#else
        return what + ". Unpack it on a computer (7-Zip or The Unarchiver) and repack it as a .zip, then install the .zip here";
#endif
    }

    // ---- finding the tools ----
    namespace detail
    {
        inline bool isExecutableFile(const fs::path &p)
        {
            std::error_code ec;
            if (!fs::is_regular_file(p, ec))
                return false;
#if SA_MODEXT_RUNS && !defined(_WIN32)
            return access(p.c_str(), X_OK) == 0;
#else
            return true;
#endif
        }
        inline std::vector<fs::path> searchDirs()
        {
            std::vector<fs::path> dirs;
#if defined(_WIN32)
            const char sep = ';';
#else
            const char sep = ':';
#endif
            if (const char *path = sa_env::rawValue("PATH"))
            {
                const std::string s = path;
                size_t a = 0;
                while (a <= s.size())
                {
                    size_t b = s.find(sep, a);
                    if (b == std::string::npos)
                        b = s.size();
                    if (b > a)
                        dirs.emplace_back(s.substr(a, b - a));
                    a = b + 1;
                }
            }
#if defined(_WIN32)
            for (const char *v : {"ProgramFiles", "ProgramFiles(x86)", "ProgramW6432"})
                if (const char *pf = sa_env::rawValue(v))
                {
                    dirs.emplace_back(fs::path(pf) / "7-Zip");
                    dirs.emplace_back(fs::path(pf) / "WinRAR");
                }
#else
            // a program started from the desktop often has a short PATH (no Homebrew)
            for (const char *d : {"/opt/homebrew/bin", "/usr/local/bin", "/usr/bin", "/bin", "/snap/bin"})
                dirs.emplace_back(d);
#endif
            return dirs;
        }
        // names to look for, best first
        inline std::vector<std::string> toolNames()
        {
            std::vector<std::string> n = {"unar", "7zz", "7z", "7za", "unrar", "bsdtar"};
#if defined(_WIN32) || defined(__APPLE__)
            n.push_back("tar"); // Windows 10+ and macOS ship bsdtar under this name
#endif
            return n;
        }
        inline std::string tailOfLog(const fs::path &log)
        {
            std::ifstream in(log, std::ios::binary);
            std::string line, last;
            while (std::getline(in, line))
            {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' '))
                    line.pop_back();
                std::string clean;
                for (unsigned char c : line)
                    if (c >= 0x20 && c < 0x7F)
                        clean += static_cast<char>(c);
                if (clean.size() > 3)
                    last = clean;
            }
            if (last.size() > 160)
                last.resize(160);
            return last;
        }
    }

    // The unpackers found on this computer, best first (empty on Android / iOS).
    inline std::vector<Tool> findTools()
    {
        std::vector<Tool> found;
#if SA_MODEXT_RUNS
        if (sa_env::off("SA_MODS_EXTERNAL"))
            return found;
        const std::vector<fs::path> dirs = detail::searchDirs();
        for (const std::string &name : detail::toolNames())
        {
            for (const fs::path &d : dirs)
            {
#if defined(_WIN32)
                const fs::path p = d / (name + ".exe");
#else
                const fs::path p = d / name;
#endif
                if (detail::isExecutableFile(p))
                {
                    found.push_back({name, p});
                    break;
                }
            }
        }
#endif
        return found;
    }

    // The argument vector (argv[0] included) that unpacks `archive` into `out`. Never goes through a shell.
    inline std::vector<std::string> argvFor(const Tool &t, const fs::path &archive, const fs::path &out)
    {
        const std::string a = archive.string(), o = out.string();
        std::vector<std::string> v = {t.path.string()};
        if (t.name == "unar")
            v.insert(v.end(), {"-q", "-D", "-f", "-o", o, a});
        else if (t.name == "unrar")
            v.insert(v.end(), {"x", "-y", "-o+", "-idq", "-p-", a, o + "/"});
        else if (t.name == "bsdtar" || t.name == "tar")
            v.insert(v.end(), {"-x", "-f", a, "-C", o});
        else // 7zz / 7z / 7za / 7zr
            v.insert(v.end(), {"x", "-y", "-bso0", "-bsp0", "-aoa", "-o" + o, "--", a});
        return v;
    }

    // ---- checks of the unpacked tree ----
    // Counts the tree without following links; stops counting once a limit is passed. Returns false past a limit.
    inline bool measure(const fs::path &dir, const Limits &lim, size_t &entries, uint64_t &bytes)
    {
        entries = 0;
        bytes = 0;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
        {
            ++entries;
            std::error_code e2;
            const fs::file_status st = it->symlink_status(e2);
            if (!e2 && st.type() == fs::file_type::regular)
                bytes += static_cast<uint64_t>(it->file_size(e2));
            if (entries > lim.maxEntries || bytes > lim.maxTotalBytes)
                return false;
        }
        return true;
    }

    // What the installer decides about one unpacked file: `rel` has '/', is the path inside the archive.
    // keep: "" = write it; a reason = drop it and count it; refuse = the whole archive is refused (return the text in `reason`).
    struct Decision
    {
        std::string reason;
        bool refuse = false;
    };
    using Judge = std::function<Decision(const std::string &rel)>;
    // `safe(name, out)`: the installer's own path check (false = unsafe name).
    using PathCheck = std::function<bool(const std::string &name, std::string &out)>;

    // Validates the tree `root` (what a tool unpacked) and moves it into `dest`; the same rules as the libarchive path.
    // Returns "" or the reason the archive is refused. `dropped(reason)` is called once per file that is not kept.
    inline std::string validateAndMove(const fs::path &root, const fs::path &dest, const Limits &lim, const PathCheck &safe, const Judge &judge,
                                       const std::function<void(const std::string &)> &dropped, int *linksDropped = nullptr)
    {
        std::error_code ec;
        size_t entries = 0;
        uint64_t total = 0;
        int links = 0;
        std::vector<fs::path> remove;
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
        {
            std::error_code e2;
            const fs::file_status st = it->symlink_status(e2);
            if (++entries > lim.maxEntries)
                return "the archive has more than " + std::to_string(lim.maxEntries) + " entries";
            const std::string rel = fs::relative(it->path(), root, e2).generic_string();
            std::string clean;
            if (e2 || !safe(rel, clean) || clean != rel)
                return "unsafe path in the archive (" + rel.substr(0, 60) + "): refused";
            if (st.type() == fs::file_type::directory)
                continue;
            if (st.type() != fs::file_type::regular)
            {
                ++links; // symbolic links, devices, sockets: never kept
                remove.push_back(it->path());
                continue;
            }
            const uint64_t size = static_cast<uint64_t>(it->file_size(e2));
            if (size > lim.maxFileBytes)
                return rel + " is larger than " + std::to_string(lim.maxFileBytes >> 20) + " MB";
            total += size;
            if (total > lim.maxTotalBytes)
                return "the archive unpacks to more than " + std::to_string(lim.maxTotalBytes >> 20) + " MB: refused";
            const Decision d = judge(rel);
            if (d.refuse)
                return d.reason;
            if (!d.reason.empty())
            {
                dropped(d.reason);
                remove.push_back(it->path());
            }
        }
        if (ec)
            return "cannot read the unpacked files: " + ec.message();
        for (const fs::path &p : remove)
            fs::remove(p, ec);
        if (linksDropped)
            *linksDropped = links;
        // one rename per top-level entry
        for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
        {
            std::error_code e3;
            fs::rename(it->path(), dest / it->path().filename(), e3);
            if (e3)
                return "cannot move the unpacked files: " + e3.message();
        }
        return {};
    }

    // ---- running a tool ----
    struct Outcome
    {
        bool noTool = false;   // nothing usable on this computer
        std::string tool;      // the one that did the work
        std::string error;     // "" = unpacked and checked
        std::vector<std::string> tried; // "unar: <last line it said>" for the ones that failed
    };

    // 0 = finished OK, 1 = failed, 2 = killed (a limit, or cancelled). `why` for 2.
    inline int run(const std::vector<std::string> &argv, const fs::path &log, const fs::path &watch, const Limits &lim,
                   const std::function<bool()> &cancelled, std::string &why)
    {
#if !SA_MODEXT_RUNS
        (void)argv; (void)log; (void)watch; (void)lim; (void)cancelled; (void)why;
        return 1;
#elif defined(_WIN32)
        auto quote = [](const std::string &s) {
            std::string out = "\"";
            size_t bs = 0;
            for (char c : s)
            {
                if (c == '\\')
                    ++bs;
                else if (c == '"')
                {
                    out.append(bs * 2 + 1, '\\');
                    out += '"';
                    bs = 0;
                }
                else
                {
                    out.append(bs, '\\');
                    bs = 0;
                    out += c;
                }
            }
            out.append(bs * 2, '\\');
            return out + "\"";
        };
        auto wide = [](const std::string &s) {
            const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
            std::wstring w(static_cast<size_t>(n > 0 ? n : 1), L'\0');
            if (n > 0)
                MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
            if (!w.empty() && w.back() == L'\0')
                w.pop_back();
            return w;
        };
        std::string cmd;
        for (const std::string &a : argv)
            cmd += (cmd.empty() ? "" : " ") + quote(a);
        std::wstring wcmd = wide(cmd);
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE hlog = CreateFileW(log.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        HANDLE hnul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = hnul;
        si.hStdOutput = hlog;
        si.hStdError = hlog;
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(fs::path(argv[0]).wstring().c_str(), wcmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        if (hlog != INVALID_HANDLE_VALUE)
            CloseHandle(hlog);
        if (hnul != INVALID_HANDLE_VALUE)
            CloseHandle(hnul);
        if (!ok)
            return 1;
        int result = -1;
        auto last = std::chrono::steady_clock::now();
        while (result < 0)
        {
            if (WaitForSingleObject(pi.hProcess, 200) == WAIT_OBJECT_0)
            {
                DWORD code = 1;
                GetExitCodeProcess(pi.hProcess, &code);
                result = code == 0 ? 0 : 1;
                break;
            }
            if (cancelled && cancelled())
                why = "cancelled";
            else if (std::chrono::steady_clock::now() - last > std::chrono::seconds(1))
            {
                last = std::chrono::steady_clock::now();
                size_t e;
                uint64_t b;
                if (!measure(watch, lim, e, b))
                    why = "the archive unpacks to more than " + std::to_string(lim.maxTotalBytes >> 20) + " MB or " + std::to_string(lim.maxEntries) + " entries: refused";
            }
            if (!why.empty())
            {
                TerminateProcess(pi.hProcess, 1);
                WaitForSingleObject(pi.hProcess, 5000);
                result = 2;
            }
        }
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return result;
#else
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_addopen(&fa, 1, log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        posix_spawn_file_actions_adddup2(&fa, 1, 2);
        std::vector<char *> args;
        std::vector<std::string> copy = argv;
        for (std::string &s : copy)
            args.push_back(s.data());
        args.push_back(nullptr);
        pid_t pid = 0;
        const int rc = posix_spawn(&pid, argv[0].c_str(), &fa, nullptr, args.data(), environ);
        posix_spawn_file_actions_destroy(&fa);
        if (rc != 0)
            return 1;
        int result = -1;
        auto last = std::chrono::steady_clock::now();
        while (result < 0)
        {
            int status = 0;
            const pid_t w = waitpid(pid, &status, WNOHANG);
            if (w == pid)
            {
                result = WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 1;
                break;
            }
            if (w < 0)
            {
                result = 1;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (cancelled && cancelled())
                why = "cancelled";
            else if (std::chrono::steady_clock::now() - last > std::chrono::seconds(1))
            {
                last = std::chrono::steady_clock::now();
                size_t e;
                uint64_t b;
                if (!measure(watch, lim, e, b))
                    why = "the archive unpacks to more than " + std::to_string(lim.maxTotalBytes >> 20) + " MB or " + std::to_string(lim.maxEntries) + " entries: refused";
            }
            if (!why.empty())
            {
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
                result = 2;
            }
        }
        return result;
#endif
    }

    // Unpacks `archive` into the empty folder `dest` with the first tool that works, then checks the tree (see the top of this
    // file). `log` is a scratch file the tools' output goes to (outside `dest`; removed at the end). Blocking.
    inline Outcome extract(const fs::path &archive, const fs::path &dest, const Limits &lim, const PathCheck &safe, const Judge &judge,
                           const std::function<void(const std::string &)> &dropped, const std::function<bool()> &cancelled = {},
                           const std::function<void(const std::string &)> &phase = {})
    {
        Outcome out;
        const std::vector<Tool> tools = findTools();
        if (tools.empty())
        {
            out.noTool = true;
            return out;
        }
        std::error_code ec;
        const fs::space_info sp = fs::space(dest, ec);
        if (!ec && sp.available < (2ull << 30))
        {
            out.error = "the disk is nearly full (under 2 GB free)";
            return out;
        }
        const fs::path work = dest / ".sa-ext";
        const fs::path log = dest.parent_path() / (dest.filename().string() + ".extract.log");
        for (const Tool &t : tools)
        {
            fs::remove_all(work, ec);
            fs::create_directories(work, ec);
            if (ec)
            {
                out.error = "cannot write to the staging folder: " + ec.message();
                break;
            }
            if (phase)
                phase(t.name);
            std::string why;
            const int rc = run(argvFor(t, archive, work), log, work, lim, cancelled, why);
            if (rc == 2)
            {
                out.tool = t.name;
                out.error = why;
                break;
            }
            // anything the tool put next to the work folder (a "../" name) refuses the archive
            bool escaped = false;
            for (fs::directory_iterator it(dest, ec), end; !ec && it != end; it.increment(ec))
                if (it->path().filename() != ".sa-ext")
                    escaped = true;
            if (escaped)
            {
                out.tool = t.name;
                out.error = "unsafe path in the archive (a file outside the unpacking folder): refused";
                break;
            }
            std::error_code e2;
            const bool empty = fs::is_empty(work, e2);
            if (rc != 0 || empty)
            {
                std::string say = detail::tailOfLog(log);
                if (rc == 0 && empty)
                    say = "it unpacked nothing";
                out.tried.push_back(t.name + ": " + (say.empty() ? "failed" : say));
                continue;
            }
            const std::string bad = validateAndMove(work, dest, lim, safe, judge, dropped);
            out.tool = t.name;
            out.error = bad;
            fs::remove_all(work, ec);
            fs::remove(log, ec);
            return out;
        }
        fs::remove_all(work, ec);
        fs::remove(log, ec);
        if (out.error.empty() && !out.tried.empty())
        {
            std::string all;
            for (const std::string &s : out.tried)
                all += (all.empty() ? "" : "; ") + s;
            out.error = std::string(allFailedText()) + " (" + all + "). It may be damaged or password protected";
        }
        return out;
    }
}
