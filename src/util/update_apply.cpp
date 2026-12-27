// [sa] [bully] [stories] See update_apply.h.
#include "util/update_apply.h"
#include "util/sha256.h" // SHA-256: the one copy (docs/HELPERS.md)
#include "util/str.h"    // lower / startsWith: the shared string helpers

#include "platform/touch/touch_json.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>

namespace update
{
    namespace fs = std::filesystem;
    namespace J = touch::json;

    namespace
    {
        using sa_util::lower;

        std::string trimText(const std::string &s)
        {
            size_t a = 0, b = s.size();
            while (a < b && std::isspace((unsigned char)s[a]))
                ++a;
            while (b > a && std::isspace((unsigned char)s[b - 1]))
                --b;
            return s.substr(a, b - a);
        }

        bool isHex64(const std::string &s)
        {
            if (s.size() != 64)
                return false;
            return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
        }

        // the host and path of an https URL ("" host: not https or not plain)
        bool splitHttps(const std::string &url, std::string &host, std::string &path)
        {
            static const std::string scheme = "https://";
            if (url.compare(0, scheme.size(), scheme) != 0)
                return false;
            if (url.find_first_of(" \t\r\n\"'<>\\") != std::string::npos)
                return false;
            const size_t slash = url.find('/', scheme.size());
            host = lower(url.substr(scheme.size(), slash == std::string::npos ? std::string::npos : slash - scheme.size()));
            path = slash == std::string::npos ? "/" : url.substr(slash);
            if (host.empty() || host.find_first_of("@:") != std::string::npos)
                return false; // no user name, no port
            if (path.find("..") != std::string::npos)
                return false;
            return true;
        }

        using sa_util::startsWith;

        std::string norm(std::string rel)
        {
            std::replace(rel.begin(), rel.end(), '\\', '/');
            while (startsWith(rel, "./"))
                rel.erase(0, 2);
            while (!rel.empty() && rel.back() == '/')
                rel.pop_back();
            return rel;
        }

        std::string joinRel(const std::string &dir, const std::string &name) { return dir.empty() ? name : dir + "/" + name; }

        bool isDirNoFollow(const fs::path &p)
        {
            std::error_code ec;
            const fs::file_status st = fs::symlink_status(p, ec);
            return !ec && st.type() == fs::file_type::directory;
        }

        bool existsNoFollow(const fs::path &p)
        {
            std::error_code ec;
            const fs::file_status st = fs::symlink_status(p, ec);
            return !ec && st.type() != fs::file_type::not_found;
        }

        bool movePath(const fs::path &from, const fs::path &to, std::string &error)
        {
            std::error_code ec;
            fs::create_directories(to.parent_path(), ec);
            if (ec)
            {
                error = "cannot create " + to.parent_path().string() + ": " + ec.message();
                return false;
            }
            fs::rename(from, to, ec);
            if (!ec)
                return true;
            // A journal can recover a rename. A partial copy or source deletion
            // across a mount point has no equivalent recovery guarantee.
            error = "cannot move " + from.string() + ": " + ec.message();
            return false;
        }

        // removes the empty folders under (and including) `dir`; anything with a file in it stays
        void removeEmptyFolders(const fs::path &dir)
        {
            std::error_code ec;
            std::vector<fs::path> dirs;
            for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_directory(ec) && !it->is_symlink(ec))
                    dirs.push_back(it->path());
            std::sort(dirs.begin(), dirs.end(), [](const fs::path &a, const fs::path &b) { return a.string().size() > b.string().size(); });
            for (const fs::path &d : dirs)
                fs::remove(d, ec);
            fs::remove(dir, ec);
        }

        bool atOrBelowUpdatePath(const std::string &path, const std::string &parent)
        {
            return path == parent || startsWith(path, parent + "/");
        }

        bool addPlayerPath(Plan &plan, const fs::path &root, const fs::path &path)
        {
            const fs::path relative = path.lexically_relative(root);
            if (relative.empty() || *relative.begin() == "..")
                return true;
            if (relative == ".")
            {
                plan.error = "a player data or build folder is the source folder itself";
                return false;
            }
            const std::string rel = lower(norm(relative.generic_string()));
            if (std::find(plan.localRoots.begin(), plan.localRoots.end(), rel) == plan.localRoots.end())
                plan.localRoots.push_back(rel);
            return true;
        }

        bool collectPlayerPaths(Plan &plan, const fs::path &install, const std::vector<fs::path> &paths)
        {
            if (paths.empty())
                return true;
            std::error_code ec;
            const auto absoluteRoot = fs::absolute(install, ec).lexically_normal();
            if (ec)
            {
                plan.error = "cannot resolve the install folder: " + ec.message();
                return false;
            }
            const auto realRoot = fs::weakly_canonical(absoluteRoot, ec);
            if (ec)
            {
                plan.error = "cannot resolve the install folder: " + ec.message();
                return false;
            }
            for (const auto &path : paths)
            {
                if (path.empty())
                    continue;
                const auto absolute = fs::absolute(path, ec).lexically_normal();
                if (ec)
                {
                    plan.error = "cannot resolve a player folder: " + ec.message();
                    return false;
                }
                const auto real = fs::weakly_canonical(absolute, ec);
                if (ec)
                {
                    plan.error = "cannot resolve a player folder: " + ec.message();
                    return false;
                }
                if (!addPlayerPath(plan, absoluteRoot, absolute) || !addPlayerPath(plan, realRoot, real))
                    return false;
            }
            return true;
        }

        bool holdsProtected(const fs::path &tree, const fs::path &folder)
        {
            std::error_code ec;
            for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
            {
                const std::string r = it->path().lexically_relative(tree).generic_string();
                if (protectedPath(r))
                    return true;
            }
            return bool(ec); // do not treat uninspected contents as replaceable
        }

        struct Merger
        {
            fs::path install, staged;
            Plan plan;
            std::vector<Op> parks, installs;

            void merge(const std::string &rel)
            {
                if (!plan.error.empty())
                    return;
                std::set<std::string> names;
                for (const fs::path &tree : {install, staged})
                {
                    const fs::path folder = rel.empty() ? tree : tree / rel;
                    if (!isDirNoFollow(folder))
                        continue;
                    std::error_code ec;
                    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
                        names.insert(it->path().filename().string());
                    if (ec)
                    {
                        plan.error = "cannot inspect " + folder.string() + ": " + ec.message();
                        return;
                    }
                }
                for (const std::string &name : names)
                {
                    const std::string r = joinRel(rel, name);
                    const std::string folded = lower(norm(r));
                    const bool inNew = existsNoFollow(staged / r);
                    const bool local = std::any_of(plan.localRoots.begin(), plan.localRoots.end(),
                                                   [&](const std::string &path) { return atOrBelowUpdatePath(folded, path); });
                    if (protectedPath(r) || local)
                    {
                        if (inNew)
                            plan.skippedNew.push_back(r);
                        continue;
                    }
                    const bool inOld = existsNoFollow(install / r);
                    const bool oldDir = inOld && isDirNoFollow(install / r);
                    const bool newDir = inNew && isDirNoFollow(staged / r);
                    const bool localBelow = std::any_of(plan.localRoots.begin(), plan.localRoots.end(),
                                                        [&](const std::string &path) { return atOrBelowUpdatePath(path, folded); });
                    if (localBelow || (oldDir && holdsProtected(install, install / r)) ||
                        (newDir && holdsProtected(staged, staged / r)))
                    {
                        // A file or link at the parent cannot replace a directory
                        // containing protected paths. Keep the old entry on conflict.
                        if ((inOld && !oldDir) || (inNew && !newDir))
                        {
                            if (inNew)
                                plan.skippedNew.push_back(r);
                            continue;
                        }
                        merge(r);
                        continue;
                    }
                    if (inOld)
                        parks.push_back({Op::Park, r});
                    if (inNew)
                        installs.push_back({Op::Install, r});
                }
            }
        };

        // Record the complete parked tree, including file contents. A directory
        // in the swap plan can later acquire files belonging to the player.
        bool backupFingerprint(const fs::path &prev, std::string &digest)
        {
            std::error_code ec;
            std::vector<std::string> entries;
            for (fs::recursive_directory_iterator it(prev, ec), end; !ec && it != end; it.increment(ec))
            {
                const std::string rel = it->path().lexically_relative(prev).generic_string();
                if (rel == kJournalFile)
                    continue;
                const auto status = it->symlink_status(ec);
                if (ec)
                    return false;
                std::string value;
                if (fs::is_directory(status))
                    value = "d";
                else if (fs::is_regular_file(status))
                {
                    if (!sha256File(it->path(), value))
                        return false;
                    value = "f" + value;
                }
                else if (fs::is_symlink(status))
                {
                    const auto target = fs::read_symlink(it->path(), ec);
                    if (ec)
                        return false;
                    value = "l" + target.generic_string();
                }
                else
                    return false;
                entries.push_back(std::to_string(rel.size()) + ":" + rel + std::to_string(value.size()) + ":" + value);
            }
            if (ec)
                return false;
            std::sort(entries.begin(), entries.end());
            sa_util::Sha256 hash;
            for (const auto &entry : entries)
                hash.update(reinterpret_cast<const uint8_t *>(entry.data()), entry.size());
            digest = hash.hex();
            return true;
        }

        bool writeJournal(const fs::path &prev, const Plan &plan, const std::string &from, const std::string &to, const std::string &state)
        {
            J::Value v = J::Value::makeObject();
            v.set("from", J::Value::makeString(from));
            v.set("to", J::Value::makeString(to));
            v.set("state", J::Value::makeString(state));
            J::Value parked = J::Value::makeArray(), installed = J::Value::makeArray();
            for (const Op &op : plan.ops)
                (op.kind == Op::Park ? parked : installed).arr.push_back(J::Value::makeString(op.rel));
            v.set("parked", parked);
            v.set("installed", installed);
            if (state == "swapped")
            {
                std::string fingerprint;
                if (!backupFingerprint(prev, fingerprint))
                    return false;
                v.set("backup_sha256", J::Value::makeString(fingerprint));
            }
            std::error_code ec;
            fs::create_directories(prev, ec);
            if (ec)
                return false;
            const fs::path pending = prev / (std::string(kJournalFile) + ".tmp");
            std::ofstream out(pending, std::ios::binary | std::ios::trunc);
            out << J::write(v) << "\n";
            out.close();
            if (out)
            {
                fs::rename(pending, prev / kJournalFile, ec);
                if (!ec)
                    return true;
            }
            fs::remove(pending, ec);
            return false;
        }

        bool readJournal(const fs::path &prev, std::vector<std::string> &parked, std::vector<std::string> &installed, std::string &from,
                         std::string *state = nullptr, std::string *fingerprint = nullptr)
        {
            std::error_code ec;
            if (!isDirNoFollow(prev) || !fs::is_regular_file(fs::symlink_status(prev / kJournalFile, ec)) || ec)
                return false;
            std::ifstream in(prev / kJournalFile, std::ios::binary);
            std::stringstream ss;
            ss << in.rdbuf();
            J::Value v;
            std::string err;
            if (!in || !J::parse(ss.str(), v, err) || !v.isObject())
                return false;
            const std::string swapState = v.string("state");
            if (swapState != "swapping" && swapState != "swapped")
                return false;
            auto readPaths = [&](const char *key, std::vector<std::string> &paths) {
                const J::Value *a = v.find(key);
                if (!a || !a->isArray())
                    return false;
                for (const J::Value &entry : a->arr)
                {
                    const std::string rel = entry.str;
                    if (rel.empty() || rel != norm(rel) || rel.find_first_of(":\\") != std::string::npos ||
                        rel.find('\0') != std::string::npos || rel.front() == '/' || protectedPath(rel) || rel == kJournalFile)
                        return false;
                    for (const fs::path &part : fs::path(rel))
                        if (part == "." || part == "..")
                            return false;
                    paths.push_back(rel);
                }
                return true;
            };
            if (!readPaths("parked", parked) || !readPaths("installed", installed) || installed.empty())
                return false;
            from = v.string("from");
            if (state)
                *state = swapState;
            if (fingerprint)
                *fingerprint = v.string("backup_sha256");
            return true;
        }
    }

    // ---- the hash ----------------------------------------------------------------------------------------------------
    bool sha256File(const fs::path &file, std::string &hex)
    {
        std::ifstream in(file, std::ios::binary);
        if (!in)
            return false;
        sa_util::Sha256 s;
        std::vector<uint8_t> buffer(1 << 16);
        while (in)
        {
            in.read((char *)buffer.data(), (std::streamsize)buffer.size());
            const std::streamsize n = in.gcount();
            if (n > 0)
                s.update(buffer.data(), (size_t)n);
        }
        if (in.bad())
            return false;
        hex = s.hex();
        return true;
    }

    std::string hashFromNotes(const std::string &markdown, const std::string &fileName)
    {
        std::istringstream in(markdown);
        std::string line, unnamed; // a line that names nothing: the tarball's, unless another line says it is the source's
        while (std::getline(in, line))
        {
            std::string t = trimText(line);
            bool source = false;
            size_t i = 0;
            while (i < t.size() && (t[i] == '-' || t[i] == '*' || t[i] == '>' || t[i] == '`' || t[i] == '#' || t[i] == '+' || t[i] == ' '))
                ++i;
            t = t.substr(i);
            if (lower(t.substr(0, 6)) != "sha256")
                continue;
            t = t.substr(6);
            if (!t.empty() && t[0] == '*')
                t.erase(0, t.find_first_not_of('*')); // **sha256**:
            t = trimText(t);
            if (!t.empty() && t[0] == '(') // sha256 (source tarball): ...
            {
                const size_t close = t.find(')');
                if (close == std::string::npos)
                    continue;
                source = lower(t.substr(1, 6)) == "source";
                t = trimText(t.substr(close + 1));
            }
            t.erase(0, t.find_first_not_of("*"));
            if (t.empty() || (t[0] != ':' && t[0] != '='))
                continue;
            t = trimText(t.substr(1));
            std::istringstream words(t);
            std::string hex, name;
            words >> hex >> name;
            auto strip = [](std::string s) {
                s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return c == '`' || c == '*' || c == '[' || c == ']' || c == '(' || c == ')'; }), s.end());
                return s;
            };
            hex = lower(strip(hex)), name = strip(name);
            if (!isHex64(hex))
                continue;
            if (name == "source" || (name.empty() && source && fileName.empty()) || (!name.empty() && name == fileName))
                return hex;
            if (name.empty() && fileName.empty() && unnamed.empty())
                unnamed = hex;
        }
        // the same digest with a file's name in another line ("<hex>  Game-1.0-android.apk"): that file's, not the tarball's
        for (std::istringstream again(markdown); !unnamed.empty() && std::getline(again, line);)
            if (const size_t at = lower(line).find(unnamed); at != std::string::npos)
            {
                std::istringstream rest(line.substr(at + unnamed.size()));
                std::string name;
                rest >> name;
                if (name.find('.') != std::string::npos && name.find(".tar.gz") == std::string::npos)
                    unnamed.clear();
            }
        return unnamed;
    }

    std::string hashFromSidecar(const std::string &text)
    {
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line))
        {
            if (trimText(line).empty())
                continue;
            std::istringstream words(line);
            std::string w;
            while (words >> w)
            {
                w.erase(std::remove_if(w.begin(), w.end(), [](char c) { return c == '*' || c == '`' || c == '='; }), w.end());
                if (isHex64(w))
                    return lower(w);
            }
            return ""; // only the first line counts
        }
        return "";
    }

    const Asset *sidecarAsset(const Release &r)
    {
        const Asset *only = nullptr, *named = nullptr;
        int count = 0;
        for (const Asset &a : r.assets)
        {
            const std::string n = lower(a.name);
            if (n.size() < 8 || n.compare(n.size() - 7, 7, ".sha256") != 0 || !downloadUrlAllowed(a.url))
                continue;
            const std::string of = n.substr(0, n.size() - 7); // another file of this release (a .zip): its checksum, not the tarball's
            if (!sa_util::endsWith(of, ".tar.gz") &&
                std::any_of(r.assets.begin(), r.assets.end(), [&](const Asset &b) { return lower(b.name) == of; }))
                continue;
            ++count, only = &a;
            if (n.find("source") != std::string::npos || n.find("tarball") != std::string::npos)
                named = &a;
        }
        return named ? named : (count == 1 ? only : nullptr);
    }

    HashCheck checkHash(const std::string &expected, const std::string &actual)
    {
        if (expected.empty())
            return HashCheck::Unlisted;
        return lower(expected) == lower(actual) && isHex64(lower(actual)) ? HashCheck::Match : HashCheck::Mismatch;
    }

    bool validArchiveDigest(const std::string &sha256)
    {
        return isHex64(sha256);
    }

    bool matchesArchive(const fs::path &file, uintmax_t bytes, const std::string &sha256)
    {
        std::error_code ec;
        if (!bytes || !validArchiveDigest(sha256) || !fs::is_regular_file(fs::symlink_status(file, ec)) ||
            ec || fs::file_size(file, ec) != bytes || ec)
            return false;
        std::string actual;
        return sha256File(file, actual) && checkHash(sha256, actual) == HashCheck::Match;
    }

    // ---- where from --------------------------------------------------------------------------------------------------
    std::string tarballUrl(const std::string &ref, const std::string &repo)
    {
        if (ref.empty() || ref.size() > 100 || ref[0] == '-' || ref[0] == '.' || ref.find("..") != std::string::npos)
            return "";
        for (char c : ref)
            if (!(std::isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-'))
                return "";
        return apiOrigin() + "/repos/" + repoSlug(repo) + "/tarball/" + ref;
    }

    bool downloadUrlAllowed(const std::string &url, const std::string &repo)
    {
        if (testApiActive() && startsWith(url, apiOrigin() + "/") && url.find_first_of(" \t\r\n\"'<>\\") == std::string::npos &&
            url.find("..") == std::string::npos)
            return true; // tests: the loopback server that plays GitHub
        std::string host, path;
        if (!splitHttps(url, host, path))
            return false;
        const std::string slug = lower(repoSlug(repo));
        const std::string p = lower(path);
        if (host == "api.github.com")
            return startsWith(p, "/repos/" + slug + "/");
        if (host == "github.com" || host == "codeload.github.com")
            return startsWith(p, "/" + slug + "/");
        return false;
    }

    bool redirectTargetAllowed(const std::string &url)
    {
        if (testApiActive() && startsWith(url, apiOrigin() + "/") && url.find_first_of(" \t\r\n\"'<>\\") == std::string::npos)
            return true;
        std::string host, path;
        if (!splitHttps(url, host, path))
            return false;
        if (host == "github.com" || host == "codeload.github.com" || host == "api.github.com")
            return true;
        const std::string suffix = ".githubusercontent.com";
        return host.size() > suffix.size() && host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    namespace
    {
        // the last response block of curl -D output (redirects print one block each)
        std::vector<std::string> lastBlock(const std::string &headers)
        {
            std::vector<std::string> block;
            std::istringstream in(headers);
            std::string line;
            while (std::getline(in, line))
            {
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (line.empty())
                {
                    continue;
                }
                if (startsWith(line, "HTTP/"))
                    block.clear();
                block.push_back(line);
            }
            return block;
        }
    }

    std::string redirectLocation(const std::string &headers)
    {
        for (const std::string &l : lastBlock(headers))
            if (lower(l.substr(0, 9)) == "location:")
                return trimText(l.substr(9));
        return "";
    }

    int headerStatus(const std::string &headers)
    {
        const auto block = lastBlock(headers);
        if (block.empty() || !startsWith(block[0], "HTTP/"))
            return 0;
        std::istringstream in(block[0]);
        std::string proto;
        int status = 0;
        in >> proto >> status;
        return status;
    }

    // ---- the archive ---------------------------------------------------------------------------------------------------
    TarCheck checkTarEntries(const std::vector<std::string> &entriesIn)
    {
        TarCheck r;
        std::string root;
        size_t count = 0;
        for (std::string e : entriesIn)
        {
            e = norm(e);
            if (e.empty() || e == "pax_global_header")
                continue;
            if (e[0] == '/' || (e.size() > 1 && e[1] == ':') || e.find('\0') != std::string::npos ||
                std::any_of(e.begin(), e.end(), [](unsigned char c) { return c < 32; }))
            {
                r.problem = "an entry has an absolute or unusable name: " + e.substr(0, 60);
                return r;
            }
            std::istringstream parts(e);
            std::string part, top;
            bool first = true;
            while (std::getline(parts, part, '/'))
            {
                if (part == "..")
                {
                    r.problem = "an entry leaves the folder: " + e.substr(0, 60);
                    return r;
                }
                if (first)
                    top = part, first = false;
            }
            if (top.empty() || top == ".")
            {
                r.problem = "an entry has no top folder";
                return r;
            }
            if (root.empty())
                root = top;
            else if (root != top)
            {
                r.problem = "more than one top folder (" + root + ", " + top + ")";
                return r;
            }
            ++count;
        }
        if (count == 0)
        {
            r.problem = "the archive is empty";
            return r;
        }
        r.ok = true;
        r.root = root;
        return r;
    }

    std::string commitFromRootFolder(const std::string &name)
    {
        const size_t dash = name.rfind('-');
        if (dash == std::string::npos || dash + 1 >= name.size())
            return "";
        const std::string tail = name.substr(dash + 1);
        if (tail.size() < 7 || tail.size() > 40)
            return "";
        for (char c : tail)
            if (!std::isxdigit((unsigned char)c) || std::isupper((unsigned char)c))
                return "";
        return tail;
    }

    // ---- what an update never touches -----------------------------------------------------------------------------------
    // `.<name>-build-dir`: the build folder the player chose elsewhere ("pointer" in tools/games/<game>.json), in the game's own folder
    static bool buildPointer(const std::string &name) { return startsWith(name, ".") && sa_util::endsWith(name, "-build-dir"); }

    // dup-ok: lists of file names, they only look like the other lists of words
    std::vector<std::string> protectedTopLevel()
    {
        return {".git", ".sa-build-dir", ".env", "build", "build_*", "deps", "bundled", "python", "disc", "gamefiles", "generated*", "mods", "logs", "crashes",
                "captures", "reports", "screenshots", "recordings", "out", "GTASALauncher", "GTASALauncher.app", "GTASALauncher.exe",
                "GTAStoriesLauncher", "GTAStoriesLauncher.app", "GTAStoriesLauncher.exe", "sa.ini", "vcs.ini", "launcher.ini", "update_check.json", "SLUS_*", "SLES_*", "SCUS_*", "third_party/parallel-gs", "BullyLauncher", "BullyLauncher.app", "BullyLauncher.exe"};
    }

    bool protectedPath(const std::string &relIn)
    {
        const std::string rel = lower(norm(relIn));
        if (rel.empty())
            return false;
        const size_t slash = rel.find('/');
        const std::string top = rel.substr(0, slash);
        static const char *exact[] = {".git", ".sa-build-dir", ".env", "build", "deps", "python", "disc", "gamefiles", "mods", "logs", "crashes",
                                      "captures", "reports", "screenshots", "recordings", "out", "gtasalauncher", "gtasalauncher.app",
                                      "gtasalauncher.exe", "gtastorieslauncher", "gtastorieslauncher.app", "gtastorieslauncher.exe", "sa.ini", "launcher.ini", "update_check.json",
                                      ".sa-source-stamp", ".sa-source-files"}; // the AppImage's copy (tools/sa_paths.py)
        for (const char *e : exact)
            if (top == e)
                return true;
        for (const char *prefix : {"bullylauncher", "generated", "build_", "bundled", "slus_", "sles_", "scus_"})
            if (startsWith(top, prefix))
                return true;
        if (top == kJournalFile || top == std::string(kJournalFile) + ".tmp")
            return true;
        if (rel == "third_party/parallel-gs" || startsWith(rel, "third_party/parallel-gs/"))
            return true;
        // at any depth: the player's own files by name or kind
        {
            std::istringstream parts(rel);
            std::string part;
            while (std::getline(parts, part, '/'))
                if (part == "sa.ini" || part == "vcs.ini" || buildPointer(part) || part == "launcher.ini" || part == "mc0" || part == "mc1" || part.rfind("mc0_", 0) == 0 || part == ".git" || part == "__pycache__")
                    return true;
        }
        const std::string name = rel.substr(rel.rfind('/') == std::string::npos ? 0 : rel.rfind('/') + 1);
        static const char *ext[] = {".iso", ".bin", ".cue", ".chd", ".sapack", ".bullypack", ".storiespack", ".mcd", ".ps2", ".jks", ".keystore", ".p12", ".p8", ".pem",
                                    ".mobileprovision", ".ipa", ".apk", ".aab", ".dmg", ".exe", ".pdb", ".ilk", ".log", ".sha256tmp"};
        for (const char *e : ext)
        {
            const size_t n = std::strlen(e);
            if (name.size() > n && name.compare(name.size() - n, n, e) == 0)
                return true;
        }
        return false;
    }

    // ---- the swap ---------------------------------------------------------------------------------------------------------
    fs::path stagingDir(const fs::path &install)
    {
        fs::path p = install;
        while (!p.empty() && (p.filename().empty() || p.filename() == "."))
        {
            const fs::path parent = p.parent_path();
            if (parent == p)
                return {};
            p = parent;
        }
        if (p.empty() || p.filename() == "..")
            return {};
        return p.parent_path() / (p.filename().string() + ".update");
    }

    fs::path updateCacheDir(const fs::path &install)
    {
        fs::path cache = stagingDir(install);
        if (!cache.empty())
            cache += "-cache";
        return cache;
    }

    bool prepareUpdateCache(const fs::path &cache)
    {
        std::error_code ec;
        fs::create_directory(cache, ec);
        if (ec || !isDirNoFollow(cache))
            return false;
        const fs::file_status lock = fs::symlink_status(cache / ".lock", ec);
        return lock.type() == fs::file_type::not_found || (!ec && fs::is_regular_file(lock));
    }

    fs::path prevDir(const fs::path &install)
    {
        fs::path prev = stagingDir(install);
        if (!prev.empty())
            prev.replace_extension(".prev");
        return prev;
    }

    Plan planSwap(const fs::path &install, const fs::path &staged, const std::vector<fs::path> &playerPaths)
    {
        Merger m;
        m.install = install, m.staged = staged;
        if (!isDirNoFollow(install) || !isDirNoFollow(staged))
        {
            m.plan.error = "the install folder or the new tree is missing";
            return m.plan;
        }
        if (!collectPlayerPaths(m.plan, install, playerPaths))
            return m.plan;
        m.merge("");
        if (!m.plan.error.empty())
            return m.plan;
        m.plan.ops = m.parks;
        m.plan.ops.insert(m.plan.ops.end(), m.installs.begin(), m.installs.end());
        m.plan.ok = !m.installs.empty();
        if (!m.plan.ok)
            m.plan.error = "the new tree holds nothing to install";
        return m.plan;
    }

    std::string checkStaged(const fs::path &staged, const Version &expected)
    {
        std::error_code ec;
        if (!isDirNoFollow(staged))
            return "the staged source folder is missing or is a link";
        for (const char *must : {"VERSION", "CMakeLists.txt", "tools/build.py", "launcher/CMakeLists.txt", "start.sh"})
            if (!fs::is_regular_file(fs::symlink_status(staged / must, ec)) || ec)
                return std::string("the download is not this project's source (no ") + must + ")";
        std::ifstream in(staged / "VERSION", std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        const Version got = installedVersion(ss.str());
        if (!got.ok)
            return "the download's VERSION cannot be read";
        if (expected.ok && compareVersions(got, expected) != 0)
            return "the download is version " + got.text + ", not " + expected.text;
        for (fs::recursive_directory_iterator it(staged, ec), end; !ec && it != end; it.increment(ec))
        {
            const fs::file_status status = it->symlink_status(ec);
            if (ec)
                break;
            if (fs::is_directory(status))
                continue;
            if (fs::is_regular_file(status))
            {
                if (fs::hard_link_count(it->path(), ec) != 1 || ec)
                    return "a staged file could not be checked or has a hard link";
                continue;
            }
            if (!fs::is_symlink(status))
                return "the download contains an unsupported file type";
            const fs::path target = fs::read_symlink(it->path(), ec);
            const std::string t = target.generic_string();
            if (ec || target.is_absolute() || target.has_root_name() || target.has_root_directory() || t.find("..") != std::string::npos)
                return "the download holds a link that points outside it: " + fs::relative(it->path(), staged, ec).generic_string();
        }
        if (ec)
            return "the staged tree could not be read: " + ec.message();
        return "";
    }

    bool applySwap(const Plan &plan, const fs::path &install, const fs::path &staged, const fs::path &prev, const std::string &from,
                   const std::string &to, std::string &error)
    {
        if (!plan.ok)
        {
            error = plan.error.empty() ? "no plan" : plan.error;
            return false;
        }
        if (existsNoFollow(prev))
        {
            error = "the folder for the previous version already exists: " + prev.string();
            return false;
        }
        for (const Op &op : plan.ops) // protected data is never in a plan: this is the last line of defence
        {
            const std::string folded = lower(norm(op.rel));
            const bool touchesLocal = std::any_of(plan.localRoots.begin(), plan.localRoots.end(),
                                                  [&](const std::string &root) {
                                                      return atOrBelowUpdatePath(folded, root) || atOrBelowUpdatePath(root, folded);
                                                  });
            if (protectedPath(op.rel) || touchesLocal)
            {
                error = "the plan touches a protected path: " + op.rel;
                return false;
            }
        }
        if (!writeJournal(prev, plan, from, to, "swapping"))
        {
            error = "cannot write in " + prev.string();
            return false;
        }
        std::vector<Op> done;
        for (const Op &op : plan.ops)
        {
            const bool park = op.kind == Op::Park;
            const fs::path src = park ? install / op.rel : staged / op.rel;
            const fs::path dst = park ? prev / op.rel : install / op.rel;
            if (!movePath(src, dst, error))
            {
                for (auto it = done.rbegin(); it != done.rend(); ++it) // undo, newest first
                {
                    const bool parked = it->kind == Op::Park;
                    const fs::path original = (parked ? install : staged) / it->rel;
                    const fs::path moved = (parked ? prev : install) / it->rel;
                    std::string recoveryError;
                    if (!movePath(moved, original, recoveryError))
                    {
                        error += "; recovery required: " + recoveryError;
                        return false; // keep the journal so the launcher can retry
                    }
                }
                std::error_code ec;
                fs::remove(prev / kJournalFile, ec);
                removeEmptyFolders(prev);
                return false;
            }
            done.push_back(op);
        }
        if (writeJournal(prev, plan, from, to, "swapped"))
            return true;
        error = "cannot record the completed swap in " + prev.string();
        std::string recoveryError;
        if (!rollbackSwap(install, prev, recoveryError))
            error += "; recovery required: " + recoveryError;
        return false;
    }

    bool rollbackSwap(const fs::path &install, const fs::path &prev, std::string &error)
    {
        std::vector<std::string> parked, installed;
        std::string from;
        if (!readJournal(prev, parked, installed, from))
        {
            error = "there is no previous version to go back to";
            return false;
        }
        std::error_code ec;
        for (auto it = installed.rbegin(); it != installed.rend(); ++it)
        {
            if (protectedPath(*it))
                continue;
            // an entry that replaced an old one is removed only when the old one is waiting in prev (else the swap never got there)
            const bool replaced = std::find(parked.begin(), parked.end(), *it) != parked.end();
            if (replaced && !existsNoFollow(prev / *it))
                continue;
            fs::remove_all(install / *it, ec);
            if (ec)
            {
                error = "cannot clear " + (install / *it).string() + ": " + ec.message();
                return false;
            }
        }
        for (auto it = parked.rbegin(); it != parked.rend(); ++it)
        {
            if (protectedPath(*it) || !existsNoFollow(prev / *it))
                continue;
            fs::remove_all(install / *it, ec);
            if (ec)
            {
                error = "cannot clear " + (install / *it).string() + ": " + ec.message();
                return false;
            }
            if (!movePath(prev / *it, install / *it, error))
                return false;
        }
        fs::remove(prev / kJournalFile, ec);
        if (ec)
        {
            error = "cannot clear the update journal: " + ec.message();
            return false;
        }
        removeEmptyFolders(prev); // what is still in there (nothing the journal lists) stays for the player
        return true;
    }

    std::string journalState(const fs::path &prev)
    {
        std::vector<std::string> parked, installed;
        std::string from, state;
        return readJournal(prev, parked, installed, from, &state) ? state : std::string();
    }

    bool ownedPreviousSwap(const fs::path &prev)
    {
        std::vector<std::string> parked, installed;
        std::string from, state, recorded, current;
        if (!readJournal(prev, parked, installed, from, &state, &recorded) || state != "swapped" ||
            !validArchiveDigest(recorded) || !backupFingerprint(prev, current) || recorded != current)
            return false;
        return true;
    }

    std::string journalFromVersion(const fs::path &prev)
    {
        std::vector<std::string> parked, installed;
        std::string from;
        return readJournal(prev, parked, installed, from) ? from : std::string();
    }

    // ---- which way ------------------------------------------------------------------------------------------------------------
    MethodChoice chooseMethod(const InstallFacts &f, Channel channel)
    {
        if (f.bundledApp)
            return {Method::Unsupported, Why::BundledApp};
        if (!f.writable)
            return {Method::Unsupported, Why::ReadOnly};
        if (!f.isGit)
            return {Method::Tarball, Why::None};
        if (!f.gitAvailable)
            return {Method::Unsupported, Why::GitNoGit};
        if (!f.originPinned)
            return {Method::Unsupported, Why::GitForeign};
        if (!f.gitClean)
            return {Method::Unsupported, Why::GitDirty};
        if (channel == Channel::Main && f.branch != "main")
            return {Method::Unsupported, Why::GitBranch};
        return {Method::Git, Why::None};
    }

    bool originMatchesRepo(const std::string &urlIn, const std::string &repo)
    {
        std::string url = lower(trimText(urlIn));
        const std::string slug = lower(repoSlug(repo));
        if (url.size() > 4 && url.compare(url.size() - 4, 4, ".git") == 0)
            url.resize(url.size() - 4);
        while (!url.empty() && url.back() == '/')
            url.pop_back();
        return url == "https://github.com/" + slug || url == "git@github.com:" + slug || url == "ssh://git@github.com/" + slug;
    }

    std::vector<std::vector<std::string>> gitSteps(Channel channel, const std::string &tag)
    {
        if (channel == Channel::Main)
            return {{"pull", "--ff-only", "origin", "main"}};
        if (tarballUrl(tag).empty())
            return {};
        return {{"fetch", "origin", "tag", tag}, {"merge", "--ff-only", "refs/tags/" + tag}};
    }

    bool gitStatusClean(const std::string &porcelain) { return trimText(porcelain).empty(); }
}
