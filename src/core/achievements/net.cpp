// [sa] See core/achievements/net.h and docs/ACHIEVEMENTS.md "Network".
#include "core/achievements/net.h"

#include "util/file_io.h"
#include "util/str.h"

#include <iterator>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <system_error>

namespace core::ach
{
    namespace
    {
        // the string value of "key": "..." in a flat JSON text ("" when absent); enough for the server's {"Success":..,"Error":..,"Code":..}
        std::string jsonString(const std::string &body, const char *key)
        {
            const std::string k = std::string("\"") + key + "\"";
            size_t at = body.find(k);
            if (at == std::string::npos)
                return "";
            at = body.find(':', at + k.size());
            if (at == std::string::npos)
                return "";
            at = body.find_first_not_of(" \t\r\n", at + 1);
            if (at == std::string::npos || body[at] != '"')
                return "";
            const size_t end = body.find('"', at + 1);
            return end == std::string::npos ? "" : body.substr(at + 1, end - at - 1);
        }
        // "Success": true / false (default true when the key is absent)
        bool jsonSuccess(const std::string &body)
        {
            size_t at = body.find("\"Success\"");
            if (at == std::string::npos)
                return true;
            at = body.find(':', at);
            at = at == std::string::npos ? at : body.find_first_not_of(" \t\r\n", at + 1);
            return at == std::string::npos || body.compare(at, 5, "false") != 0;
        }
        bool looksLikeJsonObject(const std::string &body)
        {
            const size_t a = body.find_first_not_of(" \t\r\n");
            return a != std::string::npos && body[a] == '{' && body.find('}') != std::string::npos;
        }
        bool hasText(const std::string &hay, const char *needle) { return sa_util::lowerAscii(hay).find(needle) != std::string::npos; }
    }

    const char *failureMessage(Failure f)
    {
        switch (f)
        {
        case Failure::None: return "";
        case Failure::WrongCredentials: return "Wrong user name or password.";
        case Failure::NoNetwork: return "Can't reach RetroAchievements. Check your connection.";
        case Failure::ServerTrouble: return "RetroAchievements is having trouble right now. Try again later.";
        case Failure::TooManyTries: return "Too many tries. Wait a few minutes and try again.";
        case Failure::UnsupportedGame: return "This version of the game isn't supported by RetroAchievements.";
        case Failure::TokenRefused: return "Your sign-in has run out. Sign in again.";
        case Failure::AccountRefused: return "RetroAchievements did not accept this account.";
        case Failure::CannotKeep: return "Signed in, but this device could not keep the sign-in safely. Nothing was saved.";
        }
        return "";
    }

    const char *failureName(Failure f)
    {
        static constexpr const char *kNames[] = {"none", "wrong-credentials", "no-network", "server-trouble", "too-many-tries",
                                                 "unsupported-game", "token-refused", "account-refused", "cannot-keep"}; // the order of Failure
        static_assert(std::size(kNames) == static_cast<size_t>(Failure::CannotKeep) + 1);
        const auto i = static_cast<size_t>(f);
        return i < std::size(kNames) ? kNames[i] : "none";
    }

    Failure classifyAnswer(int status, const std::string &body, bool tokenLogin)
    {
        if (status <= 0)
            return Failure::NoNetwork;
        if (status == 429)
            return Failure::TooManyTries;
        if (status >= 500)
            return Failure::ServerTrouble;
        const bool json = looksLikeJsonObject(body);
        const std::string code = json ? jsonString(body, "Code") : "";
        if (code == "invalid_credentials")
            return tokenLogin ? Failure::TokenRefused : Failure::WrongCredentials;
        if (code == "expired_token")
            return Failure::TokenRefused;
        if (code == "access_denied")
            return tokenLogin ? Failure::TokenRefused : Failure::AccountRefused;
        if (status == 401)
            return tokenLogin ? Failure::TokenRefused : Failure::WrongCredentials;
        if (status == 403)
            return tokenLogin ? Failure::TokenRefused : Failure::AccountRefused;
        if (status >= 400 || !json)
            return Failure::ServerTrouble;
        if (!jsonSuccess(body))
        {
            const std::string err = jsonString(body, "Error");
            if (hasText(err, "password") || hasText(err, "invalid user"))
                return tokenLogin ? Failure::TokenRefused : Failure::WrongCredentials;
            return Failure::ServerTrouble;
        }
        return Failure::None;
    }

    std::string testOriginFrom(const std::string &env)
    {
        if (env.empty())
            return "";
        std::string scheme, host, port, path;
        if (sa_https::splitUrl(env, true, scheme, host, port, path) && scheme == "http" && sa_https::isLoopbackHost(host) && !port.empty() &&
            (path == "/" || path.empty()))
        {
            std::fprintf(stderr, "[sa-ach] TEST SERVER in use: %s (the real RetroAchievements servers are NOT contacted)\n", env.c_str());
            return "http://" + host + ":" + port;
        }
        std::fprintf(stderr, "[sa-ach] SA_ACHIEVEMENTS_SERVER ignored: only http://127.0.0.1:PORT or http://localhost:PORT is accepted\n");
        return "";
    }

    std::vector<std::string> allowedHosts(const std::string &testOrigin)
    {
        if (!testOrigin.empty())
        {
            std::string s, h, p, q;
            sa_https::splitUrl(testOrigin, true, s, h, p, q);
            return {h};
        }
        return {kApiHost, kMediaHost};
    }

    bool looksLikeBadgePng(const std::string &b)
    {
        static const unsigned char sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
        if (b.size() < 33 || b.size() > kMaxBadgeBytes || std::memcmp(b.data(), sig, 8) != 0 || std::memcmp(b.data() + 12, "IHDR", 4) != 0)
            return false;
        auto be32 = [&](size_t at) {
            return (uint32_t(uint8_t(b[at])) << 24) | (uint32_t(uint8_t(b[at + 1])) << 16) | (uint32_t(uint8_t(b[at + 2])) << 8) | uint32_t(uint8_t(b[at + 3]));
        };
        const uint32_t w = be32(16), h = be32(20);
        return w >= 1 && h >= 1 && w <= 512 && h <= 512;
    }

    // ---- HttpServer ---------------------------------------------------------------------------------------------------------

    HttpServer::HttpServer(Options options) : options_(std::move(options))
    {
        for (int i = 0; i < std::max(1, options_.apiWorkers); ++i)
            workers_.emplace_back([this] { apiLoop(); });
        badgeWorker_ = std::thread([this] { badgeLoop(); });
    }

    HttpServer::~HttpServer()
    {
        stop_.store(true);
        cancelRequests_.store(true); // a request in flight is dropped (a curl process is killed within ~50 ms): the quit never waits for one
        wake_.notify_all();
        badgeWake_.notify_all();
        for (std::thread &t : workers_)
            if (t.joinable())
                t.join();
        if (badgeWorker_.joinable())
            badgeWorker_.join();
    }

    std::string HttpServer::origin() const { return options_.testOrigin.empty() ? std::string("https://") + kApiHost : options_.testOrigin; }

    sa_https::Request HttpServer::base(int timeoutSeconds, size_t maxBytes) const
    {
        sa_https::Request r;
        r.userAgent = options_.userAgent;
        r.timeoutSeconds = timeoutSeconds;
        r.maxBytes = maxBytes;
        r.allowHosts = allowedHosts(options_.testOrigin);
        r.allowLoopbackHttp = !options_.testOrigin.empty();
        return r;
    }

    void HttpServer::call(const Request &request, std::function<void(const Response &)> done)
    {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            jobs_.push_back({generation_, current_, request, std::move(done)});
        }
        wake_.notify_one();
    }

    void HttpServer::restrictSession(std::function<bool()> current)
    {
        std::lock_guard<std::mutex> lk(mutex_);
        current_ = std::move(current);
    }

    void HttpServer::cancelPending()
    {
        std::lock_guard<std::mutex> lk(mutex_);
        ++generation_;
        for (auto &job : jobs_)
            sa_https::wipe(job.request.postData);
        jobs_.clear();
        finished_.clear(); // answers not handed over yet are dropped too (a sign-out: nothing of the old session is wanted)
    }

    void HttpServer::apiLoop()
    {
        for (;;)
        {
            Job job;
            {
                std::unique_lock<std::mutex> lk(mutex_);
                wake_.wait(lk, [this] { return stop_.load() || !jobs_.empty(); });
                if (stop_.load())
                    return;
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            if (job.current && !job.current())
            {
                sa_https::wipe(job.request.postData);
                continue;
            }
            sa_https::Request r = base(kApiTimeoutSeconds, kMaxApiBytes);
            r.url = job.request.url;
            r.userAgent = job.request.userAgent.empty() ? options_.userAgent : job.request.userAgent;
            r.accept = "application/json";
            if (!job.request.postData.empty())
            {
                r.method = "POST";
                r.formBody = job.request.postData;
            }
            // the request is on the wire only now; a refused URL never leaves (HostNotAllowed / BadUrl)
            sent_.fetch_add(1);
            sa_https::Response h = sa_https::perform(r, &cancelRequests_);
            sa_https::wipe(r.formBody);
            sa_https::wipe(job.request.postData);
            Response resp;
            if (h.error == sa_https::Error::None)
            {
                resp.httpStatus = h.status;
                resp.body = std::move(h.body);
            }
            else
            {
                // no answer: rcheevos retries a "retryable" one (unlocks are kept and sent later); a refused URL is our own bug
                resp.httpStatus = (h.error == sa_https::Error::HostNotAllowed || h.error == sa_https::Error::BadUrl) ? kClientError : kRetryableClientError;
                resp.body = sa_https::errorText(h.error);
            }
            lastFailure_.store(static_cast<int>(classifyAnswer(resp.httpStatus, resp.body, true)));
            if (stop_.load())
                return; // quitting: the answer is not delivered
            {
                std::lock_guard<std::mutex> lk(mutex_);
                if (job.generation != generation_)
                    continue;
                finished_.push_back({job.generation, std::move(job.current), std::move(job.done), std::move(resp)});
            }
        }
    }

    void HttpServer::poll()
    {
        std::lock_guard<std::mutex> once(pollMutex_);
        for (;;)
        {
            Done d;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                if (finished_.empty())
                    return;
                d = std::move(finished_.front());
                finished_.pop_front();
            }
            if (d.done && d.generation == generation_ && (!d.current || d.current()))
                d.done(d.response);
        }
    }

    // ---- badges -------------------------------------------------------------------------------------------------------------

    bool HttpServer::validBadgeUrl(const std::string &url) const
    {
        std::string scheme, host, port, path;
        if (!sa_https::splitUrl(url, !options_.testOrigin.empty(), scheme, host, port, path))
            return false;
        const std::vector<std::string> hosts = options_.testOrigin.empty() ? std::vector<std::string>{kMediaHost} : allowedHosts(options_.testOrigin);
        if (std::find(hosts.begin(), hosts.end(), host) == hosts.end())
            return false;
        return path.size() < 100 && (path.rfind("/Badge/", 0) == 0 || path.rfind("/UserPic/", 0) == 0) && sa_util::endsWith(path, ".png") &&
               path.find('?') == std::string::npos;
    }

    std::string HttpServer::cachePath(const std::string &url) const
    {
        if (options_.badgeCache.empty())
            return "";
        std::string name;
        for (char c : url.substr(url.rfind("/Badge/") != std::string::npos ? url.rfind("/Badge/") + 7 : url.rfind('/') + 1))
            name.push_back((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-' || c == '.' ? c : '_');
        if (url.find("/UserPic/") != std::string::npos)
            name = "user_" + name;
        return name.empty() || name == "." || name == ".." ? "" : (options_.badgeCache / name).string();
    }

    std::string HttpServer::badge(const std::string &url)
    {
        if (!validBadgeUrl(url))
            return "";
        std::lock_guard<std::mutex> lk(badgeMutex_);
        auto it = badges_.find(url);
        if (it != badges_.end())
            return it->second;
        if (badgeFailures_[url] >= 3)
            return "";
        std::string cached;
        const std::string file = cachePath(url);
        if (!file.empty() && sa_util::readFile(file, cached) && looksLikeBadgePng(cached))
        {
            badges_[url] = cached;
            return cached;
        }
        badges_[url] = "";
        badgeQueue_.push_back(url);
        badgeWake_.notify_one();
        return "";
    }

    void HttpServer::badgeLoop()
    {
        for (;;)
        {
            std::string url;
            {
                std::unique_lock<std::mutex> lk(badgeMutex_);
                badgeWake_.wait(lk, [this] { return stop_.load() || !badgeQueue_.empty(); });
                if (stop_.load())
                    return;
                url = badgeQueue_.front();
                badgeQueue_.pop_front();
            }
            sa_https::Request r = base(kBadgeTimeoutSeconds, kMaxBadgeBytes);
            r.url = url;
            r.accept = "image/png";
            sent_.fetch_add(1);
            sa_https::Response h = sa_https::perform(r, &cancelRequests_);
            std::lock_guard<std::mutex> lk(badgeMutex_);
            if (h.error == sa_https::Error::None && h.status == 200 && looksLikeBadgePng(h.body))
            {
                const std::string file = cachePath(url);
                if (!file.empty())
                {
                    std::error_code ec;
                    std::filesystem::create_directories(options_.badgeCache, ec);
                    sa_util::writeFileAtomic(file, h.body);
                }
                badges_[url] = std::move(h.body);
                badgesFetched_.fetch_add(1);
            }
            else
            {
                badges_.erase(url); // asked again later (at most 3 times)
                ++badgeFailures_[url];
            }
        }
    }
}
