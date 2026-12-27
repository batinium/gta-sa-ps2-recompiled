// Desktop title registrations point to launchers the player explicitly selected.
// The game-specific launcher remains responsible for setup, play, and updates.
#pragma once

#include "core/library.h"
#include "util/https.h"
#include "util/update_check.h"

#include <atomic>
#include <filesystem>
#include <memory>
#include <map>
#include <optional>
#include <set>
#include <cstdint>
#include <ctime>
#include <utility>
#include <future>
#include <string>
#include <vector>

namespace launcher::library
{
    void discoverCompanions(const std::filesystem::path &checkout);
    std::filesystem::path registered(const core::library::Entry &title);
    bool registerLauncher(const core::library::Entry &title, const std::filesystem::path &picked, std::string &error);
    std::string linkedVersion(const core::library::Entry &title, const std::filesystem::path &launcher);
    bool openLauncher(const core::library::Entry &title, const std::filesystem::path &launcher, bool configure, std::string &error);

    enum class Feedback { Report, GameRequest };
    // Public editor or discussion list for manual use. No user data in the URL.
    std::string feedbackPage(std::string_view titleId, Feedback purpose,
                             std::string_view pinnedRepo = core::library::launcherRepository);
    // Local clipboard context only. Release numbers omit commit and build metadata.
    std::string feedbackBuildContext(std::string_view titleId, const std::string &buildVersion,
                                     const std::string &launcherVersion = core::library::launcherVersion);

    // A user-requested check per repository. LCS and VCS share the same result.
    struct DownloadCounts
    {
        std::optional<uint64_t> full, patch;
    };

    class Feeds
    {
      public:
        ~Feeds();
        void check(const std::string &repo, const update::Version &installed = {});
        void poll();
        bool checking(const std::string &repo) const;
        const update::Result *result(const std::string &repo) const;
        DownloadCounts downloads(const std::string &repo) const;

      private:
        struct Feed
        {
            std::string repo;
            std::future<sa_https::Response> request;
            std::shared_ptr<std::atomic<bool>> cancel;
            update::Version installed;
            update::Result answer;
            bool hasAnswer = false;
            DownloadCounts downloads;
        };
        std::vector<Feed> feeds;
    };

    // Release notices only. A launcher release cannot enter the game source updater.
    class LauncherChannel
    {
      public:
        LauncherChannel(std::string repo, std::string version);
        bool enabled() const { return !repository.empty(); }
        bool checking() const { return feed.checking(repository); }
        void check(bool automaticEnabled, bool manual, int64_t now);
        void poll(int64_t now);
        std::string availableTag() const;
        std::string availableReleaseUrl() const;
        const update::Result *latest() const;

      private:
        std::string repository;
        update::Version installed;
        Feeds feed;
        update::State state;
        std::filesystem::path cache;
    };

    // Explicit refresh of public GitHub package asset downloads. Each
    // repository keeps its last complete totals if its latest scan fails.
    class Popularity
    {
      public:
        ~Popularity();
        void refresh();
        // Automatic check, at most once per UTC day across launcher processes.
        void refreshDaily(int64_t now = std::time(nullptr));
        void poll();
        bool busy() const { return request.valid(); }
        bool failed() const { return refreshFailed; } // no repository succeeded in the latest scan
        bool unavailable(const std::string &repo) const { return unavailableRepos.count(repo) != 0; }
        DownloadCounts totals(const std::string &repo) const;
        bool cached() const;

      private:
        using Snapshot = std::map<std::string, DownloadCounts>;
        void loadCache() const;
        std::future<Snapshot> request;
        std::shared_ptr<std::atomic<bool>> cancel;
        mutable Snapshot counts;
        std::set<std::string> unavailableRepos;
        mutable bool cacheRead = false, fromCache = false;
        bool refreshFailed = false;
    };
}
