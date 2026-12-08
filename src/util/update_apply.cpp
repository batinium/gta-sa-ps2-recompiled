// See update_apply.h.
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
            // another volume: copy, then remove
            std::error_code cp;
            fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::copy_symlinks | fs::copy_options::overwrite_existing, cp);
            if (cp)
            {
                std::error_code ignore;
                fs::remove_all(to, ignore);
                error = "cannot move " + from.string() + ": " + cp.message();
                return false;
            }
            fs::remove_all(from, cp);
            return true;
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

        bool holdsProtected(const fs::path &install, const std::string &rel)
        {
            const fs::path dir = rel.empty() ? install : install / rel;
            if (!isDirNoFollow(dir))
                return false;
            std::error_code ec;
            fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
            for (; !ec && it != end; it.increment(ec))
            {
                const std::string r = norm(fs::relative(it->path(), install, ec).generic_string());
                if (protectedPath(r))
                    return true;
                if (it->is_symlink(ec))
                    it.disable_recursion_pending();
            }
            return false;
        }

        struct Merger
        {
            fs::path install, staged;
            Plan plan;
            std::vector<Op> parks, installs;

            void merge(const std::string &rel)
            {
                std::set<std::string> names;
                std::error_code ec;
                const fs::path oldDir = rel.empty() ? install : install / rel;
                const fs::path newDir = rel.empty() ? staged : staged / rel;
                for (fs::directory_iterator it(oldDir, ec), end; !ec && it != end; it.increment(ec))
                    names.insert(it->path().filename().string());
                ec.clear();
                for (fs::directory_iterator it(newDir, ec), end; !ec && it != end; it.increment(ec))
                    names.insert(it->path().filename().string());
                for (const std::string &name : names)
                {
                    const std::string r = joinRel(rel, name);
                    const bool inNew = existsNoFollow(staged / r);
                    if (protectedPath(r))
                    {
                        if (inNew)
                            plan.skippedNew.push_back(r);
                        continue; // the player's: stays where it is
                    }
                    const bool inOld = existsNoFollow(install / r);
                    if (inOld && isDirNoFollow(install / r) && holdsProtected(install, r))
                    {
                        merge(r); // a folder with the player's files inside: only its other entries are swapped
                        continue;
                    }
                    if (inOld)
                        parks.push_back({Op::Park, r});
                    if (inNew)
                        installs.push_back({Op::Install, r});
                }
            }
        };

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
            std::error_code ec;
            fs::create_directories(prev, ec);
            std::ofstream out(prev / kJournalFile, std::ios::binary | std::ios::trunc);
            out << J::write(v) << "\n";
            return (bool)out;
        }

        bool readJournal(const fs::path &prev, std::vector<std::string> &parked, std::vector<std::string> &installed, std::string &from, std::string *state = nullptr)
        {
            std::ifstream in(prev / kJournalFile, std::ios::binary);
            std::stringstream ss;
            ss << in.rdbuf();
            J::Value v;
            std::string err;
            if (!in || !J::parse(ss.str(), v, err) || !v.isObject())
                return false;
            from = v.string("from");
            if (state)
                *state = v.string("state");
            if (const J::Value *a = v.find("parked"); a && a->isArray())
                for (const J::Value &e : a->arr)
                    parked.push_back(e.str);
            if (const J::Value *a = v.find("installed"); a && a->isArray())
                for (const J::Value &e : a->arr)
                    installed.push_back(e.str);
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
        std::string line;
        while (std::getline(in, line))
        {
            std::string t = trimText(line);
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
            if (name.empty() || name == "source")
            {
                if (fileName.empty() || name == "source")
                    return hex;
                continue;
            }
            if (!fileName.empty() && name == fileName)
                return hex;
        }
        return "";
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
    std::vector<std::string> protectedTopLevel()
    {
        return {".git", ".sa-build-dir", ".env", "build", "build_*", "deps", "disc", "gamefiles", "generated*", "mods", "logs", "crashes",
                "captures", "reports", "screenshots", "recordings", "out", "GTASALauncher", "GTASALauncher.app", "GTASALauncher.exe",
                "sa.ini", "launcher.ini", "update_check.json", "SLUS_*", "SLES_*", "SCUS_*", "third_party/parallel-gs"};
    }

    bool protectedPath(const std::string &relIn)
    {
        const std::string rel = lower(norm(relIn));
        if (rel.empty())
            return false;
        const size_t slash = rel.find('/');
        const std::string top = rel.substr(0, slash);
        static const char *exact[] = {".git", ".sa-build-dir", ".env", "build", "deps", "disc", "gamefiles", "mods", "logs", "crashes",
                                      "captures", "reports", "screenshots", "recordings", "out", "gtasalauncher", "gtasalauncher.app",
                                      "gtasalauncher.exe", "sa.ini", "launcher.ini", "update_check.json"};
        for (const char *e : exact)
            if (top == e)
                return true;
        for (const char *prefix : {"generated", "build_", "slus_", "sles_", "scus_"})
            if (startsWith(top, prefix))
                return true;
        if (rel == "third_party/parallel-gs" || startsWith(rel, "third_party/parallel-gs/"))
            return true;
        // at any depth: the player's own files by name or kind
        {
            std::istringstream parts(rel);
            std::string part;
            while (std::getline(parts, part, '/'))
                if (part == "sa.ini" || part == "launcher.ini" || part == "mc0" || part == "mc1" || part == ".git" || part == "__pycache__")
                    return true;
        }
        const std::string name = rel.substr(rel.rfind('/') == std::string::npos ? 0 : rel.rfind('/') + 1);
        static const char *ext[] = {".iso", ".bin", ".cue", ".chd", ".sapack", ".mcd", ".ps2", ".jks", ".keystore", ".p12", ".p8", ".pem",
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
            p = p.parent_path();
        return p.parent_path() / (p.filename().string() + ".update");
    }

    fs::path prevDir(const fs::path &install)
    {
        fs::path p = install;
        while (!p.empty() && (p.filename().empty() || p.filename() == "."))
            p = p.parent_path();
        return p.parent_path() / (p.filename().string() + ".prev");
    }

    Plan planSwap(const fs::path &install, const fs::path &staged)
    {
        Merger m;
        m.install = install, m.staged = staged;
        if (!isDirNoFollow(install) || !isDirNoFollow(staged))
        {
            m.plan.error = "the install folder or the new tree is missing";
            return m.plan;
        }
        m.merge("");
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
        for (const char *must : {"VERSION", "CMakeLists.txt", "tools/build.py", "launcher/CMakeLists.txt", "start.sh"})
            if (!fs::is_regular_file(staged / must, ec))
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
            if (!it->is_symlink(ec))
                continue;
            const fs::path target = fs::read_symlink(it->path(), ec);
            const std::string t = target.generic_string();
            if (target.is_absolute() || t.find("..") != std::string::npos)
                return "the download holds a link that points outside it: " + fs::relative(it->path(), staged, ec).generic_string();
        }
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
            if (protectedPath(op.rel))
            {
                error = "the plan touches a protected path: " + op.rel;
                return false;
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
                    std::string ignored;
                    if (it->kind == Op::Park)
                        movePath(prev / it->rel, install / it->rel, ignored);
                    else
                        movePath(install / it->rel, staged / it->rel, ignored);
                }
                std::error_code ec;
                fs::remove(prev / kJournalFile, ec);
                removeEmptyFolders(prev);
                return false;
            }
            done.push_back(op);
        }
        writeJournal(prev, plan, from, to, "swapped");
        return true;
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
        }
        for (auto it = parked.rbegin(); it != parked.rend(); ++it)
        {
            if (protectedPath(*it) || !existsNoFollow(prev / *it))
                continue;
            fs::remove_all(install / *it, ec);
            if (!movePath(prev / *it, install / *it, error))
                return false;
        }
        fs::remove(prev / kJournalFile, ec);
        removeEmptyFolders(prev); // what is still in there (nothing the journal lists) stays for the player
        return true;
    }

    std::string journalState(const fs::path &prev)
    {
        std::vector<std::string> parked, installed;
        std::string from, state;
        return readJournal(prev, parked, installed, from, &state) ? state : std::string();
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
