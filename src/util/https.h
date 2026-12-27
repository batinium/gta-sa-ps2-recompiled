// The one HTTPS request function of the project's own network code (the achievements; the update check keeps its own
// curl line and its Java GET, and shares this file's URL rules). BLOCKING: call it from a worker thread, never from the game
// thread or the UI thread. Standard C++ (the launcher, the game and the headless tests include it).
//
// What every request gets, on every platform:
//   - https only (an "http://127.0.0.1" / "http://localhost" address only when the caller says the test switch is on);
//   - the certificate and the host name are always checked (nothing here can turn that off);
//   - only the hosts the caller names; a redirect is followed only within https and the SAME host (or, when the caller allows
//     it, another host it names), at most 2 hops, and the
//     body of a POST goes along unchanged (307 / 308) or the request becomes a plain GET (301 / 302 / 303);
//   - a connect + total time limit, and a response size limit (a bigger answer is cut and refused);
//   - no cookies, no cache, no credentials of the system, no request body in any log.
// How the bytes move: a desktop runs the system's `curl` with its whole configuration (URL, headers, the form body) on its
// STANDARD INPUT, so a password never reaches a command line, an environment variable or a file; Android and iOS install a
// backend (setTransport) that uses the platform's own HTTPS (HttpsURLConnection through the app's Java, NSURLSession).
#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace sa_https
{
    struct Request
    {
        std::string url;
        std::string method = "GET"; // "GET" or "POST"
        std::string formBody;       // POST: application/x-www-form-urlencoded text; wiped by the caller (wipe) when it is a secret
        std::string userAgent;
        std::string accept;         // "" = none
        int timeoutSeconds = 15;    // connect and the whole request (each hop)
        size_t maxBytes = 1u << 20; // the answer's size limit; more is refused (Error::TooLarge)
        std::vector<std::string> allowHosts; // lower case host names; a URL on another host is refused, also after a redirect
        bool allowLoopbackHttp = false;      // tests only: "http://127.0.0.1[:port]" and "http://localhost[:port]" are accepted
        int maxRedirects = 2;
        // a redirect may also go to ANOTHER host of allowHosts (still https only): a picture that github.com sends on to its
        // file store. Off: the same host only (the default for everything that sends something)
        bool redirectToAllowedHosts = false;
    };

    enum class Error
    {
        None,
        BadUrl,         // not https, a user name, control characters, a path with ..
        HostNotAllowed, // the host is not in allowHosts (before any byte is sent)
        NoNetwork,      // no connection, a DNS failure, or no way to make HTTPS here
        Timeout,
        Tls,            // the certificate or the host name was refused
        TooLarge,       // the answer was bigger than maxBytes
        RedirectRefused,// to another host, to http, too many hops
        Cancelled,
        Failed,         // anything else (a broken connection, a bad answer from the platform)
    };

    struct Response
    {
        int status = 0;       // the HTTP status; 0 when there was no answer
        std::string body;
        Error error = Error::None;
        std::string location; // one hop's redirect target (what a backend returns for a 3xx; perform() follows it)
    };

    // The blocking call. `cancel` (optional) is polled about every 50 ms; once true the request is dropped (Error::Cancelled).
    Response perform(const Request &request, const std::atomic<bool> *cancel = nullptr);

    // What a platform without `curl` supplies (Android: LauncherBridge -> Java, iOS: NSURLSession): ONE request, the redirects
    // NOT followed (status + location come back), the Request's limits applied by the backend; it never has to check the host
    // or the scheme (perform() did). Set once, before the first request.
    using Backend = std::function<Response(const Request &, const std::atomic<bool> *)>;
    void setTransport(Backend backend);
    bool hasBackend();

    // "https://host[:port]/path": splits an address the project may open. false for anything else. `host` is lower case. A user
    // name, a space or control character, a backslash or a path with ".." is refused. The port is only accepted for the loopback.
    bool splitUrl(const std::string &url, bool allowLoopbackHttp, std::string &scheme, std::string &host, std::string &port, std::string &path);
    bool isLoopbackHost(const std::string &host);
    // true when `url` is acceptable for this request (scheme, plain form, host in allowHosts)
    bool urlPermitted(const std::string &url, const Request &request, Error *why = nullptr);

    // overwrites a secret in memory (a compiler may not drop it)
    void wipe(std::string &s);
    const char *errorText(Error e); // a word for a log ("no-network", "timeout", ...); never the request
}
