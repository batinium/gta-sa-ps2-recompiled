#include "library.h"
#include "library_preferences.h"

#include "model/system.h"
#include "model/json.h"
#include "util/env.h"
#include "util/file_io.h"
#include "util/playtime_lock.h"
#include "util/str.h"
#include "util/sa_home.h"

#if !defined(__ANDROID__) && !defined(SA_IOS)
#include "model/process.h"
#endif
#ifdef __ANDROID__
#include "../../src/android/https_android.h"
#endif

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <limits>
#include <set>
#include <system_error>

namespace fs = std::filesystem;

namespace launcher::library
{
    std::string feedbackPage(std::string_view titleId, Feedback purpose, std::string_view pinnedRepo)
    {
        if (update::validRepoSlug(pinnedRepo) && !core::library::unpublishedRepository(pinnedRepo))
            return std::string(update::kPageHost) + std::string(pinnedRepo) + "/issues/new";
        const core::library::Entry *selected = nullptr;
        for (const auto &title : core::library::titles)
            if (title.id == titleId)
                selected = &title;
        if (!selected || !selected->published || !update::validRepoSlug(selected->repo))
            return {};
        return core::library::projectPage(*selected) + (purpose == Feedback::Report ? "/issues/new" : "/discussions");
    }

    std::string feedbackBuildContext(std::string_view titleId, const std::string &buildVersion,
                                     const std::string &launcherVersion)
    {
        std::string details;
        for (const auto &title : core::library::titles)
            if (titleId == title.id)
            {
                details = std::string("Game: ") + title.name;
                break;
            }
        const auto appendRelease = [&](const char *label, const std::string &version) {
            const auto v = update::installedVersion(version.substr(0, 80));
            if (!v.ok)
                return;
            if (!details.empty())
                details += " | ";
            details += label + std::to_string(v.major) + "." + std::to_string(v.minor) + "." + std::to_string(v.patch);
        };
        appendRelease("Build: ", buildVersion);
        appendRelease("DiscTailor: ", launcherVersion);
        return details;
    }

    namespace
    {
        // A second game ZIP can upgrade a previously registered package. The
        // bootstrap's current version wins over old links until this window
        // installs, rolls back or explicitly links a different executable.
        std::set<fs::path> sessionRegistrations;

        fs::path registration(const core::library::Entry &title)
        {
            const fs::path home = sa_env::isNonEmpty("DT_BOOTSTRAP")
                                      ? pathFrom(sa_env::strOr("DT_STORE")).parent_path() : sa_home::defaultHome();
            return home.is_absolute() ? home / "metadata" / "library" / (std::string(title.launcher) + ".txt") : fs::path();
        }

        bool executable(const fs::path &p)
        {
            std::error_code ec;
            return fs::is_regular_file(p, ec);
        }

        fs::path linkedProgram(const core::library::Entry &title, fs::path p)
        {
            std::error_code ec;
            if (!p.is_absolute())
                return {};
            if (fs::is_directory(p, ec) && p.extension() != ".app")
            {
                for (const fs::path &candidate : {p / title.launcher, p / (std::string(title.launcher) + ".exe"),
                                                  p / (std::string(title.launcher) + ".app")})
                    if (fs::is_regular_file(candidate, ec) || (candidate.extension() == ".app" && fs::is_directory(candidate, ec)))
                        return linkedProgram(title, candidate);
                return {};
            }
            if (p.extension() == ".app")
                p = p / "Contents" / "MacOS" / title.launcher;
            if (p.filename() == title.launcher || p.filename() == (std::string(title.launcher) + ".exe"))
                return executable(p) ? p : fs::path();
            // An AppImage may have a versioned filename. Require its project name to
            // avoid registering a different title by mistake.
            if (p.extension() == ".AppImage" && executable(p))
            {
                const auto name = sa_util::lowerAscii(p.filename().string());
                if (sa_util::startsWith(name, sa_util::lowerAscii(title.assetPrefix) + "-"))
                    return p;
            }
            return {};
        }

        constexpr uint64_t kExactJsonInteger = 9007199254740991ull;

        std::optional<uint64_t> exactDownloadNumber(const Json &value)
        {
            const double n = value.num(-1);
            if (!std::isfinite(n) || n < 0 || n > double(kExactJsonInteger) || std::floor(n) != n)
                return {};
            return uint64_t(n);
        }

        const core::library::Entry *builtinReleaseProject(const std::string &repo)
        {
            for (const auto &title : core::library::titles)
                if (repo == title.repo)
                    return &title;
            return nullptr;
        }

        bool countReleaseDownloads(const Json &assets, DownloadCounts &counts, const core::library::Entry *project,
                                   std::set<uint64_t> *seen = nullptr)
        {
            if (assets.type() != Json::Type::Array)
                return false;
            const std::string assetStem = project ? sa_util::lowerAscii(project->assetPrefix) + "-" : "";
            const std::string launcherStem = project ? sa_util::lowerAscii(project->launcher) + "-" : "";
            const bool allowLegacyApk = project && std::string_view(project->repo) == std::string(update::kRepoOwner) + "/" + update::kRepoName;
            for (size_t j = 0; j < assets.size(); ++j)
            {
                const Json &asset = assets[j];
                const auto name = sa_util::lowerAscii(asset["name"].str());
                if (name.empty())
                    return false;
                const bool sourceDelta = sa_util::startsWith(name, "source-") && sa_util::endsWith(name, ".tar.gz.zst");
                if (project && !sourceDelta && !sa_util::startsWith(name, assetStem) && !sa_util::startsWith(name, launcherStem) &&
                    !(allowLegacyApk && name == "gtasarecompiled-release.apk"))
                    continue;
                const bool patch = sourceDelta || sa_util::endsWith(name, ".patch") || sa_util::endsWith(name, ".delta") ||
                                   sa_util::endsWith(name, ".patch.zst") || sa_util::endsWith(name, ".delta.zst");
                const bool full = sa_util::endsWith(name, ".zip") || sa_util::endsWith(name, ".tar.gz") ||
                                  sa_util::endsWith(name, ".appimage") || sa_util::endsWith(name, ".apk") ||
                                  sa_util::endsWith(name, ".ipa") || sa_util::endsWith(name, ".tar.zst") ||
                                  sa_util::endsWith(name, ".dmg");
                if (!patch && !full)
                    continue;

                const auto count = exactDownloadNumber(asset["download_count"]);
                if (!count)
                    return false;
                if (seen)
                {
                    const auto id = exactDownloadNumber(asset["id"]);
                    if (!id || *id == 0)
                        return false;
                    if (!seen->insert(*id).second)
                        continue;
                }
                auto &total = patch ? counts.patch : counts.full;
                const uint64_t prior = total.value_or(0);
                if (*count > kExactJsonInteger - prior)
                    return false;
                total = prior + *count;
            }
            return true;
        }

        const std::vector<std::string> &builtinPopularityRepos()
        {
            static const auto repos = [] {
                std::vector<std::string> unique;
                for (const auto &title : core::library::titles)
                    if (title.published && std::find(unique.begin(), unique.end(), title.repo) == unique.end())
                        unique.emplace_back(title.repo);
                return unique;
            }();
            return repos;
        }

        fs::path popularityCache()
        {
            const auto home = preferencesRoot();
            return !home.empty() ? home / "github-download-totals-v1.json" : fs::path();
        }

        std::optional<DownloadCounts> scanProjectDownloads(const std::string &repo, const std::atomic<bool> *cancel,
                                                            std::chrono::steady_clock::time_point deadline)
        {
            using namespace std::chrono;
            constexpr size_t kPageSize = 100;
            constexpr unsigned kMaxPages = 10;
            DownloadCounts counts{0, 0};
            const auto *project = builtinReleaseProject(repo);
            std::set<uint64_t> releasesSeen, assetsSeen;
            sa_https::Request req;
            req.userAgent = "RecompiledLauncher-library";
            req.accept = "application/vnd.github+json";
            req.allowHosts = {"api.github.com"};
            req.maxRedirects = 0;
            req.maxBytes = 8u << 20;
            // Keep the original cache key across the SA rename. Redirects stay disabled.
            const std::string transition = update::kTransitionFeed;
            const auto endpoint = repo == update::kOriginalProject ? transition.substr(0, transition.find('?'))
                                                                   : "https://api.github.com/repos/" + repo + "/releases";
            for (unsigned page = 1; page <= kMaxPages; ++page)
            {
                const auto remaining = duration_cast<seconds>(deadline - steady_clock::now()).count();
                if (cancel->load() || remaining <= 0)
                    return {};
                req.timeoutSeconds = int(std::min<int64_t>(remaining, 5));
                req.url = endpoint + "?per_page=" + std::to_string(kPageSize) +
                          "&page=" + std::to_string(page);
                const auto response = sa_https::perform(req, cancel);
                if (response.status != 200 || response.error != sa_https::Error::None || steady_clock::now() >= deadline)
                    return {};

                bool ok = false;
                const Json rows = Json::parse(response.body, &ok);
                if (!ok || rows.type() != Json::Type::Array || rows.size() > kPageSize)
                    return {};
                for (size_t i = 0; i < rows.size(); ++i)
                {
                    const auto &release = rows[i];
                    if (!release.isObject() || (release.has("draft") && release["draft"].type() != Json::Type::Bool))
                        return {};
                    if (release["draft"].boolean())
                        continue;
                    const auto id = exactDownloadNumber(release["id"]);
                    if (!id || *id == 0)
                        return {};
                    if (releasesSeen.insert(*id).second && !countReleaseDownloads(release["assets"], counts, project, &assetsSeen))
                        return {};
                }
                // An exact multiple still needs a short (possibly empty) final
                // page. Hitting the budget without one yields no totals.
                if (rows.size() < kPageSize)
                    return counts;
            }
            return {};
        }
    }

    static fs::path companionFolder;

    void discoverCompanions(const fs::path &checkout)
    {
        // Only a developer checkout with the shared build tools can have sibling launchers.
        // Do not scan a downloads folder, the executable search path, or mounted discs.
        std::error_code ec;
        if (checkout.is_absolute() && fs::exists(checkout / ".git", ec) &&
            fs::is_regular_file(checkout / "tools" / "build.py", ec))
            companionFolder = checkout;
    }

    fs::path registered(const core::library::Entry &title)
    {
        // [sa] Old registrations and sibling test builds cannot publish a private game.
        if (!title.published)
            return {};
        const fs::path file = registration(title);
        if (file.empty())
            return {};
        const bool managed = sa_env::isNonEmpty("DT_BOOTSTRAP") && *title.project;
        if (managed && !sessionRegistrations.count(file))
        {
            const auto key = "DT_" + sa_util::upper(title.project);
            if (auto exe = linkedProgram(title, pathFrom(sa_env::strOr(key.c_str()))); !exe.empty())
                return exe;
        }
        const std::string text = sa_util::readFile(file);
        if (!text.empty())
            if (auto exe = linkedProgram(title, pathFrom(text)); !exe.empty())
                return exe;
        if (managed)
            return {};
        return companionFolder.empty() ? fs::path() : linkedProgram(title, companionFolder);
    }

    bool registerLauncher(const core::library::Entry &title, const fs::path &picked, std::string &error)
    {
        if (!title.published)
        {
            error = "Coming soon";
            return false;
        }
        const fs::path exe = linkedProgram(title, picked);
        if (exe.empty() || !exe.is_absolute() || pathText(exe).find_first_of("\r\n") != std::string::npos)
        {
            error = "Choose the matching launcher executable or app.";
            return false;
        }
        const fs::path file = registration(title);
        if (file.empty() || !sa_util::writeFileAtomic(file, pathText(exe)))
        {
            error = "The launcher location could not be saved.";
            return false;
        }
        sessionRegistrations.insert(file);
        return true;
    }

    std::string linkedVersion(const core::library::Entry &title, const fs::path &exe)
    {
        if (exe.empty())
            return {};
        // Standard desktop distributions carry source beside the launcher or
        // under Contents/Resources on macOS. Unknown layouts stay unknown.
        const fs::path dir = exe.parent_path();
        for (const fs::path &file : {dir / "source" / title.versionFile,
                                     dir.parent_path() / "Resources" / "source" / title.versionFile,
                                     dir / title.versionFile,
                                     (dir.filename() == "MacOS" && dir.parent_path().filename() == "Contents"
                                          ? dir.parent_path().parent_path().parent_path() : dir) / title.versionFile})
        {
            const std::string text = sa_util::readFile(file);
            const update::Version version = update::installedVersion(text);
            if (version.ok)
                return version.text;
        }
        return {};
    }

    bool openLauncher(const core::library::Entry &title, const fs::path &exe, bool configure, std::string &error)
    {
        if (!title.published)
        {
            error = "Coming soon";
            return false;
        }
#if defined(__ANDROID__) || defined(SA_IOS)
        (void)title; (void)exe; (void)configure;
        error = "Open this title's app on your device.";
        return false;
#else
        if (linkedProgram(title, exe).empty())
        {
            error = "The registered launcher could not be found.";
            return false;
        }
        std::vector<std::string> args{pathText(exe)};
        // A linked launcher may have automatic play enabled for a normal startup.
        if (!configure)
            args.emplace_back("--return-to-launcher");
        if (std::count_if(std::begin(core::library::titles), std::end(core::library::titles),
                          [&](const auto &other) { return sameProject(title, other); }) > 1)
            args.insert(args.end(), {"--game", title.id});
        Process::Options options;
        options.cwd = exe.parent_path();
        options.killOnClose = false;
        // The current game's overrides must not select another title's data.
        // shared-ok: Clear inherited data overrides for every supported host before the handoff.
        for (const char *name : {"SA_HOME", "SA_HOME_DEFAULT", "SA_SETTINGS_INI", "SA_ISO", "BULLY_ISO", "LCS_ISO", "VCS_ISO",
                                 "RECOMP_GAME", "RECOMP_ISO", "RECOMPLAUNCHER_MODE", "SA_DATA_DIR", "SA_BUILD_DIR", "BULLY_DATA_DIR", "BULLY_BUILD_DIR",
                                 "VCS_DATA_DIR", "VCS_BUILD_DIR", "LCS_DATA_DIR", "LCS_BUILD_DIR", "RECOMPLAUNCHER",
                                 "RECOMPLAUNCHER_DATA", "SA_LAUNCHER_EXE", "SA_LAUNCHER_PID"})
            options.env.push_back({name, ""});
#if defined(__linux__)
        // AppRun prepends its own toolchain. The destination package resolves
        // its own bundle, and a native launcher needs the system tools.
        if (const std::string tools = sa_env::strOr("SA_BUNDLED_TOOLS"); !tools.empty())
        {
            for (const char *name : {"SA_SYNC_INCREMENTAL", "SA_BUNDLED_TOOLS", "SA_CMAKE", "SA_NINJA", "SA_OWN_LAUNCHER"})
                options.env.push_back({name, ""});
            const std::string prefix = tools + "/python/bin:" + tools + "/llvm/bin:" + tools + "/bin:" + tools + "/cmake/bin:";
            const std::string searchPath = sa_env::strOr("PATH");
            if (sa_util::startsWith(searchPath, prefix))
                options.env.push_back({"PATH", searchPath.substr(prefix.size())});
        }
#endif
        if (sa_env::isNonEmpty("DT_BOOTSTRAP"))
        {
            options.env.push_back({"SA_DISCTAILOR_CATALOGUE", "1"});
            for (const char *name : {"DT_BOOTSTRAP", "DT_PYTHON", "DT_STORE", "DT_INDEX", "DT_SESSION", "DT_VERSION",
                                     "DT_LAUNCHER", "DT_SA", "DT_STORIES", "DT_PREV_LAUNCHER", "DT_PREV_SA", "DT_PREV_STORIES"})
                options.env.push_back({name, ""});
        }
        options.env.push_back({"SA_LIBRARY_CONFIGURE", configure ? "1" : ""});
        // A file avoids a pipe owned by this short-lived Process on Windows.
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        options.outputFile = registration(title).parent_path() / (std::string(title.id) + "-" + std::to_string(stamp) + ".log");
        // The opened launcher owns its own window and lifetime.
        Process process;
        return process.start(args, options, error);
#endif
    }

    Feeds::~Feeds()
    {
        for (Feed &feed : feeds)
            if (feed.cancel)
                *feed.cancel = true;
    }

    void Feeds::check(const std::string &repo, const update::Version &installed)
    {
        if (core::library::unpublishedRepository(repo))
            return;
        for (Feed &feed : feeds)
            if (feed.repo == repo && feed.request.valid())
                return;
        auto it = std::find_if(feeds.begin(), feeds.end(), [&](const Feed &f) { return f.repo == repo; });
        if (it == feeds.end())
        {
            feeds.emplace_back();
            it = feeds.end() - 1;
            it->repo = repo;
        }
        sa_https::Request request;
        it->installed = installed;
        // The shared launcher and the original game share a repository but
        // retain separate tag filters. No redirect or second request is needed.
        const bool sharedRepo = repo == update::kOriginalProject || repo == update::kRenamedProject;
        request.url = sharedRepo && !update::testApiActive() ? update::kTransitionFeed : update::url(repo);
        request.allowHosts = {"api.github.com"};
        request.userAgent = "RecompiledLauncher-library";
        request.accept = "application/vnd.github+json";
#ifdef __ANDROID__
        sa_android_https::installBackends();
#endif
        it->cancel = std::make_shared<std::atomic<bool>>(false);
        const auto cancel = it->cancel;
        it->request = std::async(std::launch::async, [request, cancel] { return sa_https::perform(request, cancel.get()); });
    }

    // [sa] DiscTailor inherits the old SA releases when the repository is renamed.
    static std::string_view launcherTagPrefix(const std::string &repo)
    {
        return sa_util::lower(repo) == sa_util::lower(core::library::launcherRepository) ? "disctailor-v" : "";
    }

    void Feeds::poll()
    {
        for (Feed &feed : feeds)
            if (feed.request.valid() && feed.request.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            {
                const sa_https::Response response = feed.request.get();
                feed.answer = update::evaluate(response.status, response.body, feed.installed, false, launcherTagPrefix(feed.repo));
                feed.downloads = {};
                bool ok = false;
                const Json releases = Json::parse(response.body, &ok);
                if (ok && releases.type() == Json::Type::Array && !feed.answer.release.tag.empty())
                    for (size_t i = 0; i < releases.size(); ++i)
                    {
                        if (releases[i]["tag_name"].str() != feed.answer.release.tag)
                            continue;
                        DownloadCounts counts;
                        if (countReleaseDownloads(releases[i]["assets"], counts, builtinReleaseProject(feed.repo)))
                            feed.downloads = counts;
                        break;
                    }
                feed.hasAnswer = true;
            }
    }

    bool Feeds::checking(const std::string &repo) const
    {
        for (const Feed &feed : feeds)
            if (feed.repo == repo)
                return feed.request.valid();
        return false;
    }

    const update::Result *Feeds::result(const std::string &repo) const
    {
        for (const Feed &feed : feeds)
            if (feed.repo == repo && feed.hasAnswer)
                return &feed.answer;
        return nullptr;
    }
    DownloadCounts Feeds::downloads(const std::string &repo) const
    {
        for (const Feed &feed : feeds)
            if (feed.repo == repo && feed.hasAnswer)
                return feed.downloads;
        return {};
    }


    static bool launcherReleaseTag(const std::string &tag)
    {
        // A tag must remain a single path segment on the pinned repository.
        return !tag.empty() && tag.size() <= 128 && tag.find("..") == std::string::npos &&
               tag.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._+-") == std::string::npos;
    }

    LauncherChannel::LauncherChannel(std::string repo, std::string version)
        : installed(update::parseVersion(version))
    {
        if (repo.empty() || !installed.ok || update::repoSlug(repo) != repo)
            return;
        for (const auto &title : core::library::titles)
            if (sa_util::lower(repo) == sa_util::lower(title.repo))
                return;
        repository = std::move(repo);
        const auto home = preferencesRoot();
        if (!home.empty())
        {
            std::string key = repository;
            std::replace(key.begin(), key.end(), '/', '+'); // '+' is not a valid repository character
            cache = home / ("launcher-" + key + ".json");
            state = update::loadState(cache, launcherTagPrefix(repository));
            if (state.lastChannel != repository)
                state = {};
        }
    }

    void LauncherChannel::check(bool automaticEnabled, bool manual, int64_t now)
    {
        if (!enabled() || checking() || (!manual && !automaticEnabled))
            return;
        if (manual || update::shouldCheck(automaticEnabled, now, state))
            feed.check(repository, installed);
    }

    const update::Result *LauncherChannel::latest() const
    {
        static const update::Result malformed{update::Outcome::Malformed, {}, {}};
        const auto *answer = feed.result(repository);
        if (answer && answer->release.version.ok && !launcherReleaseTag(answer->release.tag))
            return &malformed;
        return answer;
    }

    void LauncherChannel::poll(int64_t now)
    {
        if (!checking())
            return;
        feed.poll();
        if (checking())
            return;
        if (const auto *answer = latest())
        {
            state = update::afterCheck(state, now, *answer);
            // This cache is shared by titles with different bundled launcher versions.
            // Keep the latest tag even when this particular installation is current.
            if (answer->outcome == update::Outcome::UpToDate)
            {
                state.known.tag = answer->release.tag;
                state.known.version = answer->release.version;
            }
            state.lastChannel = repository;
            if (!cache.empty())
                update::saveState(cache, state);
        }
    }

    std::string LauncherChannel::availableTag() const
    {
        const auto &known = state.known;
        if (!enabled() || !known.version.ok || !known.version.pre.empty() ||
            update::compareVersions(known.version, installed) <= 0)
            return {};
        return launcherReleaseTag(known.tag) ? known.tag : std::string();
    }

    std::string LauncherChannel::availableReleaseUrl() const
    {
        const std::string tag = availableTag();
        if (tag.empty())
            return {};
        return "https://github.com/" + repository + "/releases/tag/" + tag;
    }

    Popularity::~Popularity()
    {
        if (cancel)
            *cancel = true;
    }

    void Popularity::loadCache() const
    {
        if (cacheRead)
            return;
        cacheRead = true;
        const fs::path file = popularityCache();
        std::error_code ec;
        if (file.empty() || fs::file_size(file, ec) > 32 * 1024 || ec)
            return;

        bool ok = false;
        const Json root = Json::parse(sa_util::readFile(file), &ok);
        if (!ok || root["version"].num(-1) != 1 || !root["repos"].isObject())
            return;
        Snapshot snapshot;
        for (const auto &repo : builtinPopularityRepos())
        {
            const auto &row = root["repos"][repo];
            DownloadCounts count{exactDownloadNumber(row["full"]), exactDownloadNumber(row["patch"])};
            if (count.full && count.patch)
                snapshot.emplace(repo, count);
        }
        counts = std::move(snapshot);
        fromCache = !counts.empty();
    }

    void Popularity::refresh()
    {
        loadCache();
        if (busy())
            return;
        refreshFailed = false;
#ifdef __ANDROID__
        sa_android_https::installBackends();
#endif
        cancel = std::make_shared<std::atomic<bool>>(false);
        request = std::async(std::launch::async, [stop = cancel]() {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(24);
            Snapshot snapshot;
            for (const auto &repo : builtinPopularityRepos())
            {
                const auto count = scanProjectDownloads(repo, stop.get(), deadline);
                if (count)
                    snapshot.emplace(repo, *count);
            }
            return snapshot;
        });
    }

    void Popularity::refreshDaily(int64_t now)
    {
        const auto cache = popularityCache();
        if (busy() || cache.empty() || now < 0 || builtinPopularityRepos().empty())
            return;
        const auto day = std::chrono::duration_cast<std::chrono::days>(std::chrono::seconds(now)).count();
        {
            const auto file = cache.parent_path() / "github-download-attempt-day";
            const sa_util::playtime::MetadataLock lock(file.parent_path());
            if (!lock)
                return;
            std::error_code ec;
            if (fs::is_regular_file(fs::symlink_status(file, ec)) && fs::file_size(file, ec) <= 24 && !ec)
            {
                const std::string saved = sa_util::readFile(file);
                int64_t lastDay = -1;
                const char *end = saved.data() + saved.size();
                const auto parsed = std::from_chars(saved.data(), end, lastDay);
                if (parsed.ec == std::errc() && parsed.ptr == end && lastDay >= day)
                    return;
            }
            // Record the attempt before contacting the provider. A failed
            // request or closed launcher must not trigger repeated attempts.
            if (!sa_util::writeFileAtomic(file, std::to_string(day)))
                return;
        }
        refresh();
    }

    void Popularity::poll()
    {
        if (!busy() || request.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        auto snapshot = request.get();
        unavailableRepos.clear();
        fromCache = false;
        for (const auto &repo : builtinPopularityRepos())
        {
            const auto refreshed = snapshot.find(repo);
            if (refreshed != snapshot.end())
            {
                counts[repo] = refreshed->second;
                continue;
            }
            unavailableRepos.insert(repo);
            fromCache = fromCache || counts.count(repo) != 0;
        }
        refreshFailed = snapshot.empty();
        if (refreshFailed)
            return;

        // Publish complete per-repository totals together. A failed scan
        // preserves the previous row, if any, without caching a partial sum.
        const auto file = popularityCache();
        if (file.empty())
            return;
        std::string data = "{\"version\":1,\"repos\":{";
        bool first = true;
        for (const auto &[repo, count] : counts)
        {
            if (!first)
                data += ',';
            first = false;
            data += jsonQuote(repo) + ":{\"full\":" + std::to_string(count.full.value()) +
                    ",\"patch\":" + std::to_string(count.patch.value()) + "}";
        }
        sa_util::writeFileAtomic(file, data + "}}\n");
    }

    DownloadCounts Popularity::totals(const std::string &repo) const
    {
        loadCache();
        const auto it = counts.find(repo);
        return it == counts.end() ? DownloadCounts{} : it->second;
    }

    bool Popularity::cached() const
    {
        loadCache();
        return fromCache;
    }
}
