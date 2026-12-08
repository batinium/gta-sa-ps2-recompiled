// [sa] key=value / ini text (mod.ini, modmanager.ini, mods.ini ...), header-only standard C++: the yes / no words, an ini
// read by section, one line split at '='. ONE copy here instead of one per file (docs/HELPERS.md).
#pragma once

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "util/str.h"

namespace sa_util
{
    // an explicit yes: "1", "true", "yes", "on" (any case, blanks around ignored); anything else is no
    inline bool truthy(const std::string &v)
    {
        const std::string l = lower(trim(v));
        return l == "1" || l == "true" || l == "yes" || l == "on";
    }

    // an explicit no: "0", "false", "no", "off" (any case, nothing trimmed). The mod loader's rule for mod.ini /
    // modmanager.ini switches: anything else (even "") is on, so it is `!falsy(v)` there, not truthy(v).
    inline bool falsy(const std::string &v)
    {
        return v == "0" || lower(v) == "false" || lower(v) == "no" || lower(v) == "off";
    }

    // an ini by section (lower-case names): the trimmed lines of each section, blank and ';' / '#' comment lines dropped.
    // Lines before the first section are under "". A file that can't be read is empty.
    inline std::unordered_map<std::string, std::vector<std::string>> iniSections(const std::filesystem::path &path)
    {
        std::unordered_map<std::string, std::vector<std::string>> out;
        std::ifstream in(path);
        std::string line, section;
        while (std::getline(in, line))
        {
            line = trim(line);
            if (line.empty() || line[0] == ';' || line[0] == '#')
                continue;
            if (line.front() == '[' && line.back() == ']')
            {
                section = lower(trim(line.substr(1, line.size() - 2)));
                out[section];
                continue;
            }
            out[section].push_back(line);
        }
        return out;
    }

    // `key = value` split at the first '=' (both sides trimmed); false (k, v unchanged) when the line has no '='
    inline bool splitLine(const std::string &line, std::string &k, std::string &v)
    {
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
            return false;
        k = trim(line.substr(0, eq));
        v = trim(line.substr(eq + 1));
        return true;
    }

    // The NAME=value lines of a phone's env.txt (android/game_main.cpp, ios/ios_env.mm), read with fgets in pieces of up to
    // 511 bytes; '\n', '\r' and ' ' off the end of each; blank lines, '#' comments and lines without a name before '=' are
    // skipped. fn(line, name, value) gets each; the value is everything after the first '=' (nothing trimmed). Nothing
    // happens when the file can't be opened.
    template <class Fn>
    void forEachEnvTxtLine(const std::string &path, Fn fn)
    {
        std::FILE *f = std::fopen(path.c_str(), "r");
        if (!f)
            return;
        char line[512];
        while (std::fgets(line, sizeof(line), f))
        {
            std::string s(line);
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
                s.pop_back();
            const size_t eq = s.find('=');
            if (s.empty() || s[0] == '#' || eq == std::string::npos || eq == 0)
                continue;
            fn(s, s.substr(0, eq), s.substr(eq + 1));
        }
        std::fclose(f);
    }

    // `name = value` in a list of ini pairs (a modmanager.ini section): the first pair of that name (case ignored) gets the
    // value, else one is added at the end
    template <class V>
    void setNoCase(std::vector<std::pair<std::string, V>> &pairs, const std::string &name, V value)
    {
        const std::string want = lower(name);
        const auto it = std::find_if(pairs.begin(), pairs.end(), [&want](const auto &kv) { return lower(kv.first) == want; });
        if (it == pairs.end())
            pairs.emplace_back(name, std::move(value));
        else
            it->second = std::move(value);
    }
}
