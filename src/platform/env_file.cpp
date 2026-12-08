// See env_file.h.
#include "platform/env_file.h"
#include "util/str.h" // sa_util string helpers (trimChars, splitVerb)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>

namespace platform
{
    namespace
    {
        std::set<std::string> g_real; // names the real environment had at applyEnvFile()

        // spaces, tabs and line ends off both ends (util/str.h; not std::isspace's '\v' / '\f')
        using sa_util::trimBlank; // util/str.h: " \t\r\n" off both ends

        // The key of a `NAME=value` line (trimmed), or "" for blank lines, comments and section headers.
        bool splitLine(const std::string &line, std::string &name, std::string &value, bool &isData)
        {
            const std::string t = trimBlank(line);
            isData = false;
            if (t.empty() || t[0] == '#' || t[0] == ';' || t[0] == '[')
                return true;
            const size_t eq = t.find('=');
            if (eq == std::string::npos)
                return false;
            isData = true;
            name = trimBlank(t.substr(0, eq));
            value = trimBlank(t.substr(eq + 1));
            if (value.size() >= 2 && ((value.front() == '"' && value.back() == '"') || (value.front() == '\'' && value.back() == '\'')))
                value = value.substr(1, value.size() - 2);
            return true;
        }
    }

    bool envNameAllowed(const std::string &name)
    {
        const bool sa = name.rfind("SA_", 0) == 0, ps2x = name.rfind("PS2X_", 0) == 0;
        if (!(sa || ps2x) || name.size() <= (sa ? 3u : 5u))
            return false;
        for (const char c : name)
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
                return false;
        static const char *const kLocators[] = {"SA_HOME", "SA_HOME_LEGACY", "SA_DATA_DIR", "SA_APP_DIR", "SA_SETTINGS_INI", "SA_ENV_FILE"};
        for (const char *r : kLocators)
            if (name == r)
                return false;
        return true;
    }

    std::vector<std::pair<std::string, std::string>> readEnvFile(const std::filesystem::path &file, std::vector<std::string> *ignored)
    {
        std::vector<std::pair<std::string, std::string>> out;
        std::ifstream in(file);
        std::string line;
        int n = 0;
        while (std::getline(in, line))
        {
            ++n;
            std::string name, value;
            bool isData = false;
            if (!splitLine(line, name, value, isData))
            {
                if (ignored)
                    ignored->push_back("line " + std::to_string(n) + ": no '=' (" + trimBlank(line).substr(0, 40) + ")");
                continue;
            }
            if (!isData)
                continue;
            if (!envNameAllowed(name))
            {
                if (ignored)
                    ignored->push_back("line " + std::to_string(n) + ": " + name.substr(0, 40) + " is not an SA_* / PS2X_* switch");
                continue;
            }
            bool dup = false;
            for (auto &kv : out)
                if (kv.first == name)
                {
                    kv.second = value; // the last line of a name wins
                    dup = true;
                }
            if (!dup)
                out.emplace_back(name, value);
        }
        return out;
    }

    void setEnvVar(const std::string &name, const std::string &value)
    {
#if defined(_WIN32)
        _putenv_s(name.c_str(), value.c_str());
#else
        setenv(name.c_str(), value.c_str(), 1);
#endif
    }

    EnvFileReport applyEnvFile(const std::filesystem::path &file)
    {
        EnvFileReport rep;
        if (file.empty())
            return rep;
        std::error_code ec;
        rep.found = std::filesystem::exists(file, ec);
        if (!rep.found)
            return rep;
        for (const auto &[name, value] : readEnvFile(file, &rep.ignored))
        {
            if (sa_env::isSet(name.c_str()))
            {
                g_real.insert(name);
                rep.shadowed.push_back(name);
                continue;
            }
            setEnvVar(name, value);
            rep.applied.push_back(name + "=" + value);
        }
        return rep;
    }

    bool fromRealEnvironment(const std::string &name) { return g_real.count(name) != 0; }

    std::vector<std::string> EnvFileReport::logLines(const std::filesystem::path &file) const
    {
        std::vector<std::string> out;
        if (!found)
            return out;
        std::string head = "[env] " + file.string() + ": " + std::to_string(applied.size()) + " override(s) applied";
        for (const std::string &a : applied)
            head += " " + a;
        if (!shadowed.empty())
        {
            head += "; the environment wins for";
            for (const std::string &s : shadowed)
                head += " " + s;
        }
        out.push_back(head);
        for (const std::string &i : ignored)
            out.push_back("[env] ignored " + i);
        return out;
    }

    bool writeEnvFileValue(const std::filesystem::path &file, const std::string &name, const std::string *value)
    {
        if (!envNameAllowed(name))
            return false;
        std::vector<std::string> lines;
        {
            std::ifstream in(file);
            std::string line;
            while (std::getline(in, line))
            {
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                lines.push_back(line);
            }
        }
        std::vector<std::string> out;
        bool done = false;
        for (const std::string &line : lines)
        {
            std::string n, v;
            bool isData = false;
            if (splitLine(line, n, v, isData) && isData && n == name)
            {
                if (value && !done)
                    out.push_back(name + "=" + *value);
                done = true; // a second line of the same name is dropped
                continue;
            }
            out.push_back(line);
        }
        if (value && !done)
            out.push_back(name + "=" + *value);
        std::error_code ec;
        if (!file.parent_path().empty())
            std::filesystem::create_directories(file.parent_path(), ec);
        std::filesystem::path tmp = file;
        tmp += ".tmp";
        {
            std::ofstream o(tmp, std::ios::trunc);
            for (const std::string &l : out)
                o << l << "\n";
            if (!o)
                return false;
        }
        std::filesystem::rename(tmp, file, ec);
        return !ec;
    }
} // namespace platform
