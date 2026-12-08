#include "modlog.h"

#include "core/files.h"
#include "core/text.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

namespace launcher::modlog
{
    namespace fs = std::filesystem;

    namespace
    {
        void append(const fs::path &p, const std::string &text)
        {
            std::ofstream f(p, std::ios::binary | std::ios::app);
            f << text;
        }

        std::string sizeText(double bytes)
        {
            char t[32];
            if (bytes >= double(1 << 20))
                std::snprintf(t, sizeof(t), "%.1f MB", bytes / double(1 << 20));
            else
                std::snprintf(t, sizeof(t), "%.0f KB", std::max(1.0, bytes / 1024.0));
            return t;
        }

        std::string replaceAll(std::string text, const std::string &what, const std::string &with)
        {
            if (what.size() < 3)
                return text;
            for (size_t at = 0; (at = text.find(what, at)) != std::string::npos; at += with.size())
                text.replace(at, what.size(), with);
            return text;
        }
    }

    std::string scrub(std::string text)
    {
        for (const char *var : {"HOME", "USERPROFILE"})
            if (const char *home = std::getenv(var); home && *home)
            {
                std::string h = home;
                text = replaceAll(text, h, "~");
                std::string slashes = h;
                std::replace(slashes.begin(), slashes.end(), '\\', '/');
                text = replaceAll(text, slashes, "~");
            }
        for (const char *var : {"USER", "USERNAME"})
            if (const char *user = std::getenv(var); user && *user)
                text = replaceAll(text, user, "<user>");
        return text;
    }

    bool interesting(const std::string &line)
    {
        static const char *words[] = {"[mods", "mod ", "mods:", "cleo", "lua", "script", "fault", "crash", "freeze", "hang",
                                      "fatal", "error", "fail", "exception", "signal", "abort", "assert", "watchdog", "[quit]",
                                      "txd", "overflow", "out of memory", "refused", "not found", "missing", "[boot", "[disc"};
        const std::string l = core::lowerAscii(line);
        for (const char *w : words)
            if (l.find(w) != std::string::npos)
                return true;
        return false;
    }

    fs::path begin(const fs::path &dir, const std::string &launcherVersion, const std::string &sourceVersion, const Json &mods,
                   const fs::path &modsFolder, const std::string &gameCommand)
    {
        std::error_code ec;
        fs::create_directories(dir, ec);
        if (ec)
            return {};
        const std::time_t now = std::time(nullptr);
        fs::path path = dir / ("boot-" + core::localTime(now, "%Y%m%d-%H%M%S") + ".log");
        for (int n = 2; fs::exists(path, ec); ++n)
            path = dir / ("boot-" + core::localTime(now, "%Y%m%d-%H%M%S") + "-" + std::to_string(n) + ".log");

        std::ostringstream o;
        o << "GTA San Andreas Recompiled - mods boot log\n";
        o << "Started:   " << core::localTime(now, "%Y-%m-%d %H:%M:%S") << "\n";
        o << "Launcher:  " << launcherVersion << "\n";
        o << "Source:    " << sourceVersion << "\n";
        o << "Mods dir:  " << modsFolder.string() << "\n";
        o << "Command:   " << gameCommand << "\n\n";

        struct Row
        {
            std::string name;
            int priority;
            std::string flags;
        };
        std::vector<Row> on, off;
        const Json &modList = mods["mods"];
        for (size_t i = 0; i < modList.size(); ++i)
        {
            const Json &m = modList[i];
            std::string flags;
            if (m["conflicts"].size())
                flags += " conflicts with " + std::to_string(m["conflicts"].size());
            if (m["wants_script"].boolean())
                flags += m["allowed"].str().empty() ? " script (not allowed yet)" : " script (allowed)";
            if (m["unsupported"].num() > 0)
                flags += " " + std::to_string(int(m["unsupported"].num())) + " unsupported file(s)";
            Row row{m["name"].str(), int(m["priority"].num(50)), flags};
            (m["enabled"].boolean() ? on : off).push_back(row);
        }
        if (!mods.isObject())
        {
            // the tool's list was not there yet: the folders themselves still say what the game finds
            std::vector<std::string> folders;
            std::error_code lec;
            for (fs::directory_iterator it(modsFolder, lec), end; !lec && it != end; it.increment(lec))
            {
                const std::string name = it->path().filename().string();
                if (it->is_directory(lec) && !name.empty() && name[0] != '.' && name[0] != '_')
                    folders.push_back(name);
            }
            std::sort(folders.begin(), folders.end());
            o << "MODS (" << folders.size() << " folder(s); the list with on / off and load order was not read yet)\n";
            for (const std::string &name : folders)
                o << "  " << name << "\n";
            o << "\n";
        }
        else
        {
            std::stable_sort(on.begin(), on.end(), [](const Row &a, const Row &b) { return a.priority < b.priority; });
            o << "ENABLED MODS (" << on.size() << "), in load order: the first is applied first, the last one wins\n";
            int i = 1;
            for (const Row &r : on)
                o << "  " << i++ << ". [" << r.priority << "] " << r.name << r.flags << "\n";
            if (on.empty())
                o << "  (none)\n";
            o << "OFF (" << off.size() << "): ";
            for (size_t k = 0; k < off.size(); ++k)
                o << (k ? ", " : "") << off[k].name;
            o << "\n";
            const Json &inbox = mods["inbox"];
            o << "INBOX (" << inbox.size() << " archive(s) the game unpacks at this start)";
            for (size_t k = 0; k < inbox.size(); ++k)
                o << "\n  " << inbox[k]["name"].str() << " (" << sizeText(inbox[k]["size"].num()) << ")";
            o << "\n\n";
        }
        o << "--- the game starts ---\n";
        append(path, scrub(o.str()));

        // keep the newest kKeep
        const std::vector<Entry> all = list(dir);
        for (size_t k = kKeep; k < all.size(); ++k)
            fs::remove(all[k].path, ec);
        return path;
    }

    void finish(const fs::path &log, const fs::path &gameOutput, int exitCode, const std::string &exitText, bool stoppedByLauncher,
                double seconds)
    {
        if (log.empty())
            return;
        std::vector<std::string> lines;
        {
            std::istringstream in(core::readFile(gameOutput));
            std::string line;
            while (std::getline(in, line))
            {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
                    line.pop_back();
                lines.push_back(line);
            }
        }
        std::ostringstream o;
        o << "\n--- the game's lines about mods, scripts, faults and crashes (" << gameOutput.filename().string() << ") ---\n";
        std::string last;
        int repeats = 0, shown = 0, skipped = 0;
        auto flush = [&] {
            if (repeats > 0)
                o << "  (the line above repeated " << repeats << " more times)\n";
            repeats = 0;
        };
        for (const std::string &line : lines)
        {
            if (!interesting(line))
                continue;
            if (line == last)
            {
                ++repeats;
                continue;
            }
            flush();
            last = line;
            if (shown >= 400)
            {
                ++skipped;
                continue;
            }
            o << line << "\n";
            ++shown;
        }
        flush();
        if (!shown)
            o << "(none)\n";
        if (skipped)
            o << "(" << skipped << " more lines left out)\n";
        o << "\n--- the last 25 lines the game printed ---\n";
        for (size_t k = lines.size() > 25 ? lines.size() - 25 : 0; k < lines.size(); ++k)
            o << lines[k] << "\n";
        o << "\n--- the end ---\n";
        o << "Ran for:   " << int(seconds) << " s\n";
        o << "Exit code: " << exitCode << "\n";
        std::string result = stoppedByLauncher ? "stopped from the launcher" : exitText.empty() ? "ended normally" : exitText;
        if (stoppedByLauncher && !exitText.empty())
            result += " (" + exitText + ")";
        // a run that never got past boot: the signature of a hang in mod loading
        if (seconds > 60 && stoppedByLauncher)
            result += ". It ran over a minute and was stopped: if it never showed the menu, a mod may stall the boot "
                      "(look at the last lines above, then turn mods off in halves to find it)";
        o << "Result: " << result << "\n";
        append(log, scrub(o.str()));
    }

    std::vector<Entry> list(const fs::path &dir)
    {
        std::vector<Entry> out;
        std::error_code ec;
        for (const auto &e : fs::directory_iterator(dir, ec))
        {
            const std::string n = e.path().filename().string();
            if (!e.is_regular_file(ec) || n.rfind("boot-", 0) != 0 || e.path().extension() != ".log")
                continue;
            Entry en;
            en.path = e.path();
            en.name = n;
            // boot-YYYYMMDD-HHMMSS[-n].log
            if (n.size() >= 20)
            {
                std::tm tm{};
                tm.tm_year = std::atoi(n.substr(5, 4).c_str()) - 1900;
                tm.tm_mon = std::atoi(n.substr(9, 2).c_str()) - 1;
                tm.tm_mday = std::atoi(n.substr(11, 2).c_str());
                tm.tm_hour = std::atoi(n.substr(14, 2).c_str());
                tm.tm_min = std::atoi(n.substr(16, 2).c_str());
                tm.tm_sec = std::atoi(n.substr(18, 2).c_str());
                tm.tm_isdst = -1;
                en.time = double(std::mktime(&tm));
                en.when = core::localTime(std::time_t(en.time), "%Y-%m-%d %H:%M:%S");
            }
            const std::string text = read(e.path());
            const size_t r = text.rfind("\nResult: ");
            en.ended = r != std::string::npos;
            if (en.ended)
                en.result = text.substr(r + 9, text.find('\n', r + 1) - r - 9);
            out.push_back(std::move(en));
        }
        std::sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) { return a.name > b.name; });
        return out;
    }

    std::string read(const fs::path &path) { return core::readFile(path); }
}
