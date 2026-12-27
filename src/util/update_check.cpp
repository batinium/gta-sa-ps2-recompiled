// See update_check.h.
#include "util/update_check.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/str.h" // trim: the shared string helpers

#include "platform/touch/touch_json.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <utility>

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

        int comparePre(const std::string &a, const std::string &b)
        {
            if (a.empty() && b.empty())
                return 0;
            if (a.empty())
                return 1; // a release is newer than its pre-release
            if (b.empty())
                return -1;
            const auto pa = sa_util::split(a, '.'), pb = sa_util::split(b, '.');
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

        std::string &defaultRepo()
        {
            static std::string repo = std::string(kRepoOwner) + "/" + kRepoName;
            return repo;
        }

        std::string lowerText(std::string s)
        {
            for (char &c : s)
                c = (char)std::tolower((unsigned char)c);
            return s;
        }

        // a hex id of at least `minLen` characters, lower case; "" for anything else (the text goes into the banner's logic)
        std::string idValue(const std::string &v, size_t minLen)
        {
            if (v.size() < minLen || v.size() > 64)
                return "";
            for (char c : v)
                if (!std::isxdigit((unsigned char)c))
                    return "";
            return lowerText(v);
        }

        // a whole number of at most 6 digits (a pack's content revision); -1 for anything else
        int revisionValue(const std::string &v)
        {
            if (v.empty() || v.size() > 6)
                return -1;
            for (char c : v)
                if (!std::isdigit((unsigned char)c))
                    return -1;
            return std::atoi(v.c_str());
        }

        // a notes line without its bullet, heading marks, bold and back quotes
        std::string bareLine(const std::string &line)
        {
            std::string t = trim(line);
            size_t i = 0;
            while (i < t.size() && (t[i] == '-' || t[i] == '*' || t[i] == '>' || t[i] == '`' || t[i] == '#' || t[i] == '+' || t[i] == ' '))
                ++i;
            t = t.substr(i);
            std::string out;
            for (char c : t)
                if (c != '*' && c != '`')
                    out += c;
            return trim(out);
        }

        // [sa] Strip the channel only for version comparison. Keep the original tag for links and cache.
        Version channelVersion(const std::string &tag, std::string_view prefix)
        {
            if (prefix.empty())
                return parseVersion(tag);
            if (tag.compare(0, prefix.size(), prefix) != 0)
                return {};
            const auto number = tag.substr(prefix.size());
            if (number.find_first_not_of("0123456789.") != std::string::npos || std::count(number.begin(), number.end(), '.') != 2)
                return {};
            return parseVersion(number);
        }

        bool fillRelease(const J::Value &v, Release &out, std::string_view tagPrefix)
        {
            if (!v.isObject())
                return false;
            const J::Value *draft = v.find("draft");
            if (draft && draft->type == J::Value::Type::Bool && draft->b)
                return false;
            out.tag = v.string("tag_name");
            out.version = channelVersion(out.tag, tagPrefix);
            if (!out.version.ok)
                return false;
            out.name = v.string("name");
            out.pageUrl = v.string("html_url");
            out.prerelease = v.boolean("prerelease", false) || !out.version.pre.empty();
            out.rawNotes = v.string("body");
            out.notes = plainNotes(out.rawNotes);
            out.fullNotes = fullNotes(out.rawNotes);
            out.headline = headlineFromNotes(out.rawNotes);
            out.apkVersion = parseVersion(noteValue(out.rawNotes, "APK"));
            out.packAbi = idValue(noteValue(out.rawNotes, "Pack interface"), 8);
            out.packRevision = revisionValue(noteValue(out.rawNotes, "Pack revision"));
            if (const J::Value *assets = v.find("assets"); assets && assets->isArray())
                for (const J::Value &a : assets->arr)
                    if (a.isObject() && !a.string("name").empty() && !a.string("browser_download_url").empty())
                    {
                        const double size = a.number("size", 0);
                        const bool exact = size >= 0 && size <= 9007199254740991.0 && std::floor(size) == size;
                        out.assets.push_back({a.string("name"), a.string("browser_download_url"),
                                              exact ? static_cast<int64_t>(size) : 0, a.string("digest")});
                    }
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
        const auto parts = sa_util::split(core, '.');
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

    bool validRepoSlug(std::string_view repo)
    {
        const auto slash = repo.find('/');
        if (repo.empty() || repo.size() > 160 || slash == 0 || slash == std::string_view::npos || slash + 1 == repo.size() ||
            repo.find('/', slash + 1) != std::string_view::npos || repo.find("..") != std::string_view::npos ||
            repo.front() == '.' || repo[slash + 1] == '.')
            return false;
        return repo.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_./") == std::string_view::npos;
    }

    std::string repoSlug(const std::string &repoIn)
    {
        std::string repo = repoIn;
        if (repo.empty())
            if (const char *e = sa_env::nonEmpty("SA_UPDATE_REPO"))
                repo = e;
        if (repo.empty())
            repo = defaultRepo();
        return validRepoSlug(repo) ? repo : defaultRepo();
    }

    void setDefaultRepo(const std::string &repo) { defaultRepo() = repo; }

    std::string url(const std::string &repoIn) { return apiOrigin() + "/repos/" + repoSlug(repoIn) + "/releases?per_page=30"; }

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

    Result evaluate(int status, const std::string &body, const Version &installed, bool includePrerelease, std::string_view tagPrefix)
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
                if (fillRelease(e, rel, tagPrefix))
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
            if (fillRelease(v, rel, tagPrefix))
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

    // [sa] A release on the renamed repository is a manual handoff. Launcher
    // versions have no ordering relative to game versions, even on Android.
    static bool migrationPage(const Release &release)
    {
        return channelVersion(release.tag, "disctailor-v").ok &&
               release.pageUrl == std::string(kPageHost) + kRenamedProject + "/releases/tag/" + release.tag;
    }

    Result transitionResult(int status, const std::string &body, const Version &installed, bool previews, std::string_view platform,
                            bool *repoRenamed)
    {
        if (status != 200)
            return evaluate(status, "", installed, previews);
        J::Value rows;
        std::string error;
        if (!J::parse(body, rows, error) || !rows.isArray())
            return {Outcome::Malformed, {}, "Invalid release list"};
        Release selected;
        // [sa] GitHub rewrites the URLs of historical tags at rename, even while no
        // launcher has shipped. The issue editor can move before any installer does.
        const auto prior = std::string(kPageHost) + kOriginalProject + "/releases/tag/";
        const auto shared = std::string(kPageHost) + kRenamedProject + "/releases/";
        bool sawOriginal = false, sawRenamed = false, installedOnShared = false;
        J::Value original = J::Value::makeArray();
        for (const auto &row : rows.arr)
        {
            const auto tag = row.string("tag_name");
            const auto page = row.string("html_url");
            if (tag.empty() || row.boolean("draft", false))
                continue;
            if (page == prior + tag)
            {
                sawOriginal = sawOriginal || parseVersion(tag).ok;
                original.arr.push_back(row);
                continue;
            }
            if (page != shared + "tag/" + tag)
                continue;
            if (parseVersion(tag).ok)
            {
                sawRenamed = true;
                // An old game tag on the renamed repo is never a replacement installer.
                if (installed.ok && tag == "v" + installed.text && !row.boolean("prerelease", false))
                    installedOnShared = true;
                continue;
            }
            if (channelVersion(tag, "disctailor-v").ok)
                sawRenamed = true;
            Release candidate;
            if (row.boolean("draft", true) || row.boolean("prerelease", true) ||
                !fillRelease(row, candidate, "disctailor-v") || candidate.prerelease || !migrationPage(candidate))
                continue;
            const auto base = shared + "download/" + tag + "/";
            const auto apk = "DiscTailor-" + candidate.version.text + "-android.apk";
            if (platform.empty())
                continue;
            const auto desktop = "DiscTailor-launcher-" + candidate.version.text + "-" + std::string(platform) + ".zip";
            const bool ready = std::any_of(candidate.assets.begin(), candidate.assets.end(), [&](const Asset &asset) {
                if (asset.size <= 0 || asset.url != base + asset.name)
                    return false;
                return asset.name == (platform == "android" ? apk : desktop);
            });
            if (ready && (!selected.version.ok || compareVersions(candidate.version, selected.version) > 0))
                selected = std::move(candidate);
        }
        if (repoRenamed && (sawOriginal || sawRenamed))
            *repoRenamed = sawRenamed;
        if (!selected.version.ok)
        {
            if (installedOnShared)
                return {Outcome::UpToDate, {}, "Installed game release retained after rename"};
            if (!original.arr.empty() && !sawRenamed)
                return evaluate(status, J::write(original), installed, previews);
            return {Outcome::NoReleases, {}, "No compatible release"};
        }
        Release link;
        link.manualMove = true;
        link.tag = selected.tag;
        link.version = selected.version;
        link.pageUrl = selected.pageUrl;
        link.headline = link.notes = "Download DiscTailor separately. Back up your saves and keep the original installation until you can load them.";
        return {Outcome::Available, link, "DiscTailor is available"};
    }

    bool readAnnouncement(const std::string &body, Announcement &out)
    {
        J::Value root;
        std::string error;
        if (body.empty() || body.size() > 4096 || !J::parse(body, root, error) || !root.isObject() ||
            root.number("schema", 0) != 1 || root.obj.size() != 4)
            return false;
        const auto id = root.string("id"), text = root.string("message");
        const double expires = root.number("expires", -1);
        if (id.empty() || id.size() > 64 || id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_") != std::string::npos ||
            text.size() > 120 || std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; }) ||
            !root.find("message") || !root.find("message")->isString() ||
            !(expires >= 0 && expires <= 4102444800.0 && std::floor(expires) == expires))
            return false;
        out = {id, text, static_cast<int64_t>(expires)};
        return true;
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

    std::string noteValue(const std::string &markdown, const std::string &key)
    {
        const std::string want = lowerText(key);
        std::istringstream in(markdown);
        std::string line;
        bool fence = false;
        while (std::getline(in, line))
        {
            if (trim(line).rfind("```", 0) == 0)
            {
                fence = !fence;
                continue;
            }
            if (fence)
                continue;
            const std::string t = bareLine(line);
            if (t.size() <= want.size() || lowerText(t.substr(0, want.size())) != want)
                continue;
            size_t at = want.size();
            while (at < t.size() && t[at] == ' ')
                ++at;
            if (at >= t.size() || t[at] != ':')
                continue;
            std::istringstream words(t.substr(at + 1));
            std::string value;
            words >> value;
            return value;
        }
        return "";
    }

    std::string headlineFromNotes(const std::string &markdown)
    {
        const std::string plain = plainNotes(markdown, 1000, std::string::npos);
        std::istringstream in(plain);
        std::string line, first;
        while (std::getline(in, line))
        {
            line = trim(line);
            if (first.empty())
                first = line;
            if (lowerText(line.substr(0, 7)) == "new in ")
            {
                const size_t colon = line.find(':');
                const Version v = colon == std::string::npos ? Version{} : parseVersion(line.substr(7, colon - 7));
                if (v.ok && !trim(line.substr(colon + 1)).empty())
                {
                    first = trim(line.substr(colon + 1));
                    break;
                }
            }
        }
        if (first.size() > 240)
        {
            first.resize(240);
            first += "...";
        }
        return first;
    }

    bool apkIsNewer(const Release &r, const Version &installed)
    {
        return r.apkVersion.ok && installed.ok && compareVersions(r.apkVersion, installed) > 0;
    }

    PackAdvice packAdvice(const Release &r, const std::string &packAbi, int packRevision)
    {
        if (packAbi.empty() || r.packAbi.empty())
            return PackAdvice::Unknown;
        if (lowerText(packAbi) != r.packAbi)
            return PackAdvice::Remake;
        return r.packRevision > packRevision ? PackAdvice::Remake : PackAdvice::Keep;
    }

    std::string newsSentence(const std::string &fileText, const Version &installed)
    {
        std::istringstream in(fileText);
        std::string line;
        std::getline(in, line);
        line = trim(line);
        const size_t colon = line.find(':');
        if (colon == std::string::npos || !installed.ok)
            return "";
        const Version v = parseVersion(line.substr(0, colon));
        const std::string sentence = trim(line.substr(colon + 1));
        return v.ok && compareVersions(v, installed) == 0 && sentence.size() <= 240 ? sentence : "";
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

    State loadState(const std::filesystem::path &file, std::string_view tagPrefix, bool transition)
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
        s.lastChannel = v.string("last_channel");
        s.lastRun = v.string("last_run");
        s.repoRenamed = transition && v.boolean("project_renamed", false);
        // an old file's "dismissed_tag" is ignored: nothing is dismissed any more
        Release &k = s.known;
        k.tag = v.string("known_tag");
        k.pageUrl = v.string("known_url");
        k.manualMove = transition && migrationPage(k);
        s.repoRenamed = s.repoRenamed || k.manualMove; // cached handoff from a previous build
        k.version = channelVersion(k.tag, k.manualMove ? "disctailor-v" : tagPrefix);
        if (!k.version.ok)
            k = Release{};
        else
        {
            k.headline = v.string("known_headline");
            k.apkVersion = parseVersion(v.string("known_apk"));
            k.packAbi = idValue(v.string("known_pack_abi"), 8);
            k.packRevision = revisionValue(v.string("known_pack_revision"));
        }
        return s;
    }

    bool saveState(const std::filesystem::path &file, const State &s)
    {
        J::Value v = J::Value::makeObject();
        v.set("last_check", J::Value::makeNumber((double)s.lastCheck));
        v.set("retry_after", J::Value::makeNumber((double)s.retryAfter));
        v.set("last_tag", J::Value::makeString(s.lastTag));
        v.set("last_channel", J::Value::makeString(s.lastChannel));
        if (s.repoRenamed)
            v.set("project_renamed", J::Value::makeBool(true));
        const std::pair<const char *, std::string> more[] = {
            {"last_run", s.lastRun},
            {"known_tag", s.known.tag},
            {"known_url", s.known.pageUrl},
            {"known_headline", s.known.headline},
            {"known_apk", s.known.apkVersion.ok ? s.known.apkVersion.text : ""},
            {"known_pack_abi", s.known.packAbi},
            {"known_pack_revision", s.known.packRevision >= 0 ? std::to_string(s.known.packRevision) : std::string()},
        };
        for (const auto &kv : more)
            v.set(kv.first, J::Value::makeString(kv.second));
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
        if (r.outcome == Outcome::Available && !r.release.fromMain)
        { // what the banner says when there is no connection the next time (only the fields it needs)
            Release &k = s.known;
            k = Release{};
            k.manualMove = r.release.manualMove;
            k.tag = r.release.tag, k.version = r.release.version, k.pageUrl = r.release.pageUrl, k.headline = r.release.headline;
            k.apkVersion = r.release.apkVersion, k.packAbi = r.release.packAbi, k.packRevision = r.release.packRevision;
        }
        else if (r.outcome == Outcome::UpToDate || r.outcome == Outcome::NoReleases || r.release.fromMain)
            s.known = Release{}; // nothing newer is out (a failed answer keeps what was known)
        return s;
    }

    Banner bannerFor(const Result &r, const State &s, const Version &installed, bool apkOnly)
    {
        Banner b;
        const Release *rel = nullptr;
        if (r.outcome == Outcome::Available)
            rel = &r.release;
        else if (r.outcome != Outcome::UpToDate && r.outcome != Outcome::NoReleases && !s.known.tag.empty() && s.lastChannel != "main")
        {
            rel = &s.known;
            b.offline = true;
        }
        if (!rel || rel->tag.empty() || !pageUrlAllowed(rel->pageUrl))
            return b;
        if (!rel->manualMove && !rel->fromMain && (!installed.ok || !rel->version.ok || compareVersions(rel->version, installed) <= 0))
            return b; // the player has updated: it goes by itself
        if (apkOnly && !rel->manualMove && !apkIsNewer(*rel, installed))
            return b;
        b.show = true;
        b.release = *rel;
        return b;
    }

    bool newsDue(const State &s, const std::string &installedText, bool usedBefore)
    {
        const Version now = parseVersion(installedText);
        if (!now.ok || s.lastRun == installedText)
            return false;
        if (s.lastRun.empty())
            return usedBefore || s.lastCheck != 0; // an install that ran its update check before this field existed has been used; a new one has not
        const Version before = parseVersion(s.lastRun);
        return !before.ok || compareVersions(now, before) > 0;
    }

    State afterNews(State s, const std::string &installedText)
    {
        s.lastRun = installedText;
        return s;
    }
}
