// See update_check.h.
#include "util/update_check.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/str.h" // trim: the shared string helpers

#include "platform/touch/touch_json.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace update
{
    namespace J = touch::json;

    namespace
    {
        bool digits(const std::string &s)
        {
            return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
        }

        bool toInt(const std::string &s, int64_t &out)
        {
            if (!digits(s) || s.size() > 12)
                return false;
            out = std::strtoll(s.c_str(), nullptr, 10);
            return true;
        }

        std::vector<std::string> split(const std::string &s, char sep)
        {
            std::vector<std::string> out;
            std::string cur;
            for (char c : s)
            {
                if (c == sep)
                {
                    out.push_back(cur);
                    cur.clear();
                }
                else
                    cur += c;
            }
            out.push_back(cur);
            return out;
        }

        int comparePre(const std::string &a, const std::string &b)
        {
            if (a.empty() && b.empty())
                return 0;
            if (a.empty())
                return 1; // a release is newer than its pre-release
            if (b.empty())
                return -1;
            const auto pa = split(a, '.'), pb = split(b, '.');
            for (size_t i = 0; i < std::max(pa.size(), pb.size()); ++i)
            {
                if (i >= pa.size())
                    return -1;
                if (i >= pb.size())
                    return 1;
                int64_t x = 0, y = 0;
                const bool nx = toInt(pa[i], x), ny = toInt(pb[i], y);
                if (nx && ny)
                {
                    if (x != y)
                        return x < y ? -1 : 1;
                }
                else if (nx != ny)
                    return nx ? -1 : 1; // numeric identifiers rank below text ones
                else if (pa[i] != pb[i])
                    return pa[i] < pb[i] ? -1 : 1;
            }
            return 0;
        }

        using sa_util::trim;

        bool fillRelease(const J::Value &v, Release &out)
        {
            if (!v.isObject())
                return false;
            const J::Value *draft = v.find("draft");
            if (draft && draft->type == J::Value::Type::Bool && draft->b)
                return false;
            out.tag = v.string("tag_name");
            out.version = parseVersion(out.tag);
            if (!out.version.ok)
                return false;
            out.name = v.string("name");
            out.pageUrl = v.string("html_url");
            out.prerelease = v.boolean("prerelease", false) || !out.version.pre.empty();
            out.rawNotes = v.string("body");
            out.notes = plainNotes(out.rawNotes);
            out.fullNotes = fullNotes(out.rawNotes);
            if (const J::Value *assets = v.find("assets"); assets && assets->isArray())
                for (const J::Value &a : assets->arr)
                    if (a.isObject() && !a.string("name").empty() && !a.string("browser_download_url").empty())
                        out.assets.push_back({a.string("name"), a.string("browser_download_url"), (int64_t)a.number("size", 0)});
            return true;
        }
    }

    Version parseVersion(const std::string &textIn)
    {
        Version v;
        std::string t = trim(textIn);
        if (!t.empty() && (t[0] == 'v' || t[0] == 'V'))
            t.erase(0, 1);
        v.text = t;
        std::string core = t;
        if (const size_t plus = core.find('+'); plus != std::string::npos)
            core.resize(plus); // build metadata does not count
        if (const size_t dash = core.find('-'); dash != std::string::npos)
        {
            v.pre = core.substr(dash + 1);
            core.resize(dash);
            if (v.pre.empty())
                return Version{};
        }
        const auto parts = split(core, '.');
        if (parts.size() < 2 || parts.size() > 3)
            return Version{};
        int64_t n[3] = {0, 0, 0};
        for (size_t i = 0; i < parts.size(); ++i)
            if (!toInt(parts[i], n[i]))
                return Version{};
        v.major = n[0], v.minor = n[1], v.patch = n[2];
        v.ok = true;
        return v;
    }

    int compareVersions(const Version &a, const Version &b)
    {
        if (a.major != b.major)
            return a.major < b.major ? -1 : 1;
        if (a.minor != b.minor)
            return a.minor < b.minor ? -1 : 1;
        if (a.patch != b.patch)
            return a.patch < b.patch ? -1 : 1;
        return comparePre(a.pre, b.pre);
    }

    Version installedVersion(const std::string &versionFileText)
    {
        std::istringstream in(versionFileText);
        std::string line;
        std::getline(in, line);
        return parseVersion(line);
    }

    std::string apiOrigin()
    {
        if (const char *e = sa_env::nonEmpty("SA_UPDATE_API"))
        {
            std::string o = e;
            while (!o.empty() && o.back() == '/')
                o.pop_back();
            for (const char *head : {"http://127.0.0.1:", "http://localhost:"})
            {
                const std::string h = head;
                if (o.compare(0, h.size(), h) == 0 && o.size() > h.size() &&
                    std::all_of(o.begin() + (long)h.size(), o.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
                    return o;
            }
        }
        return "https://api.github.com";
    }

    bool testApiActive() { return apiOrigin() != "https://api.github.com"; }

    std::string repoSlug(const std::string &repoIn)
    {
        std::string repo = repoIn;
        if (repo.empty())
            if (const char *e = sa_env::nonEmpty("SA_UPDATE_REPO"))
                repo = e;
        if (repo.empty())
            repo = std::string(kRepoOwner) + "/" + kRepoName;
        // only owner/repo of letters, digits, - _ . : the text goes into a URL
        const size_t slash = repo.find('/');
        bool good = slash != std::string::npos && slash > 0 && slash + 1 < repo.size() && repo.find('/', slash + 1) == std::string::npos;
        for (char c : repo)
            good = good && (std::isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '/');
        good = good && repo.find("..") == std::string::npos && repo[0] != '.' && repo[slash + 1] != '.';
        if (!good)
            repo = std::string(kRepoOwner) + "/" + kRepoName;
        return repo;
    }

    std::string url(bool includePrerelease, const std::string &repoIn)
    {
        return apiOrigin() + "/repos/" + repoSlug(repoIn) + (includePrerelease ? "/releases?per_page=10" : "/releases/latest");
    }

    std::string mainShaUrl(const std::string &repoIn) { return apiOrigin() + "/repos/" + repoSlug(repoIn) + "/commits/main"; }

    Channel channelFromText(const std::string &t) { return t == "main" ? Channel::Main : Channel::Releases; }
    const char *channelText(Channel c) { return c == Channel::Main ? "main" : "releases"; }

    Result evaluateMain(int status, const std::string &bodyIn, const std::string &installedCommit)
    {
        Result r;
        if (status == 0 || status >= 500)
        {
            r.outcome = Outcome::NetworkError;
            r.message = status == 0 ? "no answer (offline or timed out)" : "the server answered " + std::to_string(status);
            return r;
        }
        if (status == 403 || status == 429)
        {
            r.outcome = Outcome::RateLimited;
            r.message = "rate limited (" + std::to_string(status) + "); will ask again later";
            return r;
        }
        if (status == 404)
        {
            r.outcome = Outcome::NoReleases;
            r.message = "no main branch found";
            return r;
        }
        const std::string sha = trim(bodyIn);
        bool hex = sha.size() >= 40 && sha.size() <= 64;
        for (char c : sha)
            hex = hex && std::isxdigit((unsigned char)c);
        if (status < 200 || status >= 300 || !hex)
        {
            r.outcome = Outcome::Malformed;
            r.message = "the answer is not a commit sha";
            return r;
        }
        std::string lower;
        for (char c : sha)
            lower += (char)std::tolower((unsigned char)c);
        r.release.fromMain = true;
        r.release.commit = lower;
        r.release.tag = "main@" + lower.substr(0, 7);
        r.release.name = "Latest main (" + lower.substr(0, 7) + ")";
        r.release.pageUrl = std::string(kPageHost) + repoSlug() + "/commit/" + lower;
        std::string inst;
        for (char c : trim(installedCommit))
            inst += (char)std::tolower((unsigned char)c);
        const bool same = inst.size() >= 7 && (lower.compare(0, inst.size(), inst) == 0 || inst.compare(0, lower.size(), lower) == 0);
        r.outcome = same ? Outcome::UpToDate : Outcome::Available;
        r.message = same ? "main is the installed commit" : "newer commit " + lower.substr(0, 7);
        return r;
    }

    Result evaluate(int status, const std::string &body, const Version &installed, bool includePrerelease)
    {
        Result r;
        if (status == 0 || status >= 500)
        {
            r.outcome = Outcome::NetworkError;
            r.message = status == 0 ? "no answer (offline or timed out)" : "the server answered " + std::to_string(status);
            return r;
        }
        if (status == 404)
        {
            r.outcome = Outcome::NoReleases;
            r.message = "no release published yet";
            return r;
        }
        if (status == 403 || status == 429)
        {
            r.outcome = Outcome::RateLimited;
            r.message = "rate limited (" + std::to_string(status) + "); will ask again later";
            return r;
        }
        if (status < 200 || status >= 300)
        {
            r.outcome = Outcome::Malformed;
            r.message = "unexpected answer " + std::to_string(status);
            return r;
        }
        J::Value v;
        std::string err;
        if (!J::parse(body, v, err))
        {
            r.outcome = Outcome::Malformed;
            r.message = "the answer is not JSON (" + err + ")";
            return r;
        }
        std::vector<Release> found;
        if (v.isArray())
        {
            for (const J::Value &e : v.arr)
            {
                Release rel;
                if (fillRelease(e, rel))
                    found.push_back(rel);
            }
            if (v.arr.empty())
            {
                r.outcome = Outcome::NoReleases;
                r.message = "no release published yet";
                return r;
            }
        }
        else
        {
            Release rel;
            if (fillRelease(v, rel))
                found.push_back(rel);
        }
        if (!includePrerelease)
            found.erase(std::remove_if(found.begin(), found.end(), [](const Release &x) { return x.prerelease; }), found.end());
        if (found.empty())
        {
            const bool plausible = (v.isObject() && v.find("tag_name")) || v.isArray();
            r.outcome = plausible ? Outcome::NoReleases : Outcome::Malformed;
            r.message = plausible ? "no usable release (drafts and pre-releases are ignored)" : "the answer holds no release";
            return r;
        }
        const Release *best = &found[0];
        for (const Release &x : found)
            if (compareVersions(x.version, best->version) > 0)
                best = &x;
        r.release = *best;
        if (!installed.ok)
        { // an installed build with no readable version never claims an update
            r.outcome = Outcome::UpToDate;
            r.message = "the installed version is unknown";
            return r;
        }
        r.outcome = compareVersions(best->version, installed) > 0 ? Outcome::Available : Outcome::UpToDate;
        r.message = r.outcome == Outcome::Available ? "newer release " + best->tag : "up to date (" + installed.text + ")";
        return r;
    }

    std::string plainNotes(const std::string &md, int maxLines, size_t maxChars)
    {
        std::istringstream in(md);
        std::string line, out;
        int lines = 0;
        bool fence = false;
        while (lines < maxLines && std::getline(in, line))
        {
            line = trim(line);
            if (line.rfind("```", 0) == 0)
            {
                fence = !fence;
                continue;
            }
            if (fence || line.empty() || line.rfind("---", 0) == 0)
                continue;
            size_t i = 0;
            while (i < line.size() && (line[i] == '#' || line[i] == '>'))
                ++i;
            if (i < line.size() && (line[i] == '-' || line[i] == '*' || line[i] == '+') && i + 1 < line.size() && line[i + 1] == ' ')
                line = "- " + trim(line.substr(i + 1));
            else
                line = trim(line.substr(i));
            std::string flat; // [text](url) -> text; * _ ` dropped
            for (size_t k = 0; k < line.size(); ++k)
            {
                if (line[k] == '[')
                {
                    const size_t close = line.find("](", k);
                    const size_t end = close == std::string::npos ? close : line.find(')', close);
                    if (end != std::string::npos)
                    {
                        flat += line.substr(k + 1, close - k - 1);
                        k = end;
                        continue;
                    }
                }
                if (line[k] != '*' && line[k] != '`' && line[k] != '_')
                    flat += line[k];
            }
            flat = trim(flat);
            if (flat.empty())
                continue;
            out += flat + "\n";
            ++lines;
        }
        if (out.size() > maxChars)
        {
            out.resize(maxChars);
            out += "...";
        }
        while (!out.empty() && out.back() == '\n')
            out.pop_back();
        return out;
    }

    std::string fullNotes(const std::string &md, size_t maxChars)
    {
        std::string out = plainNotes(md, 100000, std::string::npos);
        if (out.size() > maxChars)
        {
            size_t cut = out.rfind('\n', maxChars);
            if (cut == std::string::npos || cut < maxChars / 2)
                cut = maxChars;
            out.resize(cut);
            out += "\n...";
        }
        return out;
    }

    std::vector<std::string> wrapText(const std::string &text, size_t columns)
    {
        std::vector<std::string> lines;
        if (columns == 0)
            columns = 1;
        std::istringstream in(text);
        std::string raw;
        while (std::getline(in, raw))
        {
            if (!raw.empty() && raw.back() == '\r')
                raw.pop_back();
            std::string cur;
            std::istringstream words(raw);
            std::string w;
            while (words >> w)
            {
                while (w.size() > columns)
                {
                    if (!cur.empty())
                        lines.push_back(cur), cur.clear();
                    lines.push_back(w.substr(0, columns));
                    w.erase(0, columns);
                }
                if (cur.empty())
                    cur = w;
                else if (cur.size() + 1 + w.size() <= columns)
                    cur += " " + w;
                else
                    lines.push_back(cur), cur = w;
            }
            lines.push_back(cur);
        }
        return lines;
    }

    std::string bannerTitle(const Release &r)
    {
        if (r.fromMain)
            return "New commit on main: " + (r.commit.size() >= 7 ? r.commit.substr(0, 7) : r.tag);
        return "Update available: " + (r.tag.empty() ? std::string("v") + r.version.text : r.tag);
    }

    bool pageUrlAllowed(const std::string &u)
    {
        const std::string host = kPageHost;
        return u.size() > host.size() && u.compare(0, host.size(), host) == 0 && u.find_first_of(" \t\r\n\"'<>") == std::string::npos;
    }

    State loadState(const std::filesystem::path &file)
    {
        State s;
        std::ifstream in(file, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        J::Value v;
        std::string err;
        if (!in || !J::parse(ss.str(), v, err) || !v.isObject())
            return s;
        s.lastCheck = (int64_t)v.number("last_check", 0);
        s.retryAfter = (int64_t)v.number("retry_after", 0);
        s.lastTag = v.string("last_tag");
        s.dismissedTag = v.string("dismissed_tag");
        s.lastChannel = v.string("last_channel");
        return s;
    }

    bool saveState(const std::filesystem::path &file, const State &s)
    {
        J::Value v = J::Value::makeObject();
        v.set("last_check", J::Value::makeNumber((double)s.lastCheck));
        v.set("retry_after", J::Value::makeNumber((double)s.retryAfter));
        v.set("last_tag", J::Value::makeString(s.lastTag));
        v.set("dismissed_tag", J::Value::makeString(s.dismissedTag));
        v.set("last_channel", J::Value::makeString(s.lastChannel));
        std::error_code ec;
        if (file.has_parent_path())
            std::filesystem::create_directories(file.parent_path(), ec);
        std::filesystem::path tmp = file;
        tmp += ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            out << J::write(v) << "\n";
            if (!out)
                return false;
        }
        std::filesystem::rename(tmp, file, ec);
        return !ec;
    }

    bool shouldCheck(bool enabled, int64_t now, const State &s)
    {
        if (!enabled)
            return false;
        if (s.lastCheck == 0)
            return true;
        if (s.lastCheck > now || s.retryAfter > now + kIntervalSeconds)
            return true; // the clock went backwards: the stored time means nothing
        const int64_t due = s.retryAfter > 0 ? s.retryAfter : s.lastCheck + kIntervalSeconds;
        return now >= due;
    }

    State afterCheck(State s, int64_t now, const Result &r)
    {
        s.lastCheck = now;
        s.retryAfter = now + (r.outcome == Outcome::NetworkError ? kRetrySeconds : kIntervalSeconds);
        if (r.outcome == Outcome::Available || r.outcome == Outcome::UpToDate)
            s.lastTag = r.release.tag;
        return s;
    }

    bool shouldShowBanner(const Result &r, const State &s)
    {
        return r.outcome == Outcome::Available && !r.release.tag.empty() && r.release.tag != s.dismissedTag &&
               pageUrlAllowed(r.release.pageUrl);
    }
}
