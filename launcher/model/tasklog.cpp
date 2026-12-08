#include "tasklog.h"

#include "core/text.h"
#include "modlog.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iterator>
#include <regex>
#include <sstream>

namespace launcher::tasklog
{
    namespace fs = std::filesystem;

    namespace
    {
        std::string safeName(const std::string &kind)
        {
            std::string s;
            for (char c : kind)
                s += (std::isalnum((unsigned char)c) || c == '-' || c == '_') ? char(std::tolower((unsigned char)c)) : '-';
            return s.empty() ? "task" : s;
        }

        bool isTaskLog(const fs::path &p)
        {
            const std::string n = p.filename().string();
            return n.rfind("task-", 0) == 0 && n.size() > 9 && n.compare(n.size() - 4, 4, ".log") == 0;
        }

        std::string lastResult(const fs::path &path)
        {
            // the result is in the last lines: read the end of the file only
            std::ifstream f(path, std::ios::binary);
            if (!f)
                return {};
            f.seekg(0, std::ios::end);
            const std::streamoff size = f.tellg();
            f.seekg(std::max<std::streamoff>(0, size - 600));
            const std::string data((std::istreambuf_iterator<char>(f)), {});
            const size_t at = data.rfind("Result: ");
            if (at == std::string::npos || (at != 0 && data[at - 1] != '\n'))
                return {};
            std::string r = data.substr(at + 8);
            while (!r.empty() && (r.back() == '\n' || r.back() == '\r'))
                r.pop_back();
            return r;
        }

        const std::regex &rx(int i)
        {
            using R = std::regex;
            static const R list[] = {
                // an argument that names a device
                R(R"rx((--serial|--udid|--device|--id|-s)([ =])([^\s"']+))rx", R::ECMAScript),
                // "serial": "X" in a tool's JSON
                R(R"rx(("(?:serial|udid|identifier|deviceid|device_id|ecid)"\s*:\s*")([^"]+)(\"))rx", R::ECMAScript | R::icase),
                // iOS device ids: 00008110-001A2B3C4D5E6F78, the old 40 hex digits, a CoreDevice UUID
                R(R"rx(\b[0-9A-Fa-f]{8}-[0-9A-Fa-f]{16}\b)rx", R::ECMAScript),
                R(R"rx(\b[0-9a-f]{40}\b)rx", R::ECMAScript),
                R(R"rx(\b[0-9A-Fa-f]{8}(?:-[0-9A-Fa-f]{4}){3}-[0-9A-Fa-f]{12}\b)rx", R::ECMAScript),
                // an `adb devices` line
                R(R"rx(^([A-Za-z0-9._:\-]{6,})(\s+)(device|unauthorized|offline|authorizing|no permissions)\b)rx", R::ECMAScript),
                // secrets
                R(R"rx(((?:token|secret|password|passwd|passphrase|api[_-]?key|storepass|keypass|authorization)["']?\s*[:=]\s*["']?(?!Bearer\s))([^\s"',]+))rx",
                  R::ECMAScript | R::icase),
                R(R"rx((Bearer\s+)\S+)rx", R::ECMAScript | R::icase),
                R(R"rx(\bgh[pousr]_[A-Za-z0-9]{20,}\b)rx", R::ECMAScript),
            };
            return list[i];
        }
    }

    bool Log::open(const fs::path &dir, const std::string &kind, const std::string &title, const std::string &command,
                   const std::vector<std::string> &envKeys, const std::string &header)
    {
        std::error_code ec;
        fs::create_directories(dir, ec);
        if (ec)
            return false;
        const std::time_t now = std::time(nullptr);
        const std::string base = "task-" + safeName(kind) + "-" + core::localTime(now, "%Y%m%d-%H%M%S");
        m_path = dir / (base + ".log");
        for (int n = 2; fs::exists(m_path, ec); ++n)
            m_path = dir / (base + "-" + std::to_string(n) + ".log");
        m_file.open(m_path, std::ios::binary | std::ios::trunc);
        if (!m_file)
            return false;
        m_file << "GTA San Andreas Recompiled - task log\n";
        m_file << "Started:   " << core::localTime(now, "%Y-%m-%d %H:%M:%S") << "\n";
        m_file << "Task:      " << title << " (" << kind << ")\n";
        m_file << "Command:   " << command << "\n";
        m_file << "Env set:   ";
        for (size_t i = 0; i < envKeys.size(); ++i)
            m_file << (i ? ", " : "") << envKeys[i];
        m_file << "\n" << header << "\n";
        m_file.flush();
        m_dir = dir;
        return true;
    }

    void Log::line(const std::string &text)
    {
        if (!m_file.is_open() || m_ended)
            return;
        m_file << text << '\n';
        m_file.flush();
    }

    void Log::event(const std::string &text) { line("[launcher] " + text); }

    void Log::end(int exitCode, double seconds, const std::string &result)
    {
        if (!m_file.is_open() || m_ended)
            return;
        std::ostringstream o;
        o << "\nExit code: " << exitCode << "\nDuration:  " << long(seconds + 0.5) << " s\nResult: " << result << "\n";
        m_file << o.str();
        m_file.flush();
        m_ended = true;
        // the newest kKeep stay (a quiet question that went well is discarded after this, so it never counts)
        std::error_code ec;
        const std::vector<Entry> all = list(m_dir);
        for (size_t i = kKeep; i < all.size(); ++i)
            if (all[i].path != m_path)
                fs::remove(all[i].path, ec);
    }

    void Log::discard()
    {
        if (!m_file.is_open())
            return;
        m_file.close();
        std::error_code ec;
        fs::remove(m_path, ec);
        m_ended = true;
    }

    std::vector<Entry> list(const fs::path &dir)
    {
        std::vector<Entry> out;
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        {
            if (!it->is_regular_file(ec) || !isTaskLog(it->path()))
                continue;
            Entry e;
            e.path = it->path();
            e.name = e.path.filename().string();
            const auto ft = fs::last_write_time(e.path, ec);
            // the file system's clock and the system's differ in their zero: the order is what matters, the date is from the name
            e.time = double(std::chrono::duration_cast<std::chrono::seconds>(ft.time_since_epoch()).count());
            // task-<kind>-YYYYmmdd-HHMMSS[-n].log
            auto digits = [](const std::string &s) { return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos; };
            for (size_t p = 5; p + 16 <= e.name.size(); ++p)
            {
                const std::string d = e.name.substr(p + 1, 8), t = e.name.substr(p + 10, 6);
                if (e.name[p] == '-' && e.name[p + 9] == '-' && digits(d) && digits(t))
                {
                    e.kind = e.name.substr(5, p - 5);
                    e.when = d.substr(0, 4) + "-" + d.substr(4, 2) + "-" + d.substr(6, 2) + " " + t.substr(0, 2) + ":" + t.substr(2, 2) + ":" +
                             t.substr(4, 2);
                    break;
                }
            }
            e.result = lastResult(e.path);
            out.push_back(std::move(e));
        }
        std::sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) { return a.time != b.time ? a.time > b.time : a.name > b.name; });
        return out;
    }

    std::string tail(const fs::path &path, int lines)
    {
        std::ifstream f(path, std::ios::binary);
        if (!f)
            return {};
        const std::string data((std::istreambuf_iterator<char>(f)), {});
        size_t at = data.size();
        if (at && data[at - 1] == '\n')
            --at;
        for (int n = 0; n < lines; ++n)
        {
            if (at == 0)
                return data;
            at = data.rfind('\n', at - 1);
            if (at == std::string::npos)
                return data;
        }
        return data.substr(at + 1);
    }

    std::string homeAsTilde(std::string text)
    {
        for (const char *var : {"HOME", "USERPROFILE"})
            if (const char *home = std::getenv(var); home && std::string(home).size() >= 3)
            {
                const std::string h = home;
                for (size_t at = 0; (at = text.find(h, at)) != std::string::npos; ++at)
                    text.replace(at, h.size(), "~");
            }
        return text;
    }

    std::string commandText(const std::vector<std::string> &argv)
    {
        std::string s;
        for (const std::string &a : argv)
        {
            if (!s.empty())
                s += ' ';
            s += a.find_first_of(" \t\"") != std::string::npos ? "\"" + a + "\"" : a;
        }
        return s;
    }

    std::string scrub(const std::string &input)
    {
        const std::string text = modlog::scrub(input);
        std::istringstream in(text);
        std::string out, line;
        while (std::getline(in, line))
        {
            line = std::regex_replace(line, rx(0), "$1$2<device>");
            line = std::regex_replace(line, rx(1), "$1<device>$3");
            line = std::regex_replace(line, rx(2), "<device>");
            line = std::regex_replace(line, rx(3), "<device>");
            line = std::regex_replace(line, rx(4), "<device>");
            line = std::regex_replace(line, rx(5), "<device>$2$3");
            line = std::regex_replace(line, rx(6), "$1<redacted>");
            line = std::regex_replace(line, rx(7), "$1<redacted>");
            line = std::regex_replace(line, rx(8), "<redacted>");
            out += line + "\n";
        }
        if (!text.empty() && text.back() != '\n' && !out.empty())
            out.pop_back();
        return out;
    }
}
