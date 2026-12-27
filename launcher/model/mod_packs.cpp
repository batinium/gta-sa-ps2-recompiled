#include "mod_packs.h"

#include "json.h"
#include "mods_native.h"
#ifdef SA_LAUNCHER_CATALOGUE_HEADER
#include SA_LAUNCHER_CATALOGUE_HEADER // this game's entries (tools/mod_packs.py header --game G; launcher/CMakeLists.txt SA_CATALOGUE_HEADER)
#else
namespace launcher::modpacks
{ // a game without a catalogue: no entries
    inline constexpr long kBundledSerial = 0;
    inline const char *const kRecipePieces[] = {nullptr};
}
#endif

#include "../core/game.h"
#include "../core/text.h"
#include "../../src/core/mods/mod_external.h"
#include "../../src/core/mods/mod_install.h"
#include "../../src/util/str.h"
#include "../../src/util/update_check.h"
#include "../../src/util/zip.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>

namespace launcher::modpacks
{
    namespace fs = std::filesystem;

    namespace
    {
        using sa_util::contains;
        using sa_util::lower;

        long optionalMb(const Json &j)
        {
            return j.type() == Json::Type::Number && j.num() > 0 ? static_cast<long>(j.num()) : -1;
        }

        bool textOk(const std::string &s, size_t limit)
        {
            if (s.empty() || s.size() > limit)
                return false;
            for (unsigned char c : s)
                if (c < 32 || std::string("`$<>{}|\\").find(static_cast<char>(c)) != std::string::npos)
                    return false;
            return true;
        }

        std::vector<std::string> titlesOf(const Json &j)
        {
            std::vector<std::string> out;
            for (size_t i = 0; i < j["titles"].size(); ++i)
                out.push_back(j["titles"][i].str());
            return out;
        }

        bool statusOk(const std::string &s) { return s == "works" || s == "partly" || s == "not_yet" || s == "untested"; }

        // false: the reason in `why`
        bool readRecipe(const Json &j, Recipe &r, std::string &why)
        {
            r.id = j["id"].str();
            r.name = j["name"].str();
            r.version = j["version"].str();
            if (j["format"].num() != 1)
                return why = "format", false;
            if (r.id.size() < 3 || !textOk(r.name, 120) || (!r.version.empty() && !textOk(r.version, 120)) || !textOk(j["summary"].str(), 600))
                return why = "text", false;
            r.summary = j["summary"].str();
            r.mod = j["kind"].str() == "mod";
            for (size_t i = 0; i < j["known_issues"].size(); ++i)
                r.knownIssues.push_back(j["known_issues"][i].str());
            for (const std::string &issue : r.knownIssues)
                if (!textOk(issue, 200))
                    return why = "a known issue", false;
            for (size_t i = 0; i < j["steps"].size(); ++i)
            {
                const std::string what = j["steps"][i]["do"].str(), file = j["steps"][i]["file"].str(), part = j["steps"][i]["part"].str();
                if (what == "whole_archive" && file.empty() && !j["steps"][i].has("part"))
                    r.wholeArchive = true;
                else if (what == "whole_archive" && file.empty() && textOk(part, 80)) // of this part alone
                    r.archiveOf.push_back(part);
                else if (what == "leave_out" && !file.empty() && file != "." && file != ".." && file.find_first_of("/\\:*?\"<>|") == std::string::npos)
                    r.leaveOut.push_back(file);
                else
                    return why = "a step", false;
            }
            r.credits = j["credits"].str();
            r.performanceNote = j["performance_note"].str();
            r.pageNote = j["page_note"].str();
            r.category = j["category"].str(); // never a reason to refuse: a newer list may have one this launcher does not know
            r.tag = j["tag"].str(); // a short name in a chip on the card
            if (!r.tag.empty() && !textOk(r.tag, 16))
                return why = "tag", false;
            for (size_t i = 0; i < j["authors"].size(); ++i)
                r.authors.push_back(j["authors"][i].str());
            if (r.authors.empty())
                return why = "authors", false;
            r.titles = titlesOf(j);
            if (j.has("titles") && (r.titles.empty() || !std::all_of(r.titles.begin(), r.titles.end(), [](const std::string &t) { return textOk(t, 16); })))
                return why = "titles", false;
            r.page = j["page"].str();
            r.authorPage = j["page_is"].str() != "mod";
            for (size_t i = 0; i < j["replaces"].size(); ++i)
                r.replaces.push_back(j["replaces"][i].str());
            if (!r.page.empty() && !linkOk(r.page))
                return why = "the link is not a plain https link", false;
            if (r.page.empty() && r.pageNote.empty())
                return why = "no link and no note", false;
            r.downloadMb = optionalMb(j["download_mb"]);
            r.unpackedMb = optionalMb(j["unpacked_mb"]);
            r.minMemoryMb = optionalMb(j["min_memory_mb"]);
            const Json &rec = j["recognise"];
            r.layout = rec["layout"].str();
            for (size_t i = 0; i < rec["folder_names"].size(); ++i)
                r.folderNames.push_back(rec["folder_names"][i].str());
            for (size_t i = 0; i < rec["file_names"].size(); ++i)
                r.fileNames.push_back(rec["file_names"][i].str());
            for (size_t i = 0; i < rec["inside"].size(); ++i)
                r.inside.push_back(rec["inside"][i].str());
            r.minNames = rec.has("min_names") ? static_cast<int>(rec["min_names"].num(1)) : 1;
            r.sizeMbMin = optionalMb(rec["size_mb_min"]);
            r.sizeMbMax = optionalMb(rec["size_mb_max"]);
            if ((r.layout != "game_folder" && r.layout != "any" && r.layout != "single") || (r.folderNames.empty() && r.fileNames.empty()))
                return why = "recognise", false;
            for (const char *p : {"windows", "macos", "linux", "android", "ios"})
                r.platforms.emplace_back(p, j["platforms"][p].str());
            for (size_t i = 0; i < j["parts"].size(); ++i)
            {
                const Json &p = j["parts"][i];
                Part part;
                part.match = p["match"].str();
                part.main = p["main"].boolean();
                part.status = p["status"].str();
                part.leaveOff = p["leave_off"].boolean();
                part.priority = p.has("priority") ? static_cast<int>(p["priority"].num()) : -1;
                part.note = p["note"].str();
                part.onlyWith = p["only_with"].str();
                part.choice = p["choice"].boolean();
                part.unpackedMb = optionalMb(p["unpacked_mb"]);
                part.memoryMb = optionalMb(p["memory_mb"]);
                if (!statusOk(part.status) || (!part.note.empty() && !textOk(part.note, 200)) || part.match.find('/') != std::string::npos ||
                    (part.choice && (part.match.empty() || part.unpackedMb < 0)) ||
                    (p.has("only_with") && (!textOk(part.onlyWith, 80) || part.match.empty() || !part.leaveOff || part.main || (part.status != "works" && part.status != "untested"))))
                    return why = "a part", false;
                r.parts.push_back(part);
            }
            if (r.parts.empty())
                return why = "parts", false;
            for (size_t i = 0; i < j["never_installed"].size(); ++i)
                r.never.emplace_back(j["never_installed"][i]["what"].str(), j["never_installed"][i]["note"].str());
            return true;
        }

        // "needs_launcher": "0.1.4" against the version this was built as (launcher/CMakeLists.txt)
        bool newerThanMe(const std::string &needs)
        {
            const std::string mine = std::to_string(SA_VERSION_MAJOR) + "." + std::to_string(SA_VERSION_MINOR) + "." + std::to_string(SA_VERSION_PATCH);
            const update::Version want = update::parseVersion(needs);
            return want.ok && update::compareVersions(want, update::parseVersion(mine)) > 0;
        }

        struct Loaded
        {
            std::vector<Recipe> recipes;
            std::vector<Waiting> waiting;
            std::vector<std::string> problems;
            long serial = kBundledSerial;
        };
        void readList(const Json &docs, Loaded &l)
        {
            for (size_t i = 0; i < docs.size(); ++i)
            {
                Recipe r;
                std::string why;
                // before the rules: a newer entry may well use something this build's rules do not know
                const std::string needs = docs[i]["needs_launcher"].str(), name = docs[i]["name"].str();
                if (!needs.empty() && newerThanMe(needs))
                {
                    if (textOk(name, 120))
                        l.waiting.push_back({docs[i]["id"].str(), name, needs, docs[i]["kind"].str() == "mod", titlesOf(docs[i])});
                    continue;
                }
                if (readRecipe(docs[i], r, why))
                    l.recipes.push_back(std::move(r));
                else
                    l.problems.push_back(docs[i]["id"].str() + ": " + why);
            }
        }
        const Loaded &bundled()
        {
            static const Loaded all = [] {
                Loaded l;
                std::string text;
                for (const char *const *p = kRecipePieces; *p; ++p)
                    text += *p;
                bool ok = false;
                const Json docs = Json::parse(text, &ok);
                if (ok)
                    readList(docs, l);
                else
                    l.problems.push_back("the recipes cannot be read");
                return l;
            }();
            return all;
        }
        Loaded &loadedRecipes()
        {
            static Loaded current = bundled();
            return current;
        }
    }

    const std::vector<Recipe> &recipes() { return loadedRecipes().recipes; }
    const std::vector<std::string> &problems() { return loadedRecipes().problems; }
    long serial() { return loadedRecipes().serial; }
    const std::vector<Waiting> &newerEntries() { return loadedRecipes().waiting; }

    bool useFetchedCatalogue(const std::string &text, std::string *why)
    {
        auto no = [&](const char *reason) {
            if (why)
                *why = reason;
            return false;
        };
        bool ok = false;
        const Json root = Json::parse(text, &ok);
        const bool shared = root.has("projects");
        const Json &doc = shared ? root["projects"][core::kGame.id] : root;
        // A shared list always names the project twice. Never apply a legacy unnamed list from another slot.
        if (shared && (root["schema"].num() != 1 || doc["game"].str() != core::kGame.id))
            return no("missing or mismatched project catalogue");
        const double serialValue = doc["serial"].num();
        if (!ok || doc["format"].num() != 1 || !(serialValue >= 1 && serialValue <= 2147483647) ||
            serialValue != static_cast<long>(serialValue))
            return no("not a catalogue this version can read");
        const bool named = doc.has("game");
        if (named ? doc["game"].str() != core::kGame.id : core::kGame.catalogueNamed)
            return no("the list of another game");
        const long number = static_cast<long>(serialValue);
        if (number <= loadedRecipes().serial)
            return no("");
        Loaded online;
        online.serial = number;
        readList(doc["recipes"], online);
        // a list that names this game and has "recipes": [] is meant so (GTA Stories' first one); anything else without an entry is damaged
        const bool empty = named && doc["recipes"].type() == Json::Type::Array && doc["recipes"].size() == 0;
        if (!empty && online.recipes.empty() && online.waiting.empty())
            return no("no entry this version can read");
        // an entry written for a newer launcher: the one this build knows stays
        for (const Recipe &mine : bundled().recipes)
            for (size_t i = 0; i < doc["recipes"].size(); ++i)
                if (doc["recipes"][i]["id"].str() == mine.id &&
                    std::none_of(online.recipes.begin(), online.recipes.end(), [&](const Recipe &r) { return r.id == mine.id; }))
                    online.recipes.push_back(mine);
        auto &w = online.waiting;
        w.erase(std::remove_if(w.begin(), w.end(), [&](const Waiting &e) {
                    return std::any_of(online.recipes.begin(), online.recipes.end(), [&](const Recipe &r) { return r.id == e.id; });
                }),
                w.end());
        loadedRecipes() = std::move(online);
        return true;
    }

    const Recipe *recipeById(const std::string &id)
    {
        for (const Recipe &r : recipes())
            if (r.id == id)
                return &r;
        return nullptr;
    }

    bool forTitle(const std::vector<std::string> &titles, const std::string &open)
    {
        return titles.empty() || std::find(titles.begin(), titles.end(), open) != titles.end();
    }

    std::string recipeBadge(const Recipe &r)
    {
        bool anyWorks = false, mainAllWork = true, untested = false;
        for (const Part &p : r.parts)
        {
            anyWorks = anyWorks || p.status == "works" || p.status == "partly";
            untested = untested || p.status == "untested";
            if (p.main && p.status != "works")
                mainAllWork = false;
        }
        if (!anyWorks)
            return untested ? "untested" : "not_yet";
        return mainAllWork && r.never.empty() ? "works" : "works_in_part";
    }

    const Part *partOfFolder(const Recipe &r, const std::string &folder)
    {
        for (const Part &p : r.parts)
            if (!p.match.empty() && contains(lower(folder), lower(p.match)))
                return &p;
        return nullptr;
    }

    std::string linkHost(const std::string &url)
    {
        if (!linkOk(url))
            return {};
        const size_t start = 8; // after "https://"
        return url.substr(start, url.find_first_of(":/", start) - start);
    }

    bool linkOk(const std::string &url)
    {
        static const std::string scheme = "https://";
        if (url.size() > 300 || url.compare(0, scheme.size(), scheme) != 0)
            return false;
        size_t i = scheme.size();
        const size_t hostStart = i;
        int dots = 0;
        bool labelStart = true;
        for (; i < url.size() && url[i] != '/' && url[i] != ':'; ++i)
        {
            const unsigned char c = static_cast<unsigned char>(url[i]);
            if (c == '.')
            {
                if (labelStart)
                    return false;
                ++dots;
                labelStart = true;
                continue;
            }
            if (!(std::isalnum(c) || c == '-') || (labelStart && c == '-'))
                return false;
            labelStart = false;
        }
        if (labelStart || dots < 1 || i == hostStart)
            return false;
        if (i < url.size() && url[i] == ':')
        {
            size_t d = 0;
            for (++i; i < url.size() && std::isdigit(static_cast<unsigned char>(url[i])); ++i)
                ++d;
            if (d == 0 || d > 5)
                return false;
        }
        for (; i < url.size(); ++i)
        {
            const unsigned char c = static_cast<unsigned char>(url[i]);
            if (c <= 32 || c >= 127 || std::string("\"<>\\^`{|}").find(static_cast<char>(c)) != std::string::npos)
                return false;
        }
        return true;
    }

    namespace
    {
        // a name to compare: lower case, '_' and '-' as spaces (tools/mod_packs.py plain)
        std::string bareName(const std::string &name)
        {
            std::string out;
            for (char c : lower(name))
            {
                if (c == '_' || c == '-')
                    c = ' ';
                if (c != ' ' || (!out.empty() && out.back() != ' '))
                    out += c;
            }
            while (!out.empty() && out.back() == ' ')
                out.pop_back();
            return out;
        }

        // `name` holds `word` as a word of its own ("rosa", not "prosa"), whatever stands between its words
        bool holdsWord(const std::string &name, const std::string &word)
        {
            const std::string base = bareName(name), w = bareName(word);
            auto letter = [&](size_t i) { return i < base.size() && base[i] >= 'a' && base[i] <= 'z'; };
            for (size_t at = base.find(w); !w.empty() && at != std::string::npos; at = base.find(w, at + 1))
                if (!(at > 0 && letter(at - 1)) && !letter(at + w.size()))
                    return true;
            return false;
        }

        // the file's own name holds one of the recipe's file names
        bool named(const Recipe &r, const std::string &fileName)
        {
            const size_t slash = fileName.find_last_of("/\\");
            const std::string base = slash == std::string::npos ? fileName : fileName.substr(slash + 1);
            return std::any_of(r.fileNames.begin(), r.fileNames.end(), [&](const std::string &w) { return holdsWord(base, w); });
        }

        std::vector<std::string> pathParts(const std::string &n)
        {
            std::vector<std::string> parts;
            for (size_t from = 0;;)
            {
                const size_t slash = n.find('/', from);
                parts.push_back(n.substr(from, slash == std::string::npos ? std::string::npos : slash - from));
                if (slash == std::string::npos)
                    return parts;
                from = slash + 1;
            }
        }

        // layout "single" (tools/mod_packs.py only_this_pack): nothing but this pack's mods is in the file
        bool onlyThisPack(const Recipe &r, const std::vector<std::string> &names)
        {
            std::vector<std::vector<std::string>> paths;
            for (const std::string &n : names)
                if (core::modinstall::isModFile(n))
                    paths.push_back(pathParts(n));
            if (paths.empty() || core::modinstall::isGameFolder(names))
                return false;
            auto tree = [](const std::string &folder) { return core::modinstall::isGameTreeFolder(lower(folder)); };
            size_t common = paths[0].size() - 1; // the folders everything shares
            for (const auto &p : paths)
            {
                size_t same = 0;
                while (same < common && same + 1 < p.size() && p[same] == paths[0][same])
                    ++same;
                common = same;
            }
            for (size_t i = 0; i < common; ++i) // a game-tree folder ("models") is inside a mod, not around mods
                if (tree(paths[0][i]) && lower(paths[0][i]) != "modloader")
                    common = i;
            auto holds = [&](const std::string &part) {
                return std::any_of(r.folderNames.begin(), r.folderNames.end(), [&](const std::string &w) { return holdsWord(part, w); });
            };
            if (std::any_of(paths[0].begin(), paths[0].begin() + static_cast<std::ptrdiff_t>(common), holds))
                return true;
            std::map<std::string, bool> groups;
            for (const auto &p : paths)
            {
                const bool folder = p.size() - common > 1 && !tree(p[common]);
                bool &hit = groups[folder ? lower(p[common]) : std::string()];
                hit = hit || std::any_of(p.begin() + static_cast<std::ptrdiff_t>(common), p.end(), holds);
            }
            const bool parts = groups.size() > 1 && std::all_of(groups.begin(), groups.end(), [&](const auto &g) {
                return std::any_of(r.parts.begin(), r.parts.end(), [&](const Part &p) { return !p.match.empty() && contains(g.first, lower(p.match)); });
            });
            return parts || std::all_of(groups.begin(), groups.end(), [](const auto &g) { return g.second; });
        }
    }

    Match match(const Recipe &r, const std::vector<std::string> &names, int64_t sizeBytes, const std::string &fileName, std::string *why)
    {
        if (holdsAll(r, names))
        {
            if (why)
                *why = "files inside";
            return Match::Sure;
        }
        auto say = [&](const std::string &s) {
            if (why)
                *why = s;
        };
        const int64_t mb = sizeBytes < 0 ? -1 : sizeBytes >> 20;
        if (mb >= 0 && ((r.sizeMbMin > 0 && mb < r.sizeMbMin) || (r.sizeMbMax > 0 && mb > r.sizeMbMax)))
        {
            say("the size does not fit");
            return Match::No;
        }
        const bool hint = named(r, fileName);
        if (r.layout == "single")
        {
            if (onlyThisPack(r, names))
                return Match::Sure;
            return hint && !names.empty() && !core::modinstall::isGameFolder(names) ? Match::Likely : Match::No;
        }
        const bool layout = r.layout == "game_folder" ? core::modinstall::isGameFolder(names) : !names.empty();
        std::set<std::string> kids;
        for (const std::string &n : names)
        {
            const std::vector<std::string> parts = pathParts(n);
            for (size_t depth = 0; depth < std::min<size_t>(3, parts.size() >= 2 ? parts.size() - 2 : 0); ++depth)
                if (lower(parts[depth]) == "modloader")
                {
                    kids.insert(lower(parts[depth + 1]));
                    break;
                }
        }
        std::set<std::string> hits;
        for (const std::string &w : r.folderNames)
            for (const std::string &k : kids)
                if (contains(k, w))
                    hits.insert(w);
        if (layout && !r.folderNames.empty() && static_cast<int>(hits.size()) >= r.minNames)
        {
            std::string t = "part folders: ";
            for (const std::string &h : hits)
                t += (t.size() > 14 ? ", " : "") + h;
            say(t);
            return Match::Sure;
        }
        if (layout && hint)
        {
            say("the file name");
            return Match::Likely;
        }
        return Match::No;
    }

    bool packFileNames(const fs::path &source, std::vector<std::string> &names, int64_t &sizeBytes, std::vector<uint64_t> *sizes, std::string *why)
    {
        std::error_code ec;
        names.clear();
        if (sizes)
            sizes->clear();
        sizeBytes = 0;
        if (fs::is_directory(source, ec))
        {
            fs::recursive_directory_iterator it(source, fs::directory_options::skip_permission_denied, ec), end;
            for (; !ec && it != end; it.increment(ec))
            {
                if (it->is_symlink(ec))
                {
                    if (it->is_directory(ec))
                        it.disable_recursion_pending();
                    continue;
                }
                if (it->is_regular_file(ec))
                {
                    names.push_back(sa_util::u8Generic(it->path().lexically_relative(source)));
                    const uint64_t bytes = it->file_size(ec);
                    sizeBytes += static_cast<int64_t>(bytes);
                    if (sizes)
                        sizes->push_back(bytes);
                }
            }
            return true;
        }
        if (!fs::is_regular_file(source, ec))
            return false;
        if (const std::string ext = lower(sa_util::u8(source.extension())); ext == ".7z" || ext == ".rar")
        {
            std::vector<core::modext::Listed> listed;
            if (!core::modinstall::packedFiles(source, listed, {}, why))
                return false;
            sizeBytes = static_cast<int64_t>(fs::file_size(source, ec));
            for (const core::modext::Listed &f : listed)
            {
                names.push_back(f.rel);
                std::replace(names.back().begin(), names.back().end(), '\\', '/');
                if (sizes)
                    sizes->push_back(f.bytes);
            }
            return true;
        }
        std::ifstream in(source, std::ios::binary);
        uint64_t fileSize = 0;
        sa_util::zip::End end;
        std::vector<uint8_t> dir;
        if (!in)
            return false;
        if (!sa_util::zip::openArchive(in, fileSize, end, dir, ~0ull, ~0ull, nullptr).empty()) // null: a zip over 4 GB too
            return false;
        sizeBytes = static_cast<int64_t>(fileSize);
        size_t pos = 0;
        for (uint64_t i = 0; i < end.entries; ++i)
        {
            sa_util::zip::DirEntry e;
            if (sa_util::zip::readDirEntry(dir, pos, e) != sa_util::zip::DirRead::Ok)
                return false;
            std::string n = e.name;
            std::replace(n.begin(), n.end(), '\\', '/');
            if (n.empty() || n.back() == '/')
                continue;
            names.push_back(n);
            if (sizes)
                sizes->push_back(e.size);
        }
        return true;
    }

    std::vector<fs::path> findInDownloads(const fs::path &folder, const Recipe &r)
    {
        std::vector<std::pair<fs::file_time_type, fs::path>> found;
        std::error_code ec;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        {
            if (!it->is_regular_file(ec))
                continue;
            const std::string n = lower(sa_util::u8(it->path().filename()));
            auto endsWith = [&n](const char *x) { const std::string t = x; return n.size() >= t.size() && n.compare(n.size() - t.size(), t.size(), t) == 0; };
            if (!endsWith(".zip") && !endsWith(".7z") && !endsWith(".rar"))
                continue;
            if (named(r, n))
                found.emplace_back(it->last_write_time(ec), it->path());
        }
        std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
        std::vector<fs::path> out;
        for (auto &f : found)
            out.push_back(f.second);
        return out;
    }

    fs::path downloadsFolder()
    {
        if (const char *e = std::getenv("SA_MODS_DOWNLOADS"); e && *e)
            return sa_util::pathOf(e);
#ifdef _WIN32
        const char *home = std::getenv("USERPROFILE");
#else
        const char *home = std::getenv("HOME");
#endif
        return home && *home ? sa_util::pathOf(home) / "Downloads" : fs::path();
    }

    bool holdsAll(const Recipe &r, const std::vector<std::string> &names)
    {
        if (r.inside.empty())
            return false;
        for (const std::string &want : r.inside)
            if (std::none_of(names.begin(), names.end(), [&](const std::string &n) {
                    const std::string l = sa_util::lower(n);
                    return l == want || (l.size() > want.size() && l.compare(l.size() - want.size(), want.size(), want) == 0 && l[l.size() - want.size() - 1] == '/');
                }))
                return false;
        return true;
    }

    std::vector<std::string> recipeInstallArgs(const Recipe &r)
    {
        std::vector<std::string> a = {"--pack-id", r.id, "--pack-name", r.name};
        if (!r.version.empty())
            a.insert(a.end(), {"--pack-version", r.version});
        for (const std::string &text : r.replaces)
            a.insert(a.end(), {"--replace", text});
        for (const Part &p : r.parts)
        {
            if (!p.match.empty() && p.leaveOff)
            {
                a.push_back("--leave-off");
                a.push_back(p.match);
            }
            if (!p.match.empty() && p.priority >= 0)
            {
                a.push_back("--priority");
                a.push_back(p.match + "=" + std::to_string(p.priority));
            }
        }
        for (const std::string &file : r.leaveOut)
            a.insert(a.end(), {"--leave-out", file});
        if (r.wholeArchive)
            a.push_back("--whole-archive");
        for (const std::string &part : r.archiveOf)
            a.insert(a.end(), {"--archive-of", part});
        return a;
    }

    std::vector<core::modinstall::GamePart> packParts(const std::vector<std::string> &names, const std::vector<uint64_t> &sizes, uint64_t &total)
    {
        std::vector<std::pair<std::string, uint64_t>> files;
        uint64_t all = 0;
        for (size_t i = 0; i < names.size() && i < sizes.size(); ++i)
        {
            files.emplace_back(names[i], sizes[i]);
            all += sizes[i];
        }
        std::vector<core::modinstall::GamePart> parts = core::modinstall::gameFolderParts(files);
        total = parts.empty() ? all : 0;
        for (const auto &p : parts)
            total += p.bytes;
        return parts;
    }

    uint64_t partBytes(const std::vector<core::modinstall::GamePart> &parts, const std::string &match)
    {
        uint64_t bytes = 0;
        for (const auto &p : parts)
            bytes += contains(lower(p.name), lower(match)) ? p.bytes : 0;
        return bytes;
    }

    std::string recipeMbText(long mb)
    {
        return mb < 0 ? std::string() : core::sizeText(static_cast<double>(mb) * 1048576.0);
    }

    namespace
    {
        // The inbox installs a file that surely is a catalogue mod with that entry's steps (leave_off parts stay off), the same as
        // launcher/model/tasks_core.cpp withCatalogue does for a file installed any other way.
        bool packForInboxItem(const fs::path &item, core::modinstall::PackOptions &pack)
        {
            std::vector<std::string> names;
            int64_t size = 0;
            if (!packFileNames(item, names, size))
                return false;
            const std::string fileName = sa_util::u8(item.filename());
            for (const Recipe &r : recipes())
                if (r.mod && match(r, names, size, fileName) == Match::Sure)
                {
                    pack.id = r.id, pack.name = r.name, pack.version = r.version, pack.replace = r.replaces, pack.leaveOut = r.leaveOut;
                    pack.wholeArchive = r.wholeArchive, pack.archiveOf = r.archiveOf;
                    for (const Part &p : r.parts)
                    {
                        if (!p.match.empty() && p.leaveOff)
                            pack.leaveOff.push_back(p.match);
                        if (!p.match.empty() && p.priority >= 0)
                            pack.priority.emplace_back(p.match, p.priority);
                    }
                    return true;
                }
            return false;
        }
        [[maybe_unused]] const bool g_registered = (launcher::modsnative::setPackResolver(packForInboxItem), true); // wherever the recipes are linked in
    }
}
