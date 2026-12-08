// The Manual setup page's model (offline.h). The list is generated into offline_data.h; the checks only look at files.
#include "offline.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/str.h" // contains

#include "caps.h"
#include "json.h"
#include "offline_data.h"
#include "os.h"
#include "system.h"
#include "tasks.h"

#include "../../src/util/update_apply.h" // sha256File: the one hash the launcher uses
#include "util/str.h" // lower: the shared string helpers

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace launcher::offline
{
    namespace
    {
        std::vector<std::string> words(const std::string &text)
        {
            std::vector<std::string> out;
            std::istringstream in(text);
            for (std::string w; in >> w;)
                out.push_back(w);
            return out;
        }

        using sa_util::lower;

        using sa_util::contains; // text holds part (src/util/str.h)

        // a short word that must stand alone ("tls" is not the end of "bitmaps")
        bool hasWord(const std::string &text, const std::string &word)
        {
            for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1))
            {
                const bool before = at == 0 || !std::isalnum((unsigned char)text[at - 1]);
                const bool after = at + word.size() >= text.size() || !std::isalnum((unsigned char)text[at + word.size()]);
                if (before && after)
                    return true;
            }
            return false;
        }

        std::vector<Item> builtIn()
        {
            std::vector<Item> out;
            for (int i = 0; i < kEntryCount; ++i)
            {
                const EntryData &d = kEntries[i];
                Item it;
                it.id = d.id, it.group = d.group, it.title = d.title, it.why = d.why, it.needs = d.needs, it.url = d.url;
                it.filename = d.filename, it.sha256 = d.sha256, it.size = d.size, it.approx = d.approx, it.targetDir = d.targetDir;
                it.marker = d.marker, it.kind = d.kind, it.steps = d.extractSteps, it.platforms = words(d.platforms), it.required = d.required;
                out.push_back(std::move(it));
            }
            return out;
        }

        std::vector<Item> fromFile(const fs::path &file)
        {
            std::ifstream in(file, std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(in)), {});
            bool ok = false;
            const Json doc = Json::parse(text, &ok);
            std::vector<Item> out;
            if (!ok)
                return out;
            const Json &list = doc["entries"];
            for (size_t i = 0; i < list.size(); ++i)
            {
                const Json &e = list[i];
                Item it;
                it.id = e["id"].str(), it.group = e["group"].str(), it.title = e["title"].str(), it.why = e["why"].str();
                it.needs = e["needs"].str(), it.url = e["url"].str(), it.filename = e["filename"].str(), it.sha256 = e["sha256"].str();
                it.size = (long long)e["size"].num(), it.approx = e["approx"].boolean(), it.targetDir = e["targetDir"].str();
                it.marker = e["marker"].str(), it.kind = e["kind"].str(), it.steps = e["extractSteps"].str(), it.required = e["required"].boolean();
                for (size_t p = 0; p < e["platforms"].size(); ++p)
                    it.platforms.push_back(e["platforms"][p].str());
                out.push_back(std::move(it));
            }
            return out;
        }

        // a name a browser saves, not a description like "(the release's .apk file)" or a pattern
        bool realFileName(const std::string &name)
        {
            return !name.empty() && name.find_first_of("*()") == std::string::npos && name.find(' ') == std::string::npos;
        }

        bool replaceToken(std::string &s, const char *token, const std::string &value)
        {
            const size_t at = s.find(token);
            if (at == std::string::npos)
                return false;
            s.replace(at, std::string_view(token).size(), value);
            return true;
        }

        // "github.com/madler/zlib" from an entry's address (the repository its download comes from)
        std::string repoPath(const std::string &url)
        {
            const std::string host = "github.com/";
            const size_t at = url.find(host);
            if (at == std::string::npos)
                return "";
            const std::string rest = url.substr(at + host.size());
            size_t slash = rest.find('/');
            if (slash == std::string::npos)
                return "";
            slash = rest.find('/', slash + 1);
            return lower(host + rest.substr(0, slash));
        }
    }

    Dirs dirsFor(const App &app)
    {
        Dirs d;
        d.build = app.build;
        d.root = app.root;
        d.android = app.paths.android;
        d.sdk = d.android / "env" / "sdk";
        for (const char *name : {"ANDROID_HOME", "ANDROID_SDK_ROOT"})
        {
            std::error_code ec;
            if (const std::string v = sa_env::strOr(name); !v.empty() && fs::is_directory(pathFrom(v), ec))
            {
                d.sdk = pathFrom(v);
                break;
            }
        }
        d.downloads = knownFolder(Folder::Downloads);
        return d;
    }

    const std::vector<Item> &items()
    {
        static const std::vector<Item> list = [] {
            const std::string file = sa_env::strOr("SA_OFFLINE_MANIFEST");
            if (!file.empty())
                return fromFile(pathFrom(file));
            return builtIn();
        }();
        return list;
    }

    const Item *find(const std::string &id)
    {
        for (const Item &it : items())
            if (it.id == id)
                return &it;
        return nullptr;
    }

    std::string hostKey()
    {
        if (const std::string forced = sa_env::strOr("SA_OFFLINE_PLATFORM"); !forced.empty())
            return forced;
        if (!caps().runsTools)
            return caps().hasPackImport ? "android" : "ios";
        if (os::kWindows)
            return "windows";
        if (os::kMac)
            return "macos";
#if defined(__aarch64__)
        return "linux-aarch64";
#else
        return "linux-x86_64";
#endif
    }

    bool appliesTo(const Item &item, const std::string &host)
    {
        const std::string family = host.rfind("linux", 0) == 0 ? "linux" : host;
        for (const std::string &p : item.platforms)
            if (p == host || p == family)
                return true;
        return false;
    }

    std::vector<const Item *> itemsHere()
    {
        std::vector<const Item *> out;
        const std::string host = hostKey();
        for (const Item &it : items())
            if (appliesTo(it, host))
                out.push_back(&it);
        return out;
    }

    fs::path targetDir(const Item &item, const Dirs &dirs)
    {
        std::string text = item.targetDir;
        const struct
        {
            const char *token;
            const fs::path *value;
        } tokens[] = {{"{build}", &dirs.build}, {"{root}", &dirs.root}, {"{android}", &dirs.android}, {"{sdk}", &dirs.sdk}, {"{downloads}", &dirs.downloads}};
        for (const auto &t : tokens)
            if (text.find(t.token) != std::string::npos)
            {
                // the token is the whole first part: "{root}/deps/zlib" is <root>/deps/zlib
                replaceToken(text, t.token, "");
                fs::path rest = pathFrom(text);
                if (!rest.empty() && rest.is_absolute())
                    rest = rest.relative_path();
                fs::path joined = (*t.value / rest).lexically_normal();
                if (!joined.has_filename() && joined.has_parent_path())
                    joined = joined.parent_path(); // "<downloads>/" -> "<downloads>"
                return joined;
            }
        return pathFrom(text);
    }

    Status check(const Item &item, const Dirs &dirs, bool full)
    {
        Status s;
        const fs::path dir = targetDir(item, dirs);
        std::error_code ec;
        const fs::path marker = item.marker.empty() ? fs::path() : (dir / pathFrom(item.marker)).lexically_normal();
        const bool markerThere = !marker.empty() && fs::exists(marker, ec);
        if (item.kind == "page")
        {
            s.state = markerThere ? State::Done : State::Manual;
            return s;
        }
        if (item.kind == "folder")
        {
            if (markerThere)
            {
                s.state = State::Done;
                return s;
            }
            // a zip unzipped by hand into the folder: <filename without .zip> (the tools adopt it at the next build)
            if (item.filename.size() > 4 && item.filename.compare(item.filename.size() - 4, 4, ".zip") == 0 && item.id.rfind("android-", 0) == 0 &&
                fs::is_directory(dir / pathFrom(item.filename.substr(0, item.filename.size() - 4)), ec))
            {
                s.state = State::Done;
                s.detail = "unzipped; the next build uses it";
                return s;
            }
            if (fs::is_directory(dir, ec) && !fs::is_empty(dir, ec))
            {
                s.state = State::Wrong;
                s.detail = "the folder has files but not " + item.marker + ": move the contents of the inner folder up one level";
            }
            return s;
        }
        // an archive saved as it is: its checksum when one is listed; what it unpacks to counts too
        if (realFileName(item.filename))
        {
            const fs::path file = dir / pathFrom(item.filename);
            if (fs::is_regular_file(file, ec))
            {
                if (item.sha256.empty())
                {
                    s.state = State::Done;
                    s.detail = "the file is there (no checksum is published for it)";
                }
                else if (!full)
                {
                    s.state = State::Found;
                    s.detail = "the file is there: Check compares its checksum";
                }
                else
                {
                    std::string hex;
                    if (!update::sha256File(file, hex))
                    {
                        s.state = State::Wrong;
                        s.detail = "the file cannot be read";
                    }
                    else if (lower(hex) == lower(item.sha256))
                    {
                        s.state = State::Done;
                        s.detail = "sha256 matches";
                    }
                    else
                    {
                        s.state = State::Wrong;
                        s.detail = "sha256 differs: " + hex.substr(0, 16) + "... (expected " + item.sha256.substr(0, 16) + "...): download it again";
                    }
                }
                return s;
            }
        }
        else if (!item.filename.empty())
        {
            // a name that varies (a JDK, the command-line tools): any file of that shape in the folder, found by its pattern's ends
            const std::string &pat = item.filename;
            const size_t star = pat.find('*');
            if (star != std::string::npos && fs::is_directory(dir, ec))
            {
                const std::string head = pat.substr(0, star);
                for (const fs::directory_entry &e : fs::directory_iterator(dir, ec))
                {
                    const std::string name = pathText(e.path().filename());
                    if (name.rfind(head, 0) == 0 && e.is_regular_file(ec) && ((name.size() > 4 && name.compare(name.size() - 4, 4, ".zip") == 0) || (name.size() > 7 && name.compare(name.size() - 7, 7, ".tar.gz") == 0)))
                    {
                        s.state = State::Done;
                        s.detail = "found " + name + " (no checksum to compare without the network)";
                        return s;
                    }
                }
            }
        }
        if (markerThere)
        {
            s.state = State::Done;
            s.detail = "already unpacked";
            return s;
        }
        return s;
    }

    Failure classify(const std::string &code, const std::string &message, const std::string &log)
    {
        Failure f;
        const std::string text = lower(message + "\n" + log);
        static const char *const netWords[] = {"certificate", "ssl", "tls", "handshake", "self-signed", "self signed", "local issuer", "could not resolve",
                                               "name or service not known", "getaddrinfo", "connection refused", "connection reset", "timed out", "timeout",
                                               "unable to access", "failed to connect", "couldn't connect", "proxy", "network is unreachable", "urlopen error",
                                               "download failed", "downloading it failed", "could not download", "could not fetch", "failed to clone", "curl failed"};
        static const char *const netCodes[] = {"download_failed", "update_download", "dependency_failed", "sdk_package_failed", "update_hash_mismatch"};
        for (const char *c : netCodes)
            if (code == c)
                f.blocked = true;
        if (!f.blocked && code == "no_cmake" && (contains(text, "download") || contains(text, "urlopen")))
            f.blocked = true;
        if (!f.blocked && code != "disk_full" && code != "no_space" && code != "cancelled")
            for (const char *w : netWords)
                if (contains(text, w))
                {
                    f.blocked = true;
                    break;
                }
        if (!f.blocked && code != "disk_full" && code != "no_space" && code != "cancelled" && (hasWord(text, "ssl") || hasWord(text, "tls")))
            f.blocked = true;
        if (!f.blocked)
            return f;

        const std::string host = hostKey();
        auto byId = [&](const std::string &id) { return find(id) && appliesTo(*find(id), host) ? id : std::string(); };
        auto suffixed = [&](const char *prefix) {
            const std::string own = byId(std::string(prefix) + host);
            if (!own.empty())
                return own;
            return byId(std::string(prefix) + "linux-x86_64"); // (a Linux on another processor: the table has the two)
        };
        if (contains(text, "llvm-mingw"))
            f.entry = byId("llvm-mingw");
        else if (contains(text, "ninja") && !contains(text, "cmake and ninja"))
            f.entry = suffixed("ninja-");
        else if (contains(text, "cmake") && (contains(text, "download") || code == "no_cmake") && !contains(text, "cmake_build") && !contains(text, "cmake configure"))
            f.entry = suffixed("cmake-");
        else if (contains(text, "gradle"))
            f.entry = byId("android-gradle");
        else if (contains(text, "temurin") || contains(text, "adoptium") || contains(text, "java 17"))
            f.entry = byId("android-jdk");
        else if (contains(text, "command-line tools") || contains(text, "repository2-3") || contains(text, "dl.google.com"))
            f.entry = byId("android-cmdline");
        else if (contains(text, "sdkmanager") || contains(text, "ndk"))
            f.entry = byId("android-sdk-packages");
        else if (contains(text, "ffmpeg"))
            f.entry = byId(os::kWindows ? "ffmpeg-windows" : "ffmpeg-macos");
        else if (code == "update_download" || code == "update_hash_mismatch")
            f.entry = byId(host == "android" ? "phone-app-update" : "update-release");
        if (!f.entry.empty())
            return f;
        // a library: the repository named in git's or CMake's message ("https://github.com/madler/zlib.git")
        const bool android = contains(text, "android");
        for (int pass = 0; pass < 2 && f.entry.empty(); ++pass)
            for (const Item &it : items())
            {
                if (!appliesTo(it, host) || it.kind != "folder" || (it.group == "phone") != (pass == 0 ? android : !android))
                    continue;
                const std::string repo = repoPath(it.url);
                if (!repo.empty() && contains(text, repo.c_str()))
                {
                    f.entry = it.id;
                    break;
                }
            }
        return f;
    }
}
