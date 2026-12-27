// [sa] RetroAchievements, the network (docs/ACHIEVEMENTS.md "Network", docs/PRIVACY.md): the ONE ach::Server the game and the
// launcher use, over util/https.h. Worker threads make the requests (never the game thread, never the UI thread); the answers
// are handed over by poll() on the thread that evaluates the frames (Core::pump) or, for the launcher, on its own thread.
//
// Which servers may be contacted: the two hosts rcheevos itself uses (kApiHost, kMediaHost) and nothing else. For tests ONE
// switch, SA_ACHIEVEMENTS_SERVER=http://127.0.0.1:PORT (or http://localhost:PORT), points everything at a local fake server; any
// other value is ignored, the game prints that the test server is in use, and while it is on the real hosts are NOT allowed.
// Header + core/achievements/net.cpp: standard C++, util/https.h and core/achievements/client.h (no game headers, no rcheevos).
#pragma once

#include "core/achievements/client.h"
#include "util/https.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace core::ach
{
    inline constexpr const char *kApiHost = "retroachievements.org";           // rc_api_common.c RETROACHIEVEMENTS_HOST
    inline constexpr const char *kMediaHost = "media.retroachievements.org";   // RETROACHIEVEMENTS_IMAGE_HOST
    inline constexpr size_t kMaxApiBytes = 4u << 20;       // the largest answer (a set of 260 achievements is a few hundred KB)
    inline constexpr size_t kMaxBadgeBytes = 256u << 10;   // a badge PNG is a few KB; more is not a badge
    inline constexpr int kApiTimeoutSeconds = 15;
    inline constexpr int kBadgeTimeoutSeconds = 10;

    // The test switch's value when it is valid ("http://127.0.0.1:1234", "http://localhost:1234"), else "". Prints a line (once)
    // when it is in use, and one when a value was refused. `env` is the variable's text (the caller reads it with sa_env).
    std::string testOriginFrom(const std::string &env);
    // The hosts a request may go to: the two of rcheevos, or (a valid test origin) the loopback name only.
    std::vector<std::string> allowedHosts(const std::string &testOrigin);

    // "Failed" kinds shared by the account and the game: what the player is told (docs/ACHIEVEMENTS.md "Messages")
    enum class Failure
    {
        None,
        WrongCredentials, // "Wrong user name or password."
        NoNetwork,        // "Can't reach RetroAchievements. Check your connection."
        ServerTrouble,    // "RetroAchievements is having trouble right now. Try again later."
        TooManyTries,     // "Too many tries. Wait a few minutes and try again."
        UnsupportedGame,  // "This version of the game isn't supported by RetroAchievements."
        TokenRefused,     // "Sign in again." (the token expired or was refused)
        AccountRefused,   // "RetroAchievements did not accept this account." (access denied: banned, not confirmed)
        CannotKeep,       // "Signed in, but this device could not keep the sign-in safely." (the token store refused; nothing was kept)
    };
    const char *failureMessage(Failure f); // the plain English sentence (the screens translate by the enum)
    const char *failureName(Failure f);    // "wrong-credentials" ... for logs and the control channel

    // HTTP status + answer text -> a Failure (None when it looks like a good answer): the one place the rule lives
    //   0 / -1 / -2 (no answer): NoNetwork;   429: TooManyTries;   401 / 403 or the codes invalid_credentials / expired_token /
    //   access_denied: WrongCredentials / TokenRefused / AccountRefused;   5xx, a body that is not JSON: ServerTrouble.
    Failure classifyAnswer(int httpStatus, const std::string &body, bool tokenLogin);

    class HttpServer : public Server
    {
    public:
        struct Options
        {
            std::string userAgent;            // the full text (buildUserAgent + rcheevos' clause)
            std::string testOrigin;           // "" = production; testOriginFrom() output
            std::filesystem::path badgeCache; // "" = badges are kept in memory only
            int apiWorkers = 1;
        };
        explicit HttpServer(Options options);
        ~HttpServer() override; // cancels what is pending (a running curl is killed within 50 ms), joins the workers
        HttpServer(const HttpServer &) = delete;
        HttpServer &operator=(const HttpServer &) = delete;

        void call(const Request &request, std::function<void(const Response &)> done) override;
        // the answers of finished requests, on THIS thread. Safe from any thread (one at a time inside).
        void poll() override;

        // A badge or avatar picture (PNG): the PNG bytes when they are cached (memory or disk), else "" and a download starts; the
        // next call after it finished returns it. `url` must be on the media host (or the test server). Never blocks.
        std::string badge(const std::string &url);
        // Drops the requests that have not started and the answers not handed over yet (a sign-out); their `done` is never called.
        void cancelPending();
        void restrictSession(std::function<bool()> current);

        // for tests and the control channel
        uint64_t requestsSent() const { return sent_.load(); }
        // what the most recent finished request looked like (classify, as for a token login): the session reads it when rc_client's
        // callback says "failed" without saying why
        Failure lastFailure() const { return static_cast<Failure>(lastFailure_.load()); }
        uint64_t badgesFetched() const { return badgesFetched_.load(); }
        const std::string &testOrigin() const { return options_.testOrigin; }
        // the origin the requests of this server go to ("https://retroachievements.org" or the test origin)
        std::string origin() const;

    private:
        struct Job
        {
            uint64_t generation;
            std::function<bool()> current;
            Request request;
            std::function<void(const Response &)> done;
        };
        struct Done
        {
            uint64_t generation;
            std::function<bool()> current;
            std::function<void(const Response &)> done;
            Response response;
        };
        void apiLoop();
        void badgeLoop();
        sa_https::Request base(int timeoutSeconds, size_t maxBytes) const;
        std::string cachePath(const std::string &url) const;
        bool validBadgeUrl(const std::string &url) const;

        Options options_;
        std::atomic<bool> stop_{false}, cancelRequests_{false};
        std::atomic<uint64_t> sent_{0}, badgesFetched_{0};
        std::atomic<int> lastFailure_{0};
        std::mutex mutex_;
        std::condition_variable wake_;
        std::atomic<uint64_t> generation_{0};
        std::function<bool()> current_;
        std::deque<Job> jobs_;
        std::deque<Done> finished_;
        std::vector<std::thread> workers_;
        std::mutex pollMutex_;
        // badges
        std::mutex badgeMutex_;
        std::condition_variable badgeWake_;
        std::deque<std::string> badgeQueue_;
        std::map<std::string, std::string> badges_;   // url -> PNG bytes ("" = asked, not there yet)
        std::map<std::string, int> badgeFailures_;
        std::thread badgeWorker_;
    };

    // A PNG a badge may be: the signature, an IHDR first, width and height at most 512, and the size limit
    bool looksLikeBadgePng(const std::string &bytes);
}
