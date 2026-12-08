#include "phone_build.h"

#include "json.h"
#include "util/file_io.h"
#include "util/sha256.h"
#include "util/str.h"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <system_error>

#if defined(SA_MODS_ZLIB)
#include <zlib.h>
#endif
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace launcher::phonebuild
{
    namespace fs = std::filesystem;
    using sa_util::readFile;
    using sa_util::startsWith;

    namespace
    {
        const char *const kTermuxPrefix = "/data/data/com.termux/files/";

        // whole or not at all: the other process reads these while they are written
        bool replaceFile(const fs::path &path, const std::string &text)
        {
            std::error_code ec;
            const fs::path part = path.string() + ".part";
            if (!sa_util::writeFile(part, text))
                return false;
            fs::rename(part, path, ec);
            return !ec;
        }

        // status.txt, a line each. The app's notification reads the first four.
        struct Record
        {
            std::string state, stage;
            long long done = 0, total = 0;
            std::string code, detail;
            long long start = 0, seen = 0;       // the time spent counts from `start`; `seen` is the last write
            long long baseDone = 0, baseAt = 0;  // where the compile's pace is measured from (0: not yet)
        };

        Record readRecord(const fs::path &root)
        {
            Record r;
            std::istringstream in(readFile(root / "status.txt"));
            auto number = [&] {
                std::string line;
                std::getline(in, line);
                return std::strtoll(line.c_str(), nullptr, 10);
            };
            std::getline(in, r.state);
            std::getline(in, r.stage);
            r.done = number();
            r.total = number();
            std::getline(in, r.code);
            std::getline(in, r.detail);
            r.start = number();
            r.seen = number();
            r.baseDone = number();
            r.baseAt = number();
            return r;
        }

        // `start`: given when a run begins, else kept from the last write
        void putStatus(const fs::path &root, const std::string &state, const std::string &stage, long long done = 0, long long total = 0,
                 const std::string &code = {}, std::string detail = {}, long long start = 0)
        {
            std::replace(detail.begin(), detail.end(), '\n', ' ');
            const Record old = readRecord(root);
            const long long now = static_cast<long long>(std::time(nullptr));
            long long baseDone = 0, baseAt = 0;
            std::error_code ec;
            // a wait for the phone to cool is no part of the pace: measured anew afterwards
            if (stage == "compile" && done > 0 && !fs::exists(root / "work" / "pause", ec))
            {
                const bool kept = !start && old.stage == "compile" && old.baseAt > 0;
                baseDone = kept ? old.baseDone : done;
                baseAt = kept ? old.baseAt : now;
            }
            std::string text = state + "\n" + stage + "\n" + std::to_string(done) + "\n" + std::to_string(total) + "\n" + code + "\n" + detail + "\n";
            for (long long v : {start ? start : old.start, now, baseDone, baseAt})
                text += std::to_string(v) + "\n";
            replaceFile(root / "status.txt", text);
        }

        std::string sha256Of(const fs::path &path)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return {};
            sa_util::Sha256 sha;
            std::vector<char> buf(1 << 16);
            while (in)
            {
                in.read(buf.data(), std::streamsize(buf.size()));
                sha.update(reinterpret_cast<const uint8_t *>(buf.data()), size_t(in.gcount()));
            }
            return sha.hex();
        }

        bool gunzip(const fs::path &path, std::string &out)
        {
#if defined(SA_MODS_ZLIB)
            gzFile f = gzopen(path.string().c_str(), "rb");
            if (!f)
                return false;
            char buf[1 << 16];
            int n = 0;
            while ((n = gzread(f, buf, sizeof(buf))) > 0 && out.size() < (64u << 20))
                out.append(buf, size_t(n));
            gzclose(f);
            return n == 0;
#else
            out = readFile(path);
            return !out.empty();
#endif
        }

        // the member of a .deb (an `ar` archive) whose name starts with data.tar, copied to `out`
        bool debData(const fs::path &deb, const fs::path &out)
        {
            std::ifstream in(deb, std::ios::binary);
            char head[60];
            if (!in.read(head, 8) || std::memcmp(head, "!<arch>\n", 8) != 0)
                return false;
            while (in.read(head, 60))
            {
                const std::string name(head, 16);
                const uint64_t size = std::strtoull(std::string(head + 48, 10).c_str(), nullptr, 10);
                if (!startsWith(name, "data.tar"))
                {
                    in.seekg(std::streamoff(size + (size & 1)), std::ios::cur);
                    continue;
                }
                std::ofstream to(out, std::ios::binary | std::ios::trunc);
                std::vector<char> buf(1 << 16);
                for (uint64_t left = size; left;)
                {
                    const size_t n = size_t(std::min<uint64_t>(left, buf.size()));
                    if (!in.read(buf.data(), std::streamsize(n)) || !to.write(buf.data(), std::streamsize(n)))
                        return false;
                    left -= n;
                }
                return true;
            }
            return false;
        }

        // a relative path that stays below the folder it is joined to
        bool safe(const std::string &rel)
        {
            if (rel.empty() || rel[0] == '/')
                return false;
            for (const fs::path &part : fs::path(rel))
                if (part == "..")
                    return false;
            return true;
        }
    }

    std::map<std::string, Package> parseIndex(const std::string &text)
    {
        std::map<std::string, Package> out;
        Package p;
        std::istringstream in(text);
        std::string line;
        auto flush = [&] {
            if (!p.name.empty() && !p.file.empty())
                out[p.name] = p;
            p = {};
        };
        while (std::getline(in, line))
        {
            if (line.empty())
            {
                flush();
                continue;
            }
            const size_t colon = line.find(": ");
            if (colon == std::string::npos || line[0] == ' ')
                continue;
            const std::string key = line.substr(0, colon), value = line.substr(colon + 2);
            if (key == "Package")
                p.name = value;
            else if (key == "Version")
                p.version = value;
            else if (key == "Filename")
                p.file = value;
            else if (key == "SHA256")
                p.sha256 = value;
            else if (key == "Size")
                p.size = std::strtoull(value.c_str(), nullptr, 10);
            else if (key == "Depends")
            {
                std::istringstream list(value);
                std::string dep;
                while (std::getline(list, dep, ','))
                {
                    dep = dep.substr(0, dep.find_first_of("|("));
                    dep.erase(std::remove(dep.begin(), dep.end(), ' '), dep.end());
                    if (!dep.empty())
                        p.depends.push_back(dep);
                }
            }
        }
        flush();
        return out;
    }

    std::string chooseTools(const std::map<std::string, Package> &index, std::vector<Package> &out)
    {
        std::vector<std::string> todo{"python", "lld", "clang"};
        std::set<std::string> seen{"ndk-sysroot", "libcompiler-rt"}; // a second sysroot: the headers come with the app
        std::set<std::string> versions;
        out.clear();
        while (!todo.empty())
        {
            const std::string name = todo.back();
            todo.pop_back();
            if (!seen.insert(name).second)
                continue;
            const auto it = index.find(name);
            if (it == index.end() || !safe(it->second.file) || it->second.sha256.size() != 64)
                return "index";
            out.push_back(it->second);
            if (name == "clang" || name == "lld" || name == "libllvm")
                versions.insert(it->second.version);
            todo.insert(todo.end(), it->second.depends.rbegin(), it->second.depends.rend());
        }
        return versions.size() > 1 ? "updating" : "";
    }

    std::string wantedTool(const std::string &name, bool link)
    {
        std::string rel = name;
        if (startsWith(rel, "./"))
            rel.erase(0, 2);
        if (!rel.empty() && rel[0] == '/')
            rel.erase(0, 1);
        if (!startsWith(rel, "data/data/com.termux/files/usr/"))
            return {};
        rel.erase(0, std::strlen("data/data/com.termux/files/"));
        std::vector<std::string> parts;
        for (const fs::path &p : fs::path(rel))
            parts.push_back(p.string());
        if (parts.size() < 3 || rel.find("__pycache__") != std::string::npos)
            return {};
        const std::string &file = parts.back();
        auto numbered = [&](const char *prefix) {
            const size_t n = std::strlen(prefix);
            return file.size() > n && startsWith(file, prefix) && file.find_first_not_of("0123456789", n) == std::string::npos;
        };
        if (parts[1] == "bin")
            return file == "lld" || (link && file == "ld.lld") || numbered("clang-") || numbered("python3.") ? rel : std::string();
        if (parts[1] != "lib")
            return {};
        if (parts.size() == 3)
            return file.find(".so") != std::string::npos ? rel : std::string();
        if (parts[2] == "clang")
            return rel.find("/include/") != std::string::npos ? rel : std::string();
        if (!startsWith(parts[2], "python3"))
            return {};
        static const std::set<std::string> kLeftOut{"test", "idlelib", "tkinter", "ensurepip", "site-packages", "turtledemo"};
        return kLeftOut.count(parts[3]) || startsWith(parts[3], "config-") ? std::string() : rel;
    }

    bool untar(const fs::path &tar, const fs::path &dest, const std::function<std::string(const std::string &, bool)> &keep,
               const std::function<std::string(const std::string &)> &target)
    {
        std::ifstream in(tar, std::ios::binary);
        if (!in)
            return false;
        std::error_code ec;
        std::string longName, longLink;
        char h[512];
        std::vector<char> buf(1 << 16);
        auto field = [&](size_t at, size_t n) { return std::string(h + at, strnlen(h + at, n)); };
        while (in.read(h, 512))
        {
            if (!h[0])
                return true; // the end blocks
            const uint64_t size = std::strtoull(field(124, 12).c_str(), nullptr, 8);
            const uint64_t padded = (size + 511) & ~uint64_t(511);
            const char type = h[156];
            if (type == 'L' || type == 'K' || type == 'x')
            {
                if (size > (1u << 20))
                    return false;
                std::string data(size_t(padded), '\0');
                if (!in.read(data.data(), std::streamsize(padded)))
                    return false;
                data.resize(size_t(size));
                if (type != 'x')
                    (type == 'L' ? longName : longLink) = data.c_str();
                else // pax records: "<length> key=value\n"
                    for (size_t p = 0; p < data.size();)
                    {
                        const size_t n = std::strtoul(data.c_str() + p, nullptr, 10), space = data.find(' ', p);
                        if (n == 0 || space == std::string::npos || p + n > data.size())
                            break;
                        const std::string record = data.substr(space + 1, p + n - space - 2);
                        if (startsWith(record, "path="))
                            longName = record.substr(5);
                        if (startsWith(record, "linkpath="))
                            longLink = record.substr(9);
                        p += n;
                    }
                continue;
            }
            std::string name = longName, link = longLink;
            if (name.empty())
            {
                const std::string prefix = std::memcmp(h + 257, "ustar\0", 6) == 0 ? field(345, 155) : std::string();
                name = prefix.empty() ? field(0, 100) : prefix + "/" + field(0, 100);
            }
            if (link.empty())
                link = field(157, 100);
            longName.clear();
            longLink.clear();
            const bool symbolic = type == '2', regular = type == '0' || type == '\0';
            const std::string rel = symbolic || regular ? keep(name, symbolic) : std::string();
            const bool wanted = !rel.empty() && safe(rel);
            const fs::path to = dest / rel;
            if (wanted)
            {
                fs::create_directories(to.parent_path(), ec);
                // a folder that is a link could lead outside
                const std::string base = fs::weakly_canonical(dest, ec).string(), parent = fs::weakly_canonical(to.parent_path(), ec).string();
                if (parent.compare(0, base.size(), base) != 0)
                    return false;
                fs::remove(to, ec);
            }
            if (symbolic && wanted)
            {
                const std::string where = target(link);
                const fs::path end = where.empty() || where[0] == '/' ? fs::path(where) : to.parent_path() / where;
                const std::string inside = end.lexically_normal().string(), base = dest.lexically_normal().string();
                if (!where.empty() && inside.compare(0, base.size(), base) == 0)
                    fs::create_symlink(where, to, ec);
            }
            std::ofstream out;
            if (regular && wanted)
                out.open(to, std::ios::binary | std::ios::trunc);
            for (uint64_t left = padded, data = size; left;)
            {
                const size_t n = size_t(std::min<uint64_t>(left, buf.size()));
                if (!in.read(buf.data(), std::streamsize(n)))
                    return false;
                const size_t use = size_t(std::min<uint64_t>(data, n));
                if (out.is_open() && !out.write(buf.data(), std::streamsize(use)))
                    return false;
                data -= use;
                left -= n;
            }
            if (out.is_open())
            {
                out.close();
                if (!out)
                    return false;
#ifndef _WIN32
                // the file's own time: the recompiler's tools redo their work when an input looks newer than what it made
                const time_t made = time_t(std::strtoull(field(136, 12).c_str(), nullptr, 8));
                const timespec times[2] = {{made, 0}, {made, 0}};
                utimensat(AT_FDCWD, to.c_str(), times, 0);
#endif
                // a program stays one: clang only accepts a linker marked as runnable
                if (std::strtoul(field(100, 8).c_str(), nullptr, 8) & 0100)
                    fs::permissions(to, fs::perms::owner_exec, fs::perm_options::add, ec);
            }
        }
        return true;
    }

    namespace
    {
        // the newest `prefix<number>` file of tools/usr/bin, e.g. clang-21 or python3.14
        std::string numberedTool(const fs::path &root, const char *prefix)
        {
            std::error_code ec;
            std::string best;
            long long number = -1;
            const size_t n = std::strlen(prefix);
            for (const auto &e : fs::directory_iterator(root / "tools" / "usr" / "bin", ec))
            {
                const std::string name = e.path().filename().string();
                if (name.size() > n && startsWith(name, prefix) && name.find_first_not_of("0123456789", n) == std::string::npos &&
                    std::strtoll(name.c_str() + n, nullptr, 10) > number)
                    number = std::strtoll(name.c_str() + n, nullptr, 10), best = e.path().string();
            }
            return best;
        }

        bool toolsThere(const fs::path &root)
        {
            std::error_code ec;
            return fs::exists(root / "tools" / "ok", ec);
        }

        // "" or why not (a status code)
        std::string getTools(const Job &job, const Hooks &hooks)
        {
            std::error_code ec;
            const fs::path root = job.root, down = root / "download";
            fs::create_directories(down, ec);
            std::vector<Package> want;
            auto readIndex = [&]() -> std::string {
                const fs::path file = down / "Packages.gz";
                fs::remove(file, ec);
                std::string text;
                if (hooks.fetch(job.source + kIndex, file) != 200)
                    return "network";
                if (!gunzip(file, text))
                    return "index";
                return chooseTools(parseIndex(text), want);
            };
            putStatus(root, "tools", "download");
            std::string why = readIndex();
            if (!why.empty())
                return why;
            bool again = false;
            for (size_t i = 0; i < want.size();)
            {
                uint64_t total = 0, done = 0;
                for (size_t k = 0; k < want.size(); ++k)
                    total += want[k].size, done += k < i ? want[k].size : 0;
                if (total > kMaxDownload)
                    return "index";
                putStatus(root, "tools", "download", (long long)done, (long long)total);
                const Package &p = want[i];
                const fs::path file = down / (p.sha256 + ".deb"); // by checksum: an updated package is another file
                if (sha256Of(file) == p.sha256)
                {
                    ++i;
                    continue;
                }
                const fs::path part = file.string() + ".part";
                const int code = hooks.fetch(job.source + p.file, part);
                if (code == 404 && !again) // replaced since the index was read: ask once more
                {
                    again = true;
                    why = readIndex();
                    if (!why.empty())
                        return why;
                    i = 0;
                    continue;
                }
                if (code != 200)
                    return "network";
                if (sha256Of(part) != p.sha256)
                {
                    fs::remove(part, ec);
                    return "download";
                }
                fs::rename(part, file, ec);
                ++i;
            }
            const fs::path tools = root / "tools";
            fs::remove_all(tools, ec);
            fs::remove_all(root / "work", ec); // objects of another compiler
            const std::string prefix = (tools / "usr").string() + "/";
            auto target = [&](const std::string &t) {
                if (startsWith(t, (std::string(kTermuxPrefix) + "usr/").c_str()))
                    return prefix + t.substr(std::strlen(kTermuxPrefix) + 4);
                return startsWith(t, "/") ? std::string() : t;
            };
            for (size_t i = 0; i < want.size(); ++i)
            {
                putStatus(root, "tools", "unpack", (long long)i, (long long)want.size());
                const fs::path packed = down / "data.tar.xz", plain = down / "data.tar";
                if (!debData(down / (want[i].sha256 + ".deb"), packed) || !hooks.unxz(packed, plain) || !untar(plain, tools, wantedTool, target))
                    return "unpack";
                fs::remove(packed, ec);
                fs::remove(plain, ec);
            }
            if (numberedTool(root, "clang-").empty() || numberedTool(root, "python3.").empty() || !fs::exists(tools / "usr" / "bin" / "lld", ec))
                return "unpack";
            replaceFile(tools / "ok", "");
            fs::remove_all(down, ec);
            return {};
        }

        // the app's headers, scripts and sysroot; objects made against another version of them are dropped
        bool unpackKit(const Job &job)
        {
            std::error_code ec;
            for (const char *name : {"kit", "sysroot"})
                fs::remove_all(job.root / name, ec);
            if (!untar(job.kit, job.root, [](const std::string &name, bool link) { return link ? std::string() : name; },
                       [](const std::string &) { return std::string(); }))
                return false;
            const std::string now = readFile(job.root / "kit" / "kit.json");
            if (now.empty())
                return false;
            if (readFile(job.root / "work" / "kit.json") != now)
            {
                fs::remove_all(job.root / "work" / "obj", ec);
                fs::remove(job.root / "work" / "pch.hxx.pch.ok", ec);
                fs::create_directories(job.root / "work", ec);
                replaceFile(job.root / "work" / "kit.json", now);
            }
            return true;
        }

#ifndef _WIN32 // only runBuild below reads them
        // the build's own lines: "SA_PACK {json}"
        void follow(const std::string &line, const fs::path &root)
        {
            if (!startsWith(line, "SA_PACK "))
                return;
            bool ok = false;
            const Json e = Json::parse(line.substr(8), &ok);
            if (ok && e["stage"].str() != "done")
                putStatus(root, "building", e["stage"].str(), (long long)e["done"].num(0), (long long)e["total"].num(0));
        }
#endif

        bool runBuild(const Job &job, std::string &detail)
        {
#ifdef _WIN32
            (void)job;
            detail = "not on this system";
            return false;
#else
            std::error_code ec;
            const fs::path root = job.root, usr = root / "tools" / "usr", work = root / "work";
            fs::create_directories(root / "tmp", ec);
            fs::remove(work / "pause", ec);
            const std::string clang = numberedTool(root, "clang-"), python = numberedTool(root, "python3.");
            const std::string through = job.linker.empty() ? std::string() : job.linker + " ";
            const std::string major = clang.substr(clang.rfind('-') + 1);
            std::vector<std::string> argv;
            if (!job.linker.empty())
                argv.push_back(job.linker);
            for (const std::string &a : {python, (root / "kit" / "tools" / "device_pack.py").string(), std::string("build"),
                                         std::string("--iso"), std::string("/proc/self/fd/0"), std::string("--work"), work.string(),
                                         std::string("--out"), packFile(root).string(), std::string("--recomp"), job.programs + "/libps2recomp.so",
                                         std::string("--analyzer"), job.programs + "/libps2analyzer.so", std::string("--libmain"),
                                         job.programs + "/libmain.so", std::string("--builtins"), (root / "kit" / "builtins").string(),
                                         std::string("--cxx"),
                                         through + clang + " --driver-mode=g++ -resource-dir " + (usr / "lib" / "clang" / major).string() +
                                             " --sysroot=" + (root / "sysroot").string() + " -B" + (usr / "bin").string(),
                                         std::string("--lld"), through + (usr / "bin" / "lld").string() + " -flavor gnu"})
                argv.push_back(a);
            const std::vector<std::pair<const char *, std::string>> env{
                {"LD_LIBRARY_PATH", (usr / "lib").string()}, {"PYTHONHOME", usr.string()}, {"PYTHONDONTWRITEBYTECODE", "1"},
                {"TMPDIR", (root / "tmp").string()},         {"HOME", (root / "tmp").string()}, {"SA_EXEC_LINKER", job.linker}};
            int out[2];
            if (pipe(out) != 0)
            {
                detail = "no pipe";
                return false;
            }
            const pid_t pid = fork();
            if (pid == 0)
            {
                if (job.disc >= 0)
                    dup2(job.disc, 0);
                dup2(out[1], 1);
                dup2(out[1], 2);
                close(out[0]);
                close(out[1]);
                for (const auto &[name, value] : env)
                    setenv(name, value.c_str(), 1);
                std::vector<char *> args;
                for (std::string &a : argv)
                    args.push_back(a.data());
                args.push_back(nullptr);
                execv(args[0], args.data());
                _exit(127);
            }
            close(out[1]);
            std::ofstream log(root / "build.log", std::ios::binary | std::ios::trunc);
            std::string line;
            char buf[4096];
            ssize_t n = 0;
            while (pid > 0 && (n = ::read(out[0], buf, sizeof(buf))) > 0)
            {
                log.write(buf, n);
                log.flush();
                for (ssize_t i = 0; i < n; ++i)
                {
                    if (buf[i] != '\n')
                    {
                        line.push_back(buf[i]);
                        continue;
                    }
                    follow(line, root);
                    if (!startsWith(line, "SA_PACK ") && !line.empty())
                        detail = line; // the last thing it said, for a failure
                    line.clear();
                }
            }
            close(out[0]);
            int status = 0;
            if (pid < 0 || waitpid(pid, &status, 0) != pid)
                return false;
            return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
        }
    }

    bool run(const Job &job, const Hooks &hooks)
    {
        std::error_code ec;
        fs::create_directories(job.root, ec);
        auto failed = [&](const std::string &code, const std::string &detail = {}) {
            const Record at = readRecord(job.root); // where it stopped, for the screen's list
            putStatus(job.root, "failed", at.stage, at.done, at.total, code, detail);
            return false;
        };
        fs::remove(packFile(job.root), ec);
        fs::remove(job.root / "stopped_by_user", ec);
        // a continued build adds to the time already spent
        const Record last = readRecord(job.root);
        const long long spent = last.state != "done" && last.start > 0 ? std::max(0ll, last.seen - last.start) : 0;
        const bool have = toolsThere(job.root);
        putStatus(job.root, have ? "building" : "tools", have ? "disc" : "download", 0, 0, {}, {}, static_cast<long long>(std::time(nullptr)) - spent);
        const fs::space_info space = fs::space(job.root, ec);
        if (!ec && space.available + (fs::exists(job.root / "work" / "generated", ec) ? kNeedFree / 2 : 0) < kNeedFree)
            return failed("space");
        if (!toolsThere(job.root))
        {
            const std::string why = getTools(job, hooks);
            if (!why.empty())
                return failed(why);
        }
        putStatus(job.root, "building", "disc");
        if (!unpackKit(job))
            return failed("kit");
        std::string detail;
        if (!runBuild(job, detail) || !fs::exists(packFile(job.root), ec))
            return failed("build", detail);
        putStatus(job.root, "done", "");
        return true;
    }

    fs::path packFile(const fs::path &root) { return root / "work" / "phone.sapack"; }

    Status buildState(const fs::path &root, bool serviceRunning, long long now)
    {
        const Record r = readRecord(root);
        Status s;
        s.state = r.state;
        s.stage = r.stage;
        s.done = r.done;
        s.total = r.total;
        s.code = r.code;
        s.detail = r.detail;
        s.tools = toolsThere(root);
        std::error_code ec;
        const bool live = (s.state == "tools" || s.state == "building") && serviceRunning;
        if ((s.state == "tools" || s.state == "building") && !serviceRunning)
        {
            s.state = "stopped";
            s.code = fs::exists(root / "stopped_by_user", ec) ? "user" : "";
        }
        s.hot = s.state == "building" && fs::exists(root / "work" / "pause", ec);
        if (!now)
            now = static_cast<long long>(std::time(nullptr));
        if (r.start > 0)
            s.elapsed = std::max(0ll, (live ? now : r.seen) - r.start);
        // a guess only from a tenth of the compile, 20 units and a minute and a half at least
        const long long made = r.done - r.baseDone, span = r.seen - r.baseAt;
        if (live && !s.hot && r.stage == "compile" && r.baseAt > 0 && span >= 90 && made >= std::max(20ll, r.total / 10))
            s.left = std::max(0ll, (r.total - r.done) * span / made - (now - r.seen));
        return s;
    }

    int stageIndex(const Status &s)
    {
        if (s.stage == "download" || s.stage == "unpack")
            return 0;
        if (s.stage == "recompile")
            return 2;
        if (s.stage == "headers" || s.stage == "compile")
            return 3;
        if (s.stage == "link")
            return 4;
        return s.stage == "disc" || s.tools ? 1 : 0;
    }

    void markStopped(const fs::path &root) { replaceFile(root / "stopped_by_user", ""); }

    void clearWork(const fs::path &root)
    {
        std::error_code ec;
        for (const char *name : {"work", "kit", "sysroot", "tmp"})
            fs::remove_all(root / name, ec);
        for (const char *name : {"status.txt", "build.log", "stopped_by_user"})
            fs::remove(root / name, ec);
    }

    namespace
    {
        Control g_control;
    }
    void setControl(Control control) { g_control = std::move(control); }
    const Control *control() { return g_control.available && g_control.available() ? &g_control : nullptr; }
}
