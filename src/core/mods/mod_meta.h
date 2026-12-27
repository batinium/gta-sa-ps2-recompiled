// [sa] Mod Bay text helpers with no game dependencies (checked on a computer by tests/modmgr_meta, tools/modmgr_meta_check.py):
// reading a mod's readme (any of the usual encodings), choosing the readme and the first useful paragraph for the card's
// description, the generated "what it changes" sentence, and writing the player's own title / author / version / description
// into the mod's mod.ini (the archive the mod came from is never touched; mod.ini says which fields were edited).
#pragma once

#include "core/mods/mod_kinds.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "util/str.h" // lowerAscii / trim / appendUtf8: the shared string helpers
#include "util/u8path.h" // u8 / pathOf: a path as UTF-8 text and back

namespace core::modmeta
{
    using sa_util::appendUtf8; // a code point appended as UTF-8 (src/util/str.h)
    using sa_util::lowerAscii; // ASCII letters to lower case (src/util/str.h)
    using sa_util::validUtf8;  // (src/util/str.h)
    using sa_util::trim; // s without the whitespace at both ends (src/util/str.h)

    // Windows-1252 0x80..0x9F
    // dup-ok: Windows-1252 table of this module; the textmod one maps the game's own font table
    inline uint32_t cp1252(unsigned char b)
    {
        static const uint16_t t[32] = {0x20AC, 0x81,   0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D,   0x017D, 0x8F,
                                       0x90,   0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D,   0x017E, 0x0178};
        return b >= 0x80 && b < 0xA0 ? t[b - 0x80] : b;
    }
    // Bytes of a text file -> clean UTF-8: BOMs (UTF-8, UTF-16), UTF-8 as it is, anything else read as Windows-1252 (what the
    // readmes of PC mods are written in). \r\n becomes \n, tabs spaces, other control characters are dropped.
    inline std::string toUtf8(const std::string &bytes)
    {
        std::string out;
        if (bytes.size() >= 2 && ((static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE) ||
                                  (static_cast<unsigned char>(bytes[0]) == 0xFE && static_cast<unsigned char>(bytes[1]) == 0xFF)))
        {
            const bool le = static_cast<unsigned char>(bytes[0]) == 0xFF;
            for (size_t i = 2; i + 1 < bytes.size(); i += 2)
            {
                uint32_t u = le ? (static_cast<unsigned char>(bytes[i]) | static_cast<unsigned char>(bytes[i + 1]) << 8)
                                : (static_cast<unsigned char>(bytes[i]) << 8 | static_cast<unsigned char>(bytes[i + 1]));
                if (u >= 0xD800 && u < 0xDC00 && i + 3 < bytes.size())
                {
                    const uint32_t lo = le ? (static_cast<unsigned char>(bytes[i + 2]) | static_cast<unsigned char>(bytes[i + 3]) << 8)
                                           : (static_cast<unsigned char>(bytes[i + 2]) << 8 | static_cast<unsigned char>(bytes[i + 3]));
                    u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                    i += 2;
                }
                appendUtf8(out, u);
            }
        }
        else
        {
            size_t start = bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF && static_cast<unsigned char>(bytes[1]) == 0xBB &&
                                   static_cast<unsigned char>(bytes[2]) == 0xBF
                               ? 3
                               : 0;
            const std::string body = bytes.substr(start);
            if (validUtf8(body))
                out = body;
            else
                for (unsigned char b : body)
                    appendUtf8(out, cp1252(b));
        }
        std::string clean;
        for (size_t i = 0; i < out.size(); ++i)
        {
            const char c = out[i];
            if (c == '\r')
            {
                if (i + 1 < out.size() && out[i + 1] == '\n')
                    continue;
                clean += '\n';
            }
            else if (c == '\t')
                clean += ' ';
            else if (c == '\n' || static_cast<unsigned char>(c) >= 0x20)
                clean += c;
        }
        return clean;
    }

    // How good a file is as the mod's readme, from its file name alone: 0 = not a readme at all.
    inline int readmeScore(const std::string &leaf)
    {
        const std::string l = lowerAscii(leaf);
        const size_t dot = l.rfind('.');
        const std::string ext = dot == std::string::npos ? "" : l.substr(dot);
        if (!(ext == ".txt" || ext == ".md" || ext == ".nfo" || ext == ".text" || ext.empty() || ext == ".1st"))
            return 0;
        const std::string stem = dot == std::string::npos ? l : l.substr(0, dot);
        if (stem == "readme_modbay")
            return 0; // the file the Mod Bay made itself
        auto has = [&](const char *w) { return stem.find(w) != std::string::npos; };
        for (const char *skip : {"changelog", "change log", "changes", "license", "licence", "copying", "credits", "history", "thanks", "todo", "whatsnew", "notice"})
            if (has(skip))
                return 0;
        if (ext.empty() && !has("readme") && !has("leeme"))
            return 0;
        int s = 40; // some other text file
        for (const char *good : {"readme", "read me", "read_me", "read-me", "leeme", "lisezmoi", "lies mich", "liesmich", "léeme", "info", "about", "description", "descripcion", "descripción", "sobre"})
            if (has(good))
                s = 100 + (stem.rfind(good, 0) == 0 ? 20 : 0);
        for (const char *inst : {"install", "instal", "setup", "instruc", "how to", "howto", "installation"})
            if (has(inst) && s < 100)
                s = 10;
        return s;
    }

    inline size_t countLetters(const std::string &s)
    {
        size_t n = 0;
        for (unsigned char c : s)
            n += std::isalpha(c) || c >= 0x80;
        return n;
    }
    inline std::string cutAtWord(const std::string &s, size_t maxLen)
    {
        if (s.size() <= maxLen)
            return s;
        size_t cut = maxLen;
        while (cut > maxLen / 2 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80)
            --cut;
        const size_t sentence = s.find_last_of(".!?", cut);
        if (sentence != std::string::npos && sentence > maxLen / 2)
            return s.substr(0, sentence + 1);
        const size_t sp = s.find_last_of(' ', cut);
        if (sp != std::string::npos && sp > maxLen / 2)
            cut = sp;
        while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80)
            --cut;
        return s.substr(0, cut) + "...";
    }
    // a line of a readme drawn with letters (the "OOOOOO" bars and "OO   title   OO" frames of old PC mods)
    inline bool isBanner(const std::string &line)
    {
        const auto ink = std::count_if(line.begin(), line.end(), [](unsigned char c) { return !std::isspace(c); });
        const auto bar = std::count_if(line.begin(), line.end(), [](unsigned char c) { return std::ispunct(c) || std::strchr("oOxX0", c); });
        const auto frame = [&](size_t at) { return std::strchr("oOxX0#*|=+", line[at]) && line[at] == line[at + 1]; };
        return ink >= 6 && (bar * 10 >= ink * 9 || (frame(0) && frame(line.size() - 2)));
    }

    // The first paragraph of `text` that says what the mod is: not a heading or a line of decoration, not an instruction
    // ("Install: copy the files ...") when a better one exists, cut to about `maxLen` characters.
    inline std::string firstParagraph(const std::string &text, size_t maxLen = 360)
    {
        std::vector<std::string> paras;
        std::string cur;
        std::istringstream in(text);
        std::string line;
        auto flush = [&] {
            const std::string t = trim(cur);
            if (!t.empty())
                paras.push_back(t);
            cur.clear();
        };
        while (std::getline(in, line))
        {
            line = trim(line);
            if (line.empty())
            {
                flush();
                continue;
            }
            size_t alnum = 0;
            for (unsigned char c : line)
                alnum += std::isalnum(c) || c >= 0x80;
            if (line.size() >= 3 && alnum * 5 < line.size()) // ======= or ------- or *****
                continue;
            if (isBanner(line))
                continue;
            cur += (cur.empty() ? "" : " ") + line;
        }
        flush();
        auto installish = [](const std::string &p) {
            const std::string l = lowerAscii(p);
            // dup-ok: a list of words a readme's instructions start with (in the baseline already); only its shape is like other lists
            for (const char *w : {"install", "instal", "how to", "copy ", "extract", "unzip", "paste ", "requirement", "credit", "thanks", "version", "changelog", "step ",
                                  "1)", "1.", "1 -", "-", "*", "copia", "copie", "para instalar", "requisitos", "creditos", "créditos", "gracias", "contact", "email", "e-mail", "http", "www.", "copyright", "(c)"})
                if (l.rfind(w, 0) == 0)
                    return true;
            return false;
        };
        for (int pass = 0; pass < 2; ++pass)
            for (const std::string &p : paras)
            {
                if (countLetters(p) < 30 || std::count(p.begin(), p.end(), ' ') < 4)
                    continue;
                if (pass == 0 && installish(p))
                    continue;
                return cutAtWord(p, maxLen);
            }
        return std::string();
    }

    // What the mod's own readme looks like for the detail view: the whole text, normalised, at most `maxBytes` of the file.
    inline bool readFileLimited(const std::filesystem::path &p, size_t maxBytes, std::string &out)
    {
        std::ifstream in(p, std::ios::binary);
        if (!in)
            return false;
        out.resize(maxBytes);
        in.read(out.data(), static_cast<std::streamsize>(maxBytes));
        out.resize(static_cast<size_t>(in.gcount()));
        return !out.empty();
    }
    // True when the bytes look like text a person wrote (not a data table or a binary).
    inline bool looksLikeProse(const std::string &utf8)
    {
        if (utf8.size() < 40)
            return false;
        size_t letters = countLetters(utf8), digits = 0, commas = 0;
        for (unsigned char c : utf8)
            digits += std::isdigit(c), commas += c == ',';
        return letters * 10 >= utf8.size() * 5 && commas * 6 < utf8.size() && digits * 3 < utf8.size();
    }
    // The best readme in a mod folder (its top level and its immediate sub folders). False when there is none.
    inline bool findReadme(const std::filesystem::path &dir, std::string &name, std::string &text)
    {
        namespace fs = std::filesystem;
        struct Cand
        {
            int score;
            fs::path path;
        };
        std::vector<Cand> cands;
        std::error_code ec;
        auto scan = [&](const fs::path &d, int penalty) {
            int seen = 0;
            for (fs::directory_iterator it(d, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && seen < 400; it.increment(ec), ++seen)
            {
                std::error_code e2;
                if (!it->is_regular_file(e2))
                    continue;
                const int s = readmeScore(sa_util::u8(it->path().filename()));
                const auto sz = it->file_size(e2);
                if (s > 0 && !e2 && sz > 0 && sz <= 2u * 1024 * 1024)
                    cands.push_back({s - penalty, it->path()});
            }
        };
        scan(dir, 0);
        {
            int subs = 0;
            for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && subs < 40; it.increment(ec))
            {
                std::error_code e2;
                if (it->is_directory(e2))
                {
                    const std::string n = lowerAscii(sa_util::u8(it->path().filename()));
                    if (n == "data" || n == "models" || n == "cleo" || n == "audio" || n == "text")
                        continue; // game folders: their .txt are data, not a readme
                    scan(it->path(), 15);
                    ++subs;
                }
            }
        }
        std::sort(cands.begin(), cands.end(), [](const Cand &a, const Cand &b) { // the same folder gives the same pick on every file system
            return a.score != b.score ? a.score > b.score : lowerAscii(sa_util::u8Generic(a.path)) < lowerAscii(sa_util::u8Generic(b.path));
        });
        for (const Cand &c : cands)
        {
            std::string raw;
            if (!readFileLimited(c.path, 64 * 1024, raw))
                continue;
            const std::string t = toUtf8(raw);
            if (!looksLikeProse(t))
                continue;
            name = sa_util::u8(c.path.filename());
            text = t;
            return true;
        }
        return false;
    }

    // ---- the generated "what it changes" sentence ----
    struct Changes
    {
        std::vector<std::string> vehicles, weapons; // the game's own cars / weapons it replaces (names)
        int newModels = 0, textures = 0, scripts = 0, anims = 0, dataFiles = 0, sounds = 0, archives = 0, pcPlugins = 0;
        int luaScripts = 0, gameFiles = 0; // .lua / .lur; the other file types a game's descriptor names (core/mods/mod_kinds.h)
        bool mainScm = false, scriptImg = false;
    };
    inline std::string listNames(const std::vector<std::string> &v, size_t maxShown = 3)
    {
        std::string s;
        for (size_t i = 0; i < v.size() && i < maxShown; ++i)
            s += (i ? ", " : "") + v[i];
        if (v.size() > maxShown)
            s += ", +" + std::to_string(v.size() - maxShown) + " more";
        return s;
    }
    inline std::string summarize(const Changes &c)
    {
        std::vector<std::string> parts;
        auto plural = [](int n, const char *one, const char *many) { return std::to_string(n) + " " + (n == 1 ? one : many); };
        if (!c.vehicles.empty())
            parts.push_back("Changes " + plural(static_cast<int>(c.vehicles.size()), "model", "models") + " (" + listNames(c.vehicles) + ")");
        if (!c.weapons.empty())
            parts.push_back((parts.empty() ? "Changes " : "") + plural(static_cast<int>(c.weapons.size()), "weapon", "weapons") + " (" + listNames(c.weapons) + ")");
        if (c.newModels)
            parts.push_back((parts.empty() ? "Adds " : "adds ") + plural(c.newModels, "new model or texture", "new models and textures"));
        if (c.textures)
            parts.push_back((parts.empty() ? "Changes " : "changes ") + plural(c.textures, "texture file", "texture files"));
        if (c.scripts)
            parts.push_back((parts.empty() ? "" : "") + plural(c.scripts, "CLEO script", "CLEO scripts"));
        if (c.luaScripts)
            parts.push_back(plural(c.luaScripts, "Lua script", "Lua scripts"));
        if (c.mainScm || c.scriptImg)
        {
            std::string s = "replaces the story script (main.scm";
            s += c.scriptImg ? ", script.img)" : ")";
            parts.push_back(s);
        }
        if (c.anims)
            parts.push_back(plural(c.anims, "animation file", "animation files"));
        if (c.dataFiles)
            parts.push_back("changes " + plural(c.dataFiles, "game data file", "game data files"));
        if (c.sounds)
            parts.push_back(plural(c.sounds, "sound file", "sound files"));
        if (c.archives)
            parts.push_back(plural(c.archives, "model archive", "model archives"));
        if (c.gameFiles)
            parts.push_back((parts.empty() ? "changes " : "") + plural(c.gameFiles, "other game file", "other game files"));
        std::string out;
        for (size_t i = 0; i < parts.size(); ++i)
        {
            std::string p = parts[i];
            if (i == 0 && !p.empty())
                p[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(p[0])));
            out += (i ? ", " : "") + p;
        }
        if (out.empty())
            out = "Nothing the loader can use";
        out += ".";
        if (c.pcPlugins)
            out += " Also holds " + plural(c.pcPlugins, "PC plug-in file", "PC plug-in files") + " (.asi / .dll: skipped, they never run here).";
        return out;
    }

    // ---- the player's own metadata, kept in the mod's mod.ini ----
    // Sets (or, with an empty value, removes) keys of `iniPath`; other lines stay as they were. Written through a temporary
    // file, so a failed write leaves the old file. `edited=` lists the fields the player changed by hand.
    inline std::vector<std::string> splitCommas(const std::string &s)
    {
        std::vector<std::string> out;
        std::stringstream ss(s);
        std::string t;
        while (std::getline(ss, t, ','))
            if (!trim(t).empty())
                out.push_back(trim(t));
        return out;
    }
    inline std::string iniGet(const std::filesystem::path &ini, const std::string &key)
    {
        std::ifstream in(ini);
        std::string line, found;
        while (std::getline(in, line))
        {
            line = trim(line);
            if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[')
                continue;
            const size_t eq = line.find('=');
            if (eq == std::string::npos || lowerAscii(trim(line.substr(0, eq))) != key)
                continue;
            found = trim(line.substr(eq + 1));
            if (found.size() >= 2 && found.front() == '"' && found.back() == '"')
                found = found.substr(1, found.size() - 2);
        }
        return found;
    }
    // fields: {"name", "author", "version", "description"} -> new text (single line). Returns false (and `why`) on a write failure.
    inline bool saveMeta(const std::filesystem::path &dir, const std::vector<std::pair<std::string, std::string>> &fields, std::string &why)
    {
        namespace fs = std::filesystem;
        const fs::path ini = dir / "mod.ini";
        std::vector<std::string> lines;
        {
            std::ifstream in(ini, std::ios::binary);
            std::string line;
            while (std::getline(in, line))
            {
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                lines.push_back(line);
            }
        }
        std::vector<std::string> edited = splitCommas(iniGet(ini, "edited"));
        auto setKey = [&](const std::string &key, const std::string &value) {
            bool placed = false;
            for (size_t i = 0; i < lines.size();)
            {
                const std::string t = trim(lines[i]);
                const size_t eq = t.find('=');
                const bool match = !t.empty() && t[0] != ';' && t[0] != '#' && t[0] != '[' && eq != std::string::npos && lowerAscii(trim(t.substr(0, eq))) == key;
                if (!match)
                {
                    ++i;
                    continue;
                }
                if (value.empty() || placed)
                    lines.erase(lines.begin() + static_cast<long>(i));
                else
                {
                    lines[i] = key + "=" + value;
                    placed = true;
                    ++i;
                }
            }
            if (!placed && !value.empty())
            {
                // before the first [section], so the key stays a top-level one
                size_t at = lines.size();
                for (size_t i = 0; i < lines.size(); ++i)
                    if (!trim(lines[i]).empty() && trim(lines[i])[0] == '[')
                    {
                        at = i;
                        break;
                    }
                lines.insert(lines.begin() + static_cast<long>(at), key + "=" + value);
            }
        };
        for (const auto &kv : fields)
        {
            std::string v;
            for (char c : kv.second)
                v += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
            v = trim(v);
            setKey(kv.first, v);
            edited.erase(std::remove(edited.begin(), edited.end(), kv.first), edited.end());
            if (!v.empty())
                edited.push_back(kv.first);
        }
        std::string joined;
        for (const std::string &e : edited)
            joined += (joined.empty() ? "" : ",") + e;
        setKey("edited", joined);
        const fs::path tmp = dir / "mod.ini.tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out)
            {
                why = "cannot write " + sa_util::u8(tmp);
                return false;
            }
            for (const std::string &l : lines)
                out << l << "\n";
            if (!out.good())
            {
                why = "write failed";
                return false;
            }
        }
        std::error_code ec;
        fs::rename(tmp, ini, ec);
        if (ec)
        {
            fs::remove(tmp, ec);
            why = "cannot replace mod.ini";
            return false;
        }
        return true;
    }

    // ---- install-time description (one code path for the game's installer, the launcher's, and `mods describe`) ----
    constexpr const char *kAboutFile = "readme_modbay.txt"; // starts with "readme": the loader never treats it as a mod file
    // What the files of a mod folder say it does, from names and extensions only (sorted, so the same folder always gives the
    // same words): no game tables, no reading of archives.
    inline Changes scanChanges(const std::filesystem::path &dir)
    {
        namespace fs = std::filesystem;
        std::vector<std::string> rels;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && rels.size() < 50000; it.increment(ec))
        {
            std::error_code e2;
            if (it->is_regular_file(e2))
                rels.push_back(lowerAscii(sa_util::u8Generic(fs::relative(it->path(), dir, e2))));
        }
        std::sort(rels.begin(), rels.end());
        Changes c;
        std::vector<std::string> models;
        for (const std::string &r : rels)
        {
            const size_t sl = r.rfind('/'), dot = r.rfind('.');
            const std::string leaf = sl == std::string::npos ? r : r.substr(sl + 1);
            const std::string ext = dot == std::string::npos || (sl != std::string::npos && dot < sl) ? "" : r.substr(dot);
            const std::string stem = ext.empty() ? leaf : leaf.substr(0, leaf.size() - ext.size());
            if (r == kAboutFile)
                continue;
            if (ext == ".dff")
                models.push_back(stem);
            else if (ext == ".txd")
                ++c.textures;
            else if (ext == ".cs" || ext == ".csa" || ext == ".csi")
                ++c.scripts;
            else if (leaf == "main.scm")
                c.mainScm = true;
            else if (leaf == "script.img")
                c.scriptImg = true;
            else if (ext == ".img" && leaf != "carrec.img")
                ++c.archives;
            else if (ext == ".ifp")
                ++c.anims;
            else if (ext == ".wav" || ext == ".mp3" || ext == ".ogg")
                ++c.sounds;
            else if ((ext == ".ide" || ext == ".ipl" || ext == ".dat" || ext == ".cfg" || ext == ".zon") &&
                     (r.rfind("data/", 0) == 0 || r.find("/data/") != std::string::npos || sl == std::string::npos))
                ++c.dataFiles;
            else if (ext == ".asi" || ext == ".dll" || ext == ".exe" || ext == ".cleo")
                ++c.pcPlugins;
            else if (ext == ".lua" || ext == ".lur")
                ++c.luaScripts;
            else if (core::modkinds::isOfGame(ext))
                ++c.gameFiles;
        }
        models.erase(std::unique(models.begin(), models.end()), models.end());
        c.vehicles = models;
        return c;
    }
    struct About
    {
        std::string summary, source, readme;
    };
    // Reads readme_modbay.txt (written by describeFolder).
    inline bool readAbout(const std::filesystem::path &dir, About &out)
    {
        std::ifstream in(dir / kAboutFile, std::ios::binary);
        if (!in)
            return false;
        std::string line, text;
        bool body = false;
        out = About();
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (body)
                text += line + "\n";
            else if (line == "----")
                body = true;
            else if (line.rfind("summary: ", 0) == 0)
                out.summary = line.substr(9);
            else if (line.rfind("source: ", 0) == 0)
                out.source = line.substr(8);
        }
        out.readme = text;
        return true;
    }
    // Describes a mod folder once: writes readme_modbay.txt (summary, the readme's name and its whole normalised text) and, when
    // mod.ini has no description of the player's or the author's, `description=` (the readme's first useful paragraph, else the
    // summary) with `description_source=`. Does nothing when readme_modbay.txt is there (idempotent) unless `force`; a description
    // the player edited (edited=description) or that the mod's own mod.ini / mod.json gives is never replaced. True when files were written.
    inline bool describeFolder(const std::filesystem::path &dir, bool force = false)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (!fs::is_directory(dir, ec) || (!force && fs::exists(dir / kAboutFile, ec)))
            return false;
        std::string rname, rtext;
        findReadme(dir, rname, rtext);
        const Changes ch = scanChanges(dir);
        const std::string summary = summarize(ch);
        const std::string para = firstParagraph(rtext);
        {
            std::ofstream f(dir / (std::string(kAboutFile) + ".tmp"), std::ios::binary | std::ios::trunc);
            if (!f)
                return false;
            f << "Made by the Mod Bay when the mod was installed (not part of the mod; delete it and it is made again).\n";
            f << "summary: " << summary << "\nsource: " << (rname.empty() ? std::string("none") : rname) << "\n----\n" << rtext;
            if (!f.good())
                return false;
        }
        fs::rename(dir / (std::string(kAboutFile) + ".tmp"), dir / kAboutFile, ec);
        if (ec)
            return false;
        const fs::path ini = dir / "mod.ini";
        const std::vector<std::string> edited = splitCommas(iniGet(ini, "edited"));
        const bool own = !iniGet(ini, "description").empty() && iniGet(ini, "description_source").empty();
        bool json = false;
        {
            std::string j;
            if (readFileLimited(dir / "mod.json", 64 * 1024, j))
                json = j.find("\"description\"") != std::string::npos;
        }
        const bool wasEdited = std::find(edited.begin(), edited.end(), "description") != edited.end();
        if (!own && !json && !wasEdited)
        {
            const std::string text = para.empty() ? summary : para;
            std::vector<std::string> lines;
            {
                std::ifstream in(ini, std::ios::binary);
                std::string l;
                while (std::getline(in, l))
                {
                    if (!l.empty() && l.back() == '\r')
                        l.pop_back();
                    const std::string t = trim(l);
                    const size_t eq = t.find('=');
                    const std::string key = eq == std::string::npos || t.empty() || t[0] == ';' || t[0] == '#' || t[0] == '[' ? "" : lowerAscii(trim(t.substr(0, eq)));
                    if (key == "description" || key == "description_source")
                        continue;
                    lines.push_back(l);
                }
            }
            size_t at = lines.size();
            for (size_t i = 0; i < lines.size(); ++i)
                if (!trim(lines[i]).empty() && trim(lines[i])[0] == '[')
                {
                    at = i;
                    break;
                }
            lines.insert(lines.begin() + static_cast<long>(at), {"description=" + text, "description_source=" + (para.empty() ? std::string("summary") : "readme " + rname)});
            std::ofstream f(ini, std::ios::binary | std::ios::trunc);
            for (const std::string &l : lines)
                f << l << "\n";
        }
        return true;
    }

    // ---- the category of a mod (the Mods pages' filter chips; the launcher and the in-game Mod Bay share this) ----
    // From the file names alone (no archive is opened, no game table is read), so the same folder always gives the same answer.
    //   CategoryInfo info = classifyFolder(dir)      the folder as it is on disk (reads mod.ini's `category=` too)
    //   CategoryInfo info = classifyFiles(relPaths)  the same from a list of paths relative to the mod folder (any case, / or \)
    //   classifyFile(rel, c)                         one file; false when it counts for nothing (readme, mod.ini, pictures ...)
    //   categoryKey(c) / categoryLabel(c) / parseCategory(text, c)   stable key, English label, and the way back
    // A mod may belong to several categories (info.has(c), info.all(), info.files[]); the primary one (info.primary) is the category
    // with the most files (a tie goes to the one listed first in the enum). `category=vehicles` (a key or a label) in the mod's
    // mod.ini replaces the primary one and adds it to the set (info.overridden); the files' own counts stay as they are.
    // Rules, first match wins: a cleo / scripts folder, .cs .csa .csi .cleo .lua .asi .dll .fxt .scm, script.img -> Scripts;
    // .wav .mp3 .ogg .flac .adf or an audio / sfx / streams folder -> Audio; handling.cfg, vehicles.ide, carcols.dat, carmods.dat,
    // the game's car model names, a vehicles / cars folder -> Vehicles; weapon.dat, melee.dat, the weapons' model names, a weapons
    // folder -> Weapons; ped.dat, pedgrp.dat, peds.ide, .ifp, skin model names (player, wmyst ...), a peds / skins folder -> Peds;
    // hud / font / menu / radar / frontend textures -> UI; .ipl .zon .col .ide .img (the others), gta.dat, timecyc.dat, a maps /
    // world folder -> Maps; every other .dff / .txd / .dat -> Other. Documents, pictures and mod.ini count for nothing.
    enum class Category : int
    {
        Vehicles = 0,
        Weapons,
        Peds,
        Maps,
        Audio,
        Scripts,
        UI,
        Missions,  // [sa] never from file names, as the next one: the catalogue's entries and `category=` say it
        WholeGame, // a total conversion or a pack that changes everything
        Other,
        Count
    };
    constexpr int kCategoryCount = static_cast<int>(Category::Count);
    inline const char *categoryKey(Category c)
    {
        switch (c)
        {
        case Category::Vehicles: return "vehicles";
        case Category::Weapons: return "weapons";
        case Category::Peds: return "peds";
        case Category::Maps: return "maps";
        case Category::Audio: return "audio";
        case Category::Scripts: return "scripts";
        case Category::UI: return "ui";
        case Category::Missions: return "missions";
        case Category::WholeGame: return "whole_game";
        default: return "other";
        }
    }
    inline const char *categoryLabel(Category c)
    {
        static const char *const l[] = {"Vehicles", "Weapons", "Peds / Skins", "Maps / World", "Audio", "Scripts / CLEO", "UI / Textures", "Missions", "Whole game", "Other"};
        const int i = static_cast<int>(c);
        return i >= 0 && i < kCategoryCount ? l[i] : "Other";
    }
    // a pack's key (`pack=` in mod.ini): trimmed, lower case, so two spellings of one name are one pack (F5 > Mods, the launcher's list)
    inline std::string packKey(const std::string &pack)
    {
        size_t b = 0, e = pack.size();
        while (b < e && std::isspace(static_cast<unsigned char>(pack[b])))
            ++b;
        while (e > b && std::isspace(static_cast<unsigned char>(pack[e - 1])))
            --e;
        std::string k = pack.substr(b, e - b);
        for (char &c : k)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return k;
    }
    // key or label, any case ("vehicles", "Vehicles", "peds / skins", "cleo" ...)
    inline bool parseCategory(const std::string &text, Category &out)
    {
        const std::string t = lowerAscii(trim(text));
        for (int i = 0; i < kCategoryCount; ++i)
        {
            const Category c = static_cast<Category>(i);
            if (t == categoryKey(c) || t == lowerAscii(categoryLabel(c)))
            {
                out = c;
                return true;
            }
        }
        static const std::pair<const char *, Category> alias[] = {
            {"cars", Category::Vehicles}, {"vehicle", Category::Vehicles}, {"weapon", Category::Weapons}, {"skins", Category::Peds},
            {"skin", Category::Peds},     {"ped", Category::Peds},         {"map", Category::Maps},       {"world", Category::Maps},
            {"sound", Category::Audio},   {"cleo", Category::Scripts},     {"script", Category::Scripts}, {"textures", Category::UI},
            {"hud", Category::UI},        {"mission", Category::Missions}, {"total conversion", Category::WholeGame}};
        for (const auto &a : alias)
            if (t == a.first)
            {
                out = a.second;
                return true;
            }
        return false;
    }

    struct CategoryInfo
    {
        int files[kCategoryCount] = {};     // classified files per category
        int total = 0;                      // their sum (documents and pictures are not counted)
        Category primary = Category::Other; // the biggest share, or the mod.ini override
        bool overridden = false;            // primary comes from `category=`
        bool has(Category c) const { return files[static_cast<int>(c)] > 0 || (overridden && primary == c); }
        // the categories the mod belongs to: primary first, then by file count
        std::vector<Category> all() const
        {
            std::vector<Category> v;
            for (int i = 0; i < kCategoryCount; ++i)
                if (has(static_cast<Category>(i)))
                    v.push_back(static_cast<Category>(i));
            std::stable_sort(v.begin(), v.end(), [this](Category a, Category b) {
                if ((a == primary) != (b == primary))
                    return a == primary;
                return files[static_cast<int>(a)] > files[static_cast<int>(b)];
            });
            return v;
        }
    };

    namespace category_detail
    {
        using sa_util::isOneOf; // s is one of the names (src/util/str.h)
        inline bool anyOf(const std::string &s, std::initializer_list<const char *> parts)
        {
            for (const char *n : parts)
                if (s.find(n) != std::string::npos)
                    return true;
            return false;
        }
        // the game's cars (the model names of vehicles.ide)
        inline bool vehicleName(const std::string &n)
        {
            static const char *const names[] = {
                "landstal", "bravura", "buffalo", "linerun", "peren", "sentinel", "dumper", "firetruk", "trash", "stretch", "manana", "infernus",
                "voodoo", "pony", "mule", "cheetah", "ambulan", "leviathn", "moonbeam", "esperant", "taxi", "washing", "bobcat", "mrwhoop",
                "bfinject", "hunter", "premier", "enforcer", "securica", "banshee", "predator", "bus", "rhino", "barracks", "hotknife", "artict1",
                "previon", "coach", "cabbie", "stallion", "rumpo", "rcbandit", "romero", "packer", "monster", "admiral", "squalo", "seaspar",
                "pizzaboy", "tram", "artict2", "turismo", "speeder", "reefer", "tropic", "flatbed", "yankee", "caddy", "solair", "topfun",
                "skimmer", "pcj600", "faggio", "freeway", "rcbaron", "rcraider", "glendale", "oceanic", "sanchez", "sparrow", "patriot", "quad",
                "coastg", "dinghy", "hermes", "sabre", "rustler", "zr350", "walton", "regina", "comet", "bmx", "burrito", "camper", "marquis",
                "baggage", "dozer", "maverick", "vcnmav", "rancher", "fbiranch", "virgo", "greenwoo", "jetmax", "hotring", "sandking", "blistac",
                "polmav", "boxville", "benson", "mesa", "rcgoblin", "hotrina", "hotrinb", "bloodra", "rnchlure", "supergt", "elegant", "journey",
                "bike", "mtbike", "beagle", "cropdust", "stunt", "petro", "rdtrain", "nebula", "majestic", "buccanee", "shamal", "hydra", "fcr900",
                "nrg500", "copbike", "cement", "towtruck", "fortune", "cadrona", "fbitruck", "willard", "forklift", "tractor", "combine", "feltzer",
                "remington", "slamvan", "blade", "freight", "streak", "vortex", "vincent", "bullet", "clover", "sadler", "firela", "hustler",
                "intruder", "primo", "cargobob", "tampa", "sunrise", "merit", "utility", "nevada", "yosemite", "windsor", "monstera", "monsterb",
                "uranus", "jester", "sultan", "stratum", "elegy", "raindanc", "rctiger", "flash", "tahoma", "savanna", "bandito", "freiflat",
                "streakc", "kart", "mower", "duneride", "sweeper", "broadway", "tornado", "at400", "dft30", "huntley", "stafford", "bf400",
                "newsvan", "tug", "petrotr", "emperor", "wayfarer", "euros", "hotdog", "club", "freibox", "artict3", "androm", "dodo", "rccam",
                "launch", "copcarla", "copcarsf", "copcarvg", "copcarru", "picador", "swatvan", "alpha", "phoenix", "glenshit", "sadlshit",
                "bagboxa", "bagboxb", "tugstair", "boxburg", "farmtr1", "utiltr1", "vehicle"};
            for (const char *v : names)
                if (n == v)
                    return true;
            return false;
        }
        // dup-ok: names a weapon id for the mod category; the trainer one names the trainer's list
        inline bool weaponName(const std::string &n)
        {
            static const char *const names[] = {"colt45", "silenced", "desert_eagle", "chromegun", "shotgspa", "buddyshot", "ak47", "m4", "tec9",
                                                "cuntgun", "sniper", "rocketla", "heatseek", "flame", "minigun", "grenade", "teargas", "molotov",
                                                "satchel", "detonator", "spraycan", "fire_ex", "camera", "nitestick", "knifecur", "golfclub",
                                                "katana", "chnsaw", "poolcue", "shovel", "dildo1", "dildo2", "vibe1", "vibe2", "flowera",
                                                "mp5lng", "micro_uzi", "brassknuckle", "nvgoggles", "irgoggles", "parachute"};
            for (const char *v : names)
                if (n == v)
                    return true;
            return false;
        }
        // a skin: player, cj, or the game's 4 to 8 characters with the gender in the second place (wmyst, bfori, hmycr ...)
        // dup-ok: names a ped id for the mod category; the trainer one names the trainer's list
        inline bool pedName(const std::string &n)
        {
            if (n == "player" || n == "cj" || n == "male01" || n == "swat" || n == "fam1" || n == "fam2" || n == "fam3" || n == "fam4")
                return true;
            if (n.size() < 4 || n.size() > 8 || (n[1] != 'm' && n[1] != 'f'))
                return false;
            if (std::string("bhwoias").find(n[0]) == std::string::npos)
                return false;
            for (char ch : n)
                if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')))
                    return false;
            return true;
        }
    } // namespace category_detail

    // One file by its path relative to the mod folder. False: documents, pictures and the mod's own bookkeeping count for nothing.
    inline bool classifyFile(const std::string &relIn, Category &out)
    {
        namespace d = category_detail;
        std::string r = lowerAscii(relIn);
        for (char &c : r)
            if (c == '\\')
                c = '/';
        while (r.rfind("./", 0) == 0)
            r = r.substr(2);
        const size_t sl = r.rfind('/'), dot = r.rfind('.');
        const std::string dir = sl == std::string::npos ? std::string() : "/" + r.substr(0, sl) + "/";
        const std::string leaf = sl == std::string::npos ? r : r.substr(sl + 1);
        const std::string ext = dot == std::string::npos || (sl != std::string::npos && dot < sl) ? "" : r.substr(dot);
        const std::string stem = ext.empty() ? leaf : leaf.substr(0, leaf.size() - ext.size());
        if (leaf.empty() || leaf[0] == '.' || leaf.rfind("readme", 0) == 0 || leaf.rfind("license", 0) == 0 || leaf.rfind("changelog", 0) == 0 ||
            leaf == "mod.ini" || leaf == "mod.json" || leaf == "desktop.ini" || leaf == "thumbs.db")
            return false;
        const bool scriptDir = d::anyOf(dir, {"/cleo/", "/cleo_", "/scripts/", "/script/", "/lua/"});
        if (d::isOneOf(ext, {".txt", ".md", ".html", ".htm", ".rtf", ".pdf", ".doc", ".docx", ".jpg", ".jpeg", ".png", ".gif", ".bmp", ".url", ".nfo",
                        ".diz", ".ico", ".psd", ".bak", ".tmp", ".log"}) &&
            !scriptDir)
            return false;
        if (scriptDir || d::isOneOf(ext, {".cs", ".csa", ".csi", ".cleo", ".lua", ".asi", ".dll", ".fxt", ".scm", ".sc"}) || leaf == "script.img")
        {
            out = Category::Scripts;
            return true;
        }
        if (d::isOneOf(ext, {".wav", ".mp3", ".ogg", ".flac", ".adf", ".wma", ".m4a"}) || d::anyOf(dir, {"/audio/", "/sfx/", "/streams/", "/sound/"}))
        {
            out = Category::Audio;
            return true;
        }
        if (d::isOneOf(leaf, {"handling.cfg", "vehicles.ide", "carcols.dat", "carmods.dat", "cargrp.dat", "carrec.img"}) ||
            d::anyOf(dir, {"/vehicles/", "/vehicle/", "/cars/", "/car/"}))
        {
            out = Category::Vehicles;
            return true;
        }
        if (d::isOneOf(leaf, {"weapon.dat", "weapons.dat", "melee.dat", "fistfite.dat", "weapon.ide"}) || d::anyOf(dir, {"/weapons/", "/weapon/"}))
        {
            out = Category::Weapons;
            return true;
        }
        if (d::isOneOf(leaf, {"ped.dat", "pedgrp.dat", "peds.ide", "pedstats.dat"}) || ext == ".ifp" || d::anyOf(dir, {"/peds/", "/ped/", "/skins/", "/skin/", "/player/"}))
        {
            out = Category::Peds;
            return true;
        }
        if (ext == ".dff" || ext == ".txd")
        {
            if (d::vehicleName(stem))
                out = Category::Vehicles;
            else if (d::weaponName(stem))
                out = Category::Weapons;
            else if (d::pedName(stem))
                out = Category::Peds;
            else if (d::isOneOf(stem, {"hud", "fonts", "font", "font1", "font2", "menu", "mobile", "radar", "pcbtns", "ps2btns", "wardrobe", "ui"}) ||
                     d::anyOf(stem, {"hud", "font", "radar", "fronten", "loadsc", "splash"}) || d::anyOf(dir, {"/hud/", "/fonts/", "/menu/", "/ui/", "/radar/", "/interface/"}))
                out = Category::UI;
            else if (d::anyOf(dir, {"/maps/", "/map/", "/world/", "/interior", "/objects/", "/props/"}))
                out = Category::Maps;
            else
                out = Category::Other;
            return true;
        }
        if (ext == ".img")
        {
            out = d::anyOf(stem, {"vehicle", "cars", "car_"})  ? Category::Vehicles
                  : d::anyOf(stem, {"ped", "skin"})            ? Category::Peds
                  : d::anyOf(stem, {"weapon"})                 ? Category::Weapons
                                                               : Category::Maps;
            return true;
        }
        if (d::isOneOf(ext, {".ipl", ".zon", ".col", ".ide"}) ||
            d::isOneOf(leaf, {"gta.dat", "default.dat", "object.dat", "water.dat", "timecyc.dat", "surface.dat", "surfinfo.dat", "particle.cfg", "tracks.dat", "paths.dat"}))
        {
            out = Category::Maps;
            return true;
        }
        if (d::isOneOf(leaf, {"fonts.dat", "frontend.dat", "hud.dat"}))
        {
            out = Category::UI;
            return true;
        }
        if (ext == ".dat" || ext == ".cfg")
        {
            out = Category::Other; // a data file the rules above do not know
            return true;
        }
        if (ext == ".ini" || ext.empty())
            return false; // a stray .ini or an extension-less file is not worth a vote
        out = Category::Other;
        return true;
    }

    inline CategoryInfo classifyFiles(const std::vector<std::string> &rels)
    {
        CategoryInfo info;
        for (const std::string &r : rels)
        {
            Category c;
            if (classifyFile(r, c))
            {
                ++info.files[static_cast<int>(c)];
                ++info.total;
            }
        }
        // ONE primary category: the kind with the most files; "Other" (loose models and data nobody can name) only when nothing else is there
        int best = -1;
        for (int i = 0; i < kCategoryCount; ++i)
            if (i != static_cast<int>(Category::Other) && info.files[i] > 0 && (best < 0 || info.files[i] > info.files[best]))
                best = i;
        if (best < 0 && info.files[static_cast<int>(Category::Other)] > 0)
            best = static_cast<int>(Category::Other);
        info.primary = best < 0 ? Category::Other : static_cast<Category>(best);
        return info;
    }

    // The folder on disk (at most 20000 files looked at), then mod.ini's `category=` (see above). Never throws.
    inline CategoryInfo classifyFolder(const std::filesystem::path &dir)
    {
        namespace fs = std::filesystem;
        try
        {
            std::vector<std::string> rels;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && rels.size() < 20000;
                 it.increment(ec))
            {
                std::error_code e2;
                if (it->is_regular_file(e2))
                    rels.push_back(sa_util::u8Generic(fs::relative(it->path(), dir, e2)));
            }
            std::sort(rels.begin(), rels.end());
            CategoryInfo info = classifyFiles(rels);
            Category over;
            if (parseCategory(iniGet(dir / "mod.ini", "category"), over))
            {
                info.primary = over;
                info.overridden = true;
            }
            return info;
        }
        catch (...)
        {
            return CategoryInfo();
        }
    }
}
