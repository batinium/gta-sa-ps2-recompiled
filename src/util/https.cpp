// See https.h.
#include "util/https.h"

#include "util/spawn.h"
#include "util/str.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <utility>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace sa_https
{
    namespace
    {
        std::mutex g_backendMutex;
        Backend g_backend;

        bool noControlChars(const std::string &s) // no control characters (header and config injection), no DEL
        {
            return std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 0x20 || c == 0x7F; });
        }

        // a curl config value: inside double quotes, \ and " and the control characters are escaped
        std::string curlQuoted(const std::string &s)
        {
            std::string o = "\"";
            for (char c : s)
            {
                if (c == '\\' || c == '"')
                    o.push_back('\\');
                o.push_back(c);
            }
            o.push_back('"');
            return o;
        }

        std::string resolveLocation(const std::string &base, const std::string &loc)
        {
            if (loc.compare(0, 8, "https://") == 0 || loc.compare(0, 7, "http://") == 0)
                return loc;
            std::string scheme, host, port, path;
            if (!splitUrl(base, true, scheme, host, port, path))
                return "";
            const std::string origin = scheme + "://" + host + (port.empty() ? "" : ":" + port);
            if (!loc.empty() && loc[0] == '/')
                return origin + loc;
            return "";
        }

        // ---- one hop through the system's curl: the whole configuration goes in on standard input ----------------------------
        std::string curlConfig(const Request &r, const std::string &url, bool post, const std::string &body)
        {
            std::string c;
            c += "url = " + curlQuoted(url) + "\n";
            c += "user-agent = " + curlQuoted(r.userAgent) + "\n";
            if (!r.accept.empty())
                c += "header = " + curlQuoted("Accept: " + r.accept) + "\n";
            if (post)
                c += "data-raw = " + curlQuoted(body) + "\n"; // POST, application/x-www-form-urlencoded (curl's default for -d)
            c += "write-out = \"\\n%{http_code}\\n%{redirect_url}\"\n"; // curl reads \n in a quoted value as a line feed
            return c;
        }

        // The curl to run, by its full system path so that a curl next to the program or in the current folder is never the one
        // started. Windows: <System32>\curl.exe (no fallback: no such file means "no network" to the player). macOS / Linux:
        // /usr/bin/curl, and only when that is not there the search path (a distribution that keeps it elsewhere).
        std::string curlProgram()
        {
#if defined(_WIN32)
            wchar_t dir[MAX_PATH] = {};
            const UINT n = GetSystemDirectoryW(dir, MAX_PATH);
            if (n == 0 || n >= MAX_PATH)
                return std::string();
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, dir, int(n), nullptr, 0, nullptr, nullptr);
            std::string path(size_t(bytes > 0 ? bytes : 0), '\0');
            if (bytes <= 0 || WideCharToMultiByte(CP_UTF8, 0, dir, int(n), path.data(), bytes, nullptr, nullptr) <= 0)
                return std::string();
            return path + "\\curl.exe";
#else
            return access("/usr/bin/curl", X_OK) == 0 ? "/usr/bin/curl" : "curl";
#endif
        }

        std::vector<std::string> curlArgs(const Request &r)
        {
            const std::string t = std::to_string(std::max(1, r.timeoutSeconds));
            const std::string proto = r.allowLoopbackHttp ? "=https,http" : "=https";
            // -q first: no ~/.curlrc. Never -k / --insecure, never -L (the redirects are ours), never -b / -c.
            return {curlProgram(), "-q", "-sS", "--proto", proto, "--max-time", t, "--connect-timeout", t, "--tlsv1.2", "-K", "-"};
        }



        Response curlHop(const Request &r, const std::string &url, bool post, std::string &body, const std::atomic<bool> *cancel)
        {
            Response resp;
            if (!noControlChars(url) || !noControlChars(r.userAgent) || !noControlChars(r.accept))
            {
                resp.error = Error::BadUrl;
                return resp;
            }
            std::string config = curlConfig(r, url, post, body);
            // 4 KB of room for the write-out tail and a redirect target
            sa_spawn::Output out = sa_spawn::run(curlArgs(r), config, r.maxBytes + 4096, std::max(1, r.timeoutSeconds), cancel);
            wipe(config);
            if (!out.spawned)
            {
                resp.error = Error::NoNetwork; // no curl here: the same to the player as no network
                return resp;
            }
            if (out.cancelled)
            {
                resp.error = Error::Cancelled;
                return resp;
            }
            if (out.tooLarge)
            {
                resp.error = Error::TooLarge;
                return resp;
            }
            if (out.timedOut)
            {
                resp.error = Error::Timeout;
                return resp;
            }
            if (out.exitCode != 0)
            {
                switch (out.exitCode)
                {
                case 28: resp.error = Error::Timeout; break;
                case 35: case 51: case 53: case 54: case 58: case 59: case 60: case 77: case 82: case 83: case 90: case 91: resp.error = Error::Tls; break;
                case 6: case 7: case 52: case 55: case 56: resp.error = Error::NoNetwork; break;
                default: resp.error = Error::Failed; break;
                }
                return resp;
            }
            // the tail: "\n<status>\n<redirect url>"
            const size_t last = out.bytes.rfind('\n');
            const size_t prev = last == std::string::npos || last == 0 ? std::string::npos : out.bytes.rfind('\n', last - 1);
            if (last == std::string::npos || prev == std::string::npos)
            {
                resp.error = Error::Failed;
                return resp;
            }
            resp.status = std::atoi(out.bytes.substr(prev + 1, last - prev - 1).c_str());
            resp.location = out.bytes.substr(last + 1);
            out.bytes.resize(prev);
            if (out.bytes.size() > r.maxBytes)
            {
                resp.error = Error::TooLarge;
                return resp;
            }
            resp.body = std::move(out.bytes);
            return resp;
        }
    } // namespace

    void setTransport(Backend backend)
    {
        std::lock_guard<std::mutex> lk(g_backendMutex);
        g_backend = std::move(backend);
    }
    bool hasBackend()
    {
        std::lock_guard<std::mutex> lk(g_backendMutex);
        return static_cast<bool>(g_backend);
    }

    bool isLoopbackHost(const std::string &host) { return host == "127.0.0.1" || host == "localhost"; }

    bool splitUrl(const std::string &url, bool allowLoopbackHttp, std::string &scheme, std::string &host, std::string &port, std::string &path)
    {
        if (!noControlChars(url) || url.find_first_of(" \"'<>\\") != std::string::npos)
            return false;
        size_t schemeEnd = url.find("://");
        if (schemeEnd == std::string::npos)
            return false;
        scheme = sa_util::lowerAscii(url.substr(0, schemeEnd));
        if (scheme != "https" && !(allowLoopbackHttp && scheme == "http"))
            return false;
        const size_t hostBegin = schemeEnd + 3;
        const size_t slash = url.find_first_of("/?#", hostBegin);
        std::string authority = url.substr(hostBegin, slash == std::string::npos ? std::string::npos : slash - hostBegin);
        path = slash == std::string::npos ? "/" : url.substr(slash);
        if (path[0] != '/')
            path = "/" + path;
        if (authority.empty() || authority.find('@') != std::string::npos || path.find("..") != std::string::npos)
            return false;
        const size_t colon = authority.find(':');
        host = sa_util::lowerAscii(authority.substr(0, colon));
        port = colon == std::string::npos ? "" : authority.substr(colon + 1);
        if (host.empty() || host.find_first_of("[]") != std::string::npos)
            return false;
        if (!port.empty())
        {
            if (!isLoopbackHost(host) || port.size() > 5 || !std::all_of(port.begin(), port.end(), [](unsigned char c) { return c >= '0' && c <= '9'; }))
                return false; // a port is only for the local test server
        }
        if (scheme == "http" && !isLoopbackHost(host))
            return false;
        return true;
    }

    bool urlPermitted(const std::string &url, const Request &r, Error *why)
    {
        std::string scheme, host, port, path;
        if (!splitUrl(url, r.allowLoopbackHttp, scheme, host, port, path))
        {
            if (why)
                *why = Error::BadUrl;
            return false;
        }
        if (std::find(r.allowHosts.begin(), r.allowHosts.end(), host) == r.allowHosts.end())
        {
            if (why)
                *why = Error::HostNotAllowed;
            return false;
        }
        return true;
    }

    Response perform(const Request &request, const std::atomic<bool> *cancel)
    {
        Response bad;
        if (request.method != "GET" && request.method != "POST")
        {
            bad.error = Error::BadUrl;
            return bad;
        }
        Backend backend;
        {
            std::lock_guard<std::mutex> lk(g_backendMutex);
            backend = g_backend;
        }
        std::string url = request.url, scheme, host, port, path;
        if (!urlPermitted(url, request, &bad.error))
            return bad;
        splitUrl(url, request.allowLoopbackHttp, scheme, host, port, path);
        const std::string firstHost = host, firstPort = port;
        bool post = request.method == "POST";
        std::string body = request.formBody;
        Response last;
        for (int hop = 0; hop <= std::max(0, request.maxRedirects); ++hop)
        {
            if (cancel && cancel->load())
            {
                last = Response();
                last.error = Error::Cancelled;
                break;
            }
            if (backend)
            {
                Request one = request;
                one.url = url;
                one.method = post ? "POST" : "GET";
                one.formBody = body;
                last = backend(one, cancel);
                wipe(one.formBody);
            }
            else
                last = curlHop(request, url, post, body, cancel);
            if (last.error != Error::None || last.status < 300 || last.status >= 400 || last.status == 304)
                break;
            // a redirect: only to the same host (and port) over https (the loopback test server stays http); with
            // redirectToAllowedHosts also to another host the caller named, over https on the default port
            const std::string next = resolveLocation(url, last.location);
            std::string s2, h2, p2, q2;
            const bool parsed = !next.empty() && splitUrl(next, request.allowLoopbackHttp, s2, h2, p2, q2);
            const bool sameHost = parsed && h2 == firstHost && p2 == firstPort;
            const bool otherAllowed = parsed && request.redirectToAllowedHosts && s2 == "https" && p2.empty() &&
                                      std::find(request.allowHosts.begin(), request.allowHosts.end(), h2) != request.allowHosts.end();
            if (!parsed || !(sameHost || otherAllowed) || (s2 != "https" && !request.allowLoopbackHttp) || hop == std::max(0, request.maxRedirects))
            {
                last = Response();
                last.error = Error::RedirectRefused;
                break;
            }
            url = next;
            if (last.status != 307 && last.status != 308) // 301 / 302 / 303: the follow-up is a plain GET
            {
                post = false;
                wipe(body);
                body.clear();
            }
        }
        wipe(body);
        return last;
    }

    void wipe(std::string &s)
    {
        volatile char *p = s.empty() ? nullptr : &s[0];
        for (size_t i = 0; p && i < s.size(); ++i)
            p[i] = 0;
        s.clear();
    }

    const char *errorText(Error e)
    {
        switch (e)
        {
        case Error::None: return "none";
        case Error::BadUrl: return "bad-url";
        case Error::HostNotAllowed: return "host-not-allowed";
        case Error::NoNetwork: return "no-network";
        case Error::Timeout: return "timeout";
        case Error::Tls: return "tls";
        case Error::TooLarge: return "too-large";
        case Error::RedirectRefused: return "redirect-refused";
        case Error::Cancelled: return "cancelled";
        case Error::Failed: return "failed";
        }
        return "failed";
    }
}
