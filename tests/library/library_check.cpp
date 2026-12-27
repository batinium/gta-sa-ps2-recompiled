// Synthetic catalogue and package metadata. No network, game data or launcher processes.
#include "model/library_catalog.h"
#include "model/library.h"
#include "model/process.h"

#include <chrono>
#include <atomic>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <vector>
#include <ctime>
#include <set>
#include <string>
#include <thread>

// Linking the feed model also links its desktop handoff. This fixture never launches a process.
namespace launcher
{
    Process::~Process() = default;
    bool Process::start(const std::vector<std::string> &, const Options &, std::string &) { return false; }
}

namespace lib = launcher::library;
namespace fs = std::filesystem;
int failures = 0;
void check(bool ok, const char *what)
{
    if (!ok)
    {
        ++failures;
        std::cerr << "FAIL " << what << '\n';
    }
}

void waitCatalog(lib::Catalog &c)
{
    for (int i = 0; i < 500 && (c.busy() || c.manifestBusy()); ++i)
    {
        c.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    check(!c.busy() && !c.manifestBusy(), "catalogue request completed");
}

std::string popularityPage(int page)
{
    if (page == 2)
        return R"([{"id":101,"draft":false,"assets":[{"id":201,"name":"second.zip","download_count":5},{"id":202,"name":"second.delta.zst","download_count":3},{"id":101,"name":"first.zip","download_count":400}]},{"id":102,"draft":true,"assets":[{"id":203,"name":"draft.zip","download_count":900}]},{"id":1,"draft":false,"assets":[{"id":204,"name":"duplicate.zip","download_count":900}]}])";
    std::string body = "[";
    for (int i = 1; i <= 100; ++i)
    {
        if (i != 1)
            body += ",";
        body += "{\"id\":" + std::to_string(i) + ",\"draft\":false,\"assets\":";
        body += i == 1 ? R"([{"id":101,"name":"first.zip","download_count":7},{"id":102,"name":"first.patch.zst","download_count":2},{"id":103,"name":"libdwarf-test.tar.gz","download_count":999},{"id":104,"name":"launcher-test.zip","download_count":0},{"id":105,"name":"source-base-target-123.tar.gz.zst","download_count":0}])" : "[]";
        body += "}";
    }
    return body + "]";
}

void checkPopularity()
{
    std::set<std::string> repos;
    for (const auto &title : core::library::titles)
        if (title.published)
            repos.insert(title.repo);
    std::atomic<int> calls{0};
    std::atomic<bool> invalidUrl{false};
    std::atomic<int> mode{0}; // 1: HTTP failure, 2: malformed asset ID, 3: one repository unavailable
    sa_https::setTransport([&](const sa_https::Request &request, const std::atomic<bool> *) {
        ++calls;
        int page = 0;
        bool firstRepo = false;
        std::string prefix;
        for (const auto &repo : repos)
            for (int p = 1; p <= 2; ++p)
                if (request.url == (repo == "batinium/gta-sa-ps2-recompiled" ? std::string("https://api.github.com/repositories/1467410758")
                                                                            : "https://api.github.com/repos/" + repo) +
                                   "/releases?per_page=100&page=" + std::to_string(p))
                {
                    page = p;
                    firstRepo = repo == *repos.begin();
                    for (const auto &title : core::library::titles)
                        if (repo == title.repo)
                            prefix = title.assetPrefix;
                }
        if (!page)
        {
            invalidUrl = true;
            return sa_https::Response{400, {}};
        }
        if (mode == 1)
            return sa_https::Response{503, {}};
        if (mode == 3 && firstRepo)
            return sa_https::Response{404, {}};
        std::string body = popularityPage(page);
        for (const std::string name : {"first.zip", "first.patch.zst", "second.zip", "second.delta.zst", "duplicate.zip"})
            for (size_t at = 0; (at = body.find("\"" + name + "\"", at)) != std::string::npos; at += prefix.size() + name.size() + 3)
                body.replace(at, name.size() + 2, "\"" + prefix + "-" + name + "\"");
        if (mode == 2 && page == 2)
            body.replace(body.find("\"id\":201"), 8, "\"missing\":201");
        if (mode == 3 && page == 1)
            body.replace(body.find("\"download_count\":7"), 18, "\"download_count\":17");
        return sa_https::Response{200, body};
    });
    auto wait = [](lib::Popularity &p) {
        for (int i = 0; i < 5000 && p.busy(); ++i)
        {
            p.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(!p.busy(), "popularity request completed");
    };
    {
        lib::Popularity p;
        check(!p.totals(*repos.begin()).full && calls == 0, "empty cache makes no network requests");
        mode = 3;
        p.refresh();
        wait(p);
        for (const auto &repo : repos)
            check(repo == *repos.begin() ? !p.totals(repo).full : p.totals(repo).full == 22,
                  "one unavailable project does not hide another card's complete count");
        calls = 0;
        mode = 0;
        p.refresh();
        wait(p);
        check(!p.failed() && !invalidUrl && calls == int(repos.size() * 2), "pinned paginated popularity feeds");
        for (const auto &repo : repos)
        {
            const auto n = p.totals(repo);
            check(n.full == 12 && n.patch == 5, "all releases counted once, drafts and duplicates excluded");
        }
        check(!p.totals("unknown/repo").full, "unknown repository has no count");
        for (const auto &title : core::library::titles)
            if (!title.published)
                check(!p.totals(title.repo).full, "private projects have no download counts");
        mode = 1;
        p.refresh();
        wait(p);
        check(p.failed() && p.cached(), "failed refresh retains the last complete snapshot");
        for (const auto &repo : repos)
            check(p.totals(repo).full == 12 && p.totals(repo).patch == 5, "failed refresh preserves totals");
        mode = 2;
        p.refresh();
        wait(p);
        check(p.failed(), "missing asset identity rejects the snapshot");
        mode = 3;
        p.refresh();
        wait(p);
        check(!p.failed() && p.cached(), "partial refresh keeps older rows and updates other repositories");
        for (const auto &repo : repos)
        {
            const bool missing = repo == *repos.begin();
            check(p.unavailable(repo) == missing, "per-repository availability");
            check(p.totals(repo).full == (missing ? 12 : 22) && p.totals(repo).patch == 5,
                  "partial refresh preserves only unavailable repository totals");
        }
    }
    const int before = calls;
    {
        lib::Popularity offline;
        check(offline.cached() && calls == before, "offline popularity snapshot loaded without network");
        for (const auto &repo : repos)
            check(offline.totals(repo).full == (repo == *repos.begin() ? 12 : 22) && offline.totals(repo).patch == 5,
                  "offline totals preserved");
    }
    const int64_t midnight = 2 * 86400;
    mode = 1;
    {
        lib::Popularity automatic;
        automatic.refreshDaily(midnight);
        automatic.refreshDaily(midnight + 1);
        wait(automatic);
        check(automatic.failed() && calls == before + int(repos.size()), "one automatic scan, even if called again in flight");
    }
    const int afterAttempt = calls;
    mode = 0;
    {
        lib::Popularity reopened;
        reopened.refreshDaily(midnight - 1);
        reopened.refreshDaily(midnight + 86399);
        check(!reopened.busy() && calls == afterAttempt, "same UTC day and clock rollback respect the persisted attempt");
        reopened.refreshDaily(midnight + 86400);
        wait(reopened);
        check(!reopened.failed() && reopened.totals(*repos.begin()).full == 12 && calls == afterAttempt + int(repos.size() * 2),
              "the next UTC day permits another automatic scan");
    }
    sa_https::setTransport({});
}

void checkLauncherChannel()
{
    constexpr int64_t now = 1700000000;
    const std::string repo = "example/launcher-channel", other = "example/other-launcher";
    std::atomic<int> primaryRequests{0}, otherRequests{0};
    std::atomic<bool> unexpectedUrl{false}, unsafeTag{false};
    sa_https::setTransport([&](const sa_https::Request &request, const std::atomic<bool> *) {
        std::string stableTag;
        if (request.url == update::kTransitionFeed)
            return sa_https::Response{200, R"([{"tag_name":"v99.0.0"},{"tag_name":"stories-v10.0.0"},
                {"tag_name":"bully-v9.0.0"},{"tag_name":"sa-v8.0.0"},{"tag_name":"disctailor-v2.0.0"},
                {"tag_name":"disctailor-v3.0.0","prerelease":true}])"};
        if (request.url == update::url(repo))
        {
            ++primaryRequests;
            stableTag = unsafeTag ? "v9.0.0+build/../../other" : "v2.0.0";
        }
        else if (request.url == update::url(other))
        {
            ++otherRequests;
            stableTag = "v5.0.0";
        }
        else
        {
            unexpectedUrl = true;
            return sa_https::Response{400, {}};
        }

        auto release = [&](const std::string &tag, bool draft, bool prerelease) {
            return "{\"tag_name\":\"" + tag + "\",\"html_url\":\"https://example.invalid/payload" +
                   "\",\"draft\":" + (draft ? "true" : "false") + ",\"prerelease\":" + (prerelease ? "true" : "false") + "}";
        };
        return sa_https::Response{200, "[" + release("v7.0.0", true, false) + "," +
                                           release("v6.0.0-rc.1", false, true) + "," +
                                           release(stableTag, false, false) + "]"};
    });
    auto wait = [&](lib::LauncherChannel &channel, int64_t time) {
        for (int i = 0; i < 500 && channel.checking(); ++i)
        {
            channel.poll(time);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        check(!channel.checking(), "launcher channel request completed");
    };

    auto unavailable = [&](const std::string &id, const std::string &version) {
        lib::LauncherChannel channel(id, version);
        check(!channel.enabled(), "invalid or game repository launcher feed disabled");
        channel.check(true, false, now);
        channel.check(false, true, now);
        wait(channel, now);
        check(channel.availableTag().empty(), "disabled feed offers no launcher release");
    };
    unavailable("", "1.0.0");
    unavailable(repo, "");
    unavailable(repo, "invalid");
    for (const auto &title : core::library::titles)
        unavailable(title.repo, "1.0.0");
    check(primaryRequests == 0 && otherRequests == 0 && !unexpectedUrl, "disabled feeds make no request");

    {
        lib::LauncherChannel channel(repo, "1.0.0");
        check(channel.enabled() && channel.availableTag().empty(), "valid unopened launcher channel");
        channel.check(false, false, now);
        check(!channel.checking() && primaryRequests == 0, "automatic check respects the preference");
        channel.check(false, true, now);
        wait(channel, now);
        check(primaryRequests == 1 && channel.availableTag() == "v2.0.0", "manual check uses pinned feed and offers stable releases only");
    }
    {
        lib::LauncherChannel current(repo, "2.0.1");
        check(current.enabled() && current.availableReleaseUrl().empty(), "newer installed launcher silences cached offer");
        lib::LauncherChannel reopened(repo, "1.0.0");
        check(reopened.availableTag() == "v2.0.0" && primaryRequests == 1, "cached newer launcher tag appears offline");
        check(reopened.availableReleaseUrl() == "https://github.com/" + repo + "/releases/tag/v2.0.0",
              "cached offer links to the pinned repository, ignoring the release page URL from metadata");
        reopened.check(true, false, now + 1);
        wait(reopened, now + 1);
        check(primaryRequests == 1 && reopened.availableTag() == "v2.0.0", "automatic cooldown survives reopening");
        reopened.check(true, false, now + update::kIntervalSeconds + 1);
        wait(reopened, now + update::kIntervalSeconds + 1);
        check(primaryRequests == 2 && reopened.availableTag() == "v2.0.0", "automatic check resumes after cooldown");
    }
    {
        lib::LauncherChannel distinct(other, "1.0.0");
        check(distinct.availableTag().empty() && otherRequests == 0, "new launcher repository does not inherit cached offer");
        distinct.check(true, false, now + 2 * update::kIntervalSeconds);
        wait(distinct, now + 2 * update::kIntervalSeconds);
        check(otherRequests == 1 && distinct.availableTag() == "v5.0.0", "different repository uses its own feed");
        lib::LauncherChannel reopened(repo, "1.0.0");
        check(reopened.availableTag() == "v2.0.0", "different repository does not replace original cached offer");
        lib::LauncherChannel updated(repo, "2.0.0");
        updated.check(false, true, now + 3 * update::kIntervalSeconds);
        wait(updated, now + 3 * update::kIntervalSeconds);
        lib::LauncherChannel older(repo, "1.0.0");
        check(updated.availableTag().empty() && older.availableTag() == "v2.0.0",
              "current project does not silence launcher update on older project");
        unsafeTag = true;
        older.check(false, true, now + 4 * update::kIntervalSeconds);
        wait(older, now + 4 * update::kIntervalSeconds);
        check(older.availableReleaseUrl() == "https://github.com/" + repo + "/releases/tag/v2.0.0",
              "unsafe tag cannot change or clear the cached release link");
        check(!unexpectedUrl, "launcher channel never asks for any other endpoint");
    }
    {
        const std::string central = core::library::launcherRepository;
        lib::LauncherChannel channel(central, "1.0.0");
        channel.check(false, true, now);
        wait(channel, now);
        check(channel.availableTag() == "disctailor-v2.0.0", "renamed channel ignores SA history and sibling tags");
        lib::Feeds game;
        game.check(update::kOriginalProject);
        for (int i = 0; i < 500 && game.checking(update::kOriginalProject); ++i)
        {
            game.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto *result = game.result(update::kOriginalProject);
        check(result && result->release.tag == "v99.0.0" && !unexpectedUrl,
              "the same pinned feed keeps standalone game tags separate from the launcher");
        lib::LauncherChannel cached(central, "1.0.0");
        check(cached.availableReleaseUrl() == "https://github.com/" + central + "/releases/tag/disctailor-v2.0.0",
              "cached launcher offer keeps the exact namespaced tag");
        const auto legacy = update::evaluate(200, R"([{"tag_name":"disctailor-v2.0.0"},{"tag_name":"bully-v4.0.0"},
            {"tag_name":"sa-v1.0.0"},{"tag_name":"stories-v2.0.0"},{"tag_name":"v0.1.2"}])", update::parseVersion("0.1.2"), true);
        check(legacy.outcome == update::Outcome::UpToDate && legacy.release.tag == "v0.1.2", "legacy tags remain isolated");
    }
    sa_https::setTransport({});
}

void checkInterestReports()
{
    std::mutex mutex;
    std::vector<sa_https::Request> requests;
    sa_https::setTransport([&](const sa_https::Request &request, const std::atomic<bool> *) {
        std::lock_guard<std::mutex> lock(mutex);
        requests.push_back(request);
        return sa_https::Response{200, "{}"};
    });
    constexpr std::time_t december = 1796083200; // 2026-12-01 00:00 UTC
    constexpr std::time_t january = 1798761600; // 2027-01-01 00:00 UTC
    const std::string endpoint = "https://example.com/v1/usage";
    {
        lib::InterestReports reports(endpoint);
        reports.record(false, "sa", december);
        reports.record(true, "unknown", december);
        reports.record(true, "bully", december);
    }
    {
        lib::InterestReports reports("");
        reports.record(true, "sa", december);
    }
    check(requests.empty(), "interest reports omit opted-out, unknown, unsupported and unconfigured titles");
    for (const std::string title : {"sa", "lcs", "vcs"})
    {
        // Destruction waits for the request. Reopening exercises persistent monthly deduplication.
        {
            lib::InterestReports reports(endpoint);
            reports.record(true, title, december);
            reports.record(true, title, december + 86400);
        }
        {
            lib::InterestReports reports(endpoint);
            reports.record(true, title, december + 2 * 86400);
        }
    }
    check(requests.size() == 3, "one report per supported title and UTC month across restarts");
    if (requests.size() == 3)
    {
        const std::vector<std::string> titles{"sa", "lcs", "vcs"};
        for (size_t i = 0; i < requests.size(); ++i)
        {
            const auto &request = requests[i];
            check(request.url == endpoint && request.method == "POST" && request.maxRedirects == 0 &&
                      request.formBody == "event=card-opened&month=2026-12&title=" + titles[i],
                  "interest report sends only the expected monthly form");
        }
    }
    {
        lib::InterestReports reports(endpoint);
        reports.record(true, "sa", january);
    }
    check(requests.size() == 4 && requests.back().formBody == "event=card-opened&month=2027-01&title=sa",
          "a new UTC month allows another report");
    sa_https::setTransport({});
}

void checkDefaultCatalog()
{
    sa_https::setTransport([](const sa_https::Request &, const std::atomic<bool> *) {
        return sa_https::Response{200, R"({"schema":1,"projects":{"test":{"repository":"example/test"}},"titles":[{"id":"future","project":"test","name":"Future","group":"Example","state":"coming-soon","platforms":["macos"],"color":123,"art":1}]})"};
    });
    {
        lib::Catalog catalog;
        catalog.refresh("https://example.com/custom-reset.json");
        waitCatalog(catalog);
        check(catalog.source() == "https://example.com/custom-reset.json" && catalog.discoveries().size() == 1,
              "custom catalogue saved before reset");
        catalog.useDefault();
        check(catalog.source() != "https://example.com/custom-reset.json" && catalog.discoveries().empty(),
              "reset restores built-in catalogue");
    }
    {
        lib::Catalog reopened;
        check(reopened.source() != "https://example.com/custom-reset.json" && reopened.discoveries().empty(),
              "default catalogue survives reopening offline");
    }
    sa_https::setTransport({});
}

void checkBuiltinAvailability()
{
    constexpr int64_t published = 1800000000;
    constexpr int64_t twoWeeks = 14 * 24 * 60 * 60;
    const auto &bully = core::library::titles[1];
    auto enabled = bully;
    enabled.published = true; // Synthetic future build after owner approval.
    const auto &sa = core::library::titles[0];
    const std::string official = "https://catalogue.invalid/v1/catalogue";
    const std::string custom = "https://catalogue.invalid/custom.json";
    const std::string body = R"({"schema":1,"projects":{"bully":{"repository":")" + std::string(bully.repo) +
        R"("},"sa":{"repository":")" + sa.repo + R"("}},"titles":[)"
        R"({"id":"bully","project":"bully","name":"Bully","group":"Bully","color":123,"art":1,"state":"available","published_at":1800000000},)"
        R"({"id":"sa","project":"sa","name":"San Andreas","group":"Grand Theft Auto","color":123,"art":0,"state":"coming-soon"}]})";
    std::string response = body;
    std::atomic<bool> exactRequest{false};
    sa_https::setTransport([&](const sa_https::Request &request, const std::atomic<bool> *) {
        if (request.url == official)
            exactRequest = request.maxRedirects == 0 &&
                           request.allowHosts == std::vector<std::string>{"catalogue.invalid"};
        return sa_https::Response{200, response};
    });
    {
        // A cached custom result fetched before the endpoint was pinned cannot become official.
        lib::Catalog customOnly;
        customOnly.refresh(official);
        waitCatalog(customOnly);
        check(customOnly.builtinAvailability(bully, published).comingSoon, "unconfigured feed cannot publish Bully");
    }
    {
        lib::Catalog catalogue(official);
        check(catalogue.builtinAvailability(bully, published).comingSoon, "pre-pin cache has no availability authority");
        catalogue.refresh(official);
        waitCatalog(catalogue);
        check(exactRequest && !bully.published && catalogue.builtinAvailability(bully, published).comingSoon &&
                  !catalogue.builtinAvailability(bully, published).isNew,
              "a pinned announcement cannot publish a private title");
        lib::Feeds feeds;
        feeds.check(bully.repo);
        std::string blocked;
        check(!feeds.checking(bully.repo) && !feeds.result(bully.repo) && lib::registered(bully).empty() &&
                  !lib::registerLauncher(bully, {}, blocked) && blocked == "Coming soon" &&
                  !lib::openLauncher(bully, {}, false, blocked) && blocked == "Coming soon",
              "no release query, registration or handoff for an unpublished title");
        check(!catalogue.builtinAvailability(enabled, published).comingSoon &&
                  catalogue.builtinAvailability(enabled, published).isNew,
              "public title can be marked new after explicit enablement");
        check(catalogue.builtinAvailability(sa, published).comingSoon &&
                  !catalogue.builtinAvailability(sa, published).isNew,
              "pinned catalogue can mark a built-in title coming soon");
        check(!catalogue.builtinAvailability(enabled, published - 1).comingSoon &&
                  !catalogue.builtinAvailability(enabled, published - 1).isNew,
              "a future timestamp cannot show a New badge early");
        check(catalogue.builtinAvailability(enabled, published + twoWeeks - 1).isNew &&
                  !catalogue.builtinAvailability(enabled, published + twoWeeks).isNew &&
                  !catalogue.builtinAvailability(enabled, published + twoWeeks).comingSoon,
              "new expires after exactly 14 UTC days");
        response.replace(response.find("1800000000"), 10, "1.25");
        catalogue.refresh(official);
        waitCatalog(catalogue);
        check(catalogue.message() == "Invalid catalogue availability." &&
                  catalogue.builtinAvailability(enabled, published).isNew,
              "malformed publication time retains last valid availability");
        response = body;
        response.replace(response.find(bully.repo), std::string(bully.repo).size(), "example/wrong");
        catalogue.refresh(official);
        waitCatalog(catalogue);
        check(catalogue.message() == "A catalogue cannot replace a built-in title's repository." &&
                  catalogue.builtinAvailability(enabled, published).isNew,
              "repository mismatch cannot replace the pinned release identity");
    }
    {
        lib::Catalog catalogue(official);
        check(catalogue.builtinAvailability(bully, published).comingSoon &&
                  !catalogue.builtinAvailability(bully, published).isNew,
              "a cached bulletin cannot make a private title public offline");
        check(catalogue.builtinAvailability(enabled, published).isNew, "official availability survives reopen offline");
        response = body;
        catalogue.refresh(custom);
        waitCatalog(catalogue);
        check(catalogue.source() == custom && catalogue.builtinAvailability(bully, published).comingSoon &&
                  !catalogue.builtinAvailability(sa, published).comingSoon,
              "custom catalogue on the same host cannot override compiled built-ins");
        response = body;
        const std::string id = R"("id":"bully")";
        response.replace(response.find(id), id.size(), R"("id":"early")");
        catalogue.refresh(custom);
        waitCatalog(catalogue);
        check(catalogue.discoveries().empty() && catalogue.message() == "Catalogue updated.",
              "an alias cannot offer releases of a private project");
    }
    sa_https::setTransport({});
}

int main()
{
    using lib::Feedback;
    check(lib::feedbackPage("sa", Feedback::Report, "") ==
              "https://github.com/batinium/gta-sa-ps2-recompiled/issues/new",
          "fall back to the selected public project for reports");
    for (Feedback purpose : {Feedback::Report, Feedback::GameRequest})
    {
        check(lib::feedbackPage("sa", purpose, update::kOriginalProject) ==
                  "https://github.com/batinium/gta-sa-ps2-recompiled/issues/new", "standalone editor before the rename");
        check(lib::feedbackPage("sa", purpose, core::library::launcherRepository) ==
                  "https://github.com/batinium/DiscTailor/issues/new", "shared editor after the rename");
    }
    check(lib::feedbackPage("vcs", Feedback::GameRequest, "") ==
              "https://github.com/batinium/gta-stories-recompiled/discussions",
          "both Stories titles use the public Stories discussion fallback");
    check(lib::feedbackPage("bully", Feedback::Report, "").empty() &&
          lib::feedbackPage("bully", Feedback::GameRequest, "").empty() &&
          lib::feedbackPage("unknown", Feedback::Report, "").empty(), "unpublished and unknown titles have no fallback");
    check(lib::feedbackPage("bully", Feedback::GameRequest, "example/shared") == "https://github.com/example/shared/issues/new" &&
          lib::feedbackPage("sa", Feedback::Report, "example/shared") == "https://github.com/example/shared/issues/new",
          "prefer the shared issue editor for both manual actions");
    check(lib::feedbackPage("bully", Feedback::Report, "BATINIUM/Bully-PS2-Recompiled").empty() &&
          lib::feedbackPage("bully", Feedback::Report, "example/repo?body=private").empty(),
          "reject unpublished repository aliases and unsafe pins");
    check(lib::feedbackBuildContext("vcs", "v1.2.3-rc.5+localrevision", "2.0.0").find(
              "Game: Vice City Stories | Build: 1.2.3 | DiscTailor: 2.0.0") == 0,
          "local draft includes the selected game and release numbers only");
    check(lib::feedbackBuildContext("lcs", "/tmp/launcher-fixture/build", "deadbeef") == "Game: Liberty City Stories",
          "malformed release strings cannot put paths or private revisions into a draft");
    const std::string hash(64, 'a'), baseHash(64, 'b'), pinHash(64, 'c');
    const std::string repo = "example/test";
    const std::string fullUrl = "https://github.com/example/test/releases/download/v2/full.zip";
    const std::string manifest = "{\"schema\":1,\"repository\":\"example/test\",\"distribution\":\"redistributable\","
        "\"version\":\"2.0.0\",\"min_launcher_api\":1,\"min_runtime_api\":2,\"assets\":["
        "{\"platform\":\"macos\",\"arch\":\"arm64\",\"abi\":\"abi1\",\"kind\":\"full\",\"url\":\"" + fullUrl +
        "\",\"sha256\":\"" + hash + "\",\"origin\":\"project-runtime\",\"size\":1000,\"components\":["
        "{\"id\":\"runtime\",\"compatibility\":\"abi1\",\"sha256\":\"" + pinHash + "\",\"origin\":\"project-runtime\"}]},"
        "{\"platform\":\"macos\",\"arch\":\"arm64\",\"abi\":\"abi1\",\"kind\":\"delta\","
        "\"url\":\"https://github.com/example/test/releases/download/v2/update.patch\",\"sha256\":\"" + pinHash +
        "\",\"origin\":\"project-runtime\",\"size\":100,\"base_version\":\"1.0.0\",\"base_sha256\":\"" + baseHash +
        "\",\"target_sha256\":\"" + hash + "\",\"codec\":\"zstd-patch-from\"}]}";
    lib::PackageInfo package;
    std::string error;
    check(lib::packageManifest(manifest, repo, package, error), "parse valid package");
    check(!lib::packageManifest(manifest, "other/repo", package, error), "reject wrong repository");
    auto wrongOrigin = manifest;
    wrongOrigin.replace(wrongOrigin.find("project-runtime"), 15, "game-codepack");
    lib::PackageInfo rejected;
    check(!lib::packageManifest(wrongOrigin, repo, rejected, error), "reject local game code");
    auto wrongTarget = manifest;
    wrongTarget.replace(wrongTarget.rfind(hash), hash.size(), baseHash);
    check(!lib::packageManifest(wrongTarget, repo, rejected, error), "reject delta without matching full");
    lib::Target target{"macos", "arm64", "abi1", 1, 2};
    lib::LocalBase base{"1.0.0", baseHash, true};
    lib::LocalComponent component{{"runtime", "abi1", pinHash, "project-runtime"}, target, true};
    auto plan = lib::planUpdate(package, true, target, base, {component}, true);
    check(plan.allowed && plan.full && plan.delta && plan.delta->bytes == 100, "verified delta and full fallback");
    check(!lib::planUpdate(package, false, target, base, {component}, true).allowed, "reject unsigned manifest");
    check(!lib::planUpdate(package, true, target, base, {component}, false).delta, "missing codec uses full");
    auto wrong = target;
    wrong.abi = "abi2";
    check(!lib::planUpdate(package, true, wrong, base, {component}, true).allowed, "reject incompatible target");
    check(!lib::planUpdate(package, true, target, base, {}, true).allowed, "reject missing pin");
    component.verified = false;
    check(!lib::planUpdate(package, true, target, base, {component}, true).allowed, "reject unverified pin");
    component.verified = true;
    component.pin.compatibility = "abi2";
    check(!lib::planUpdate(package, true, target, base, {component}, true).allowed, "reject incompatible pin");
    component.pin.compatibility = "abi1";
    base.verified = false;
    plan = lib::planUpdate(package, true, target, base, {component}, true);
    check(plan.allowed && plan.full && !plan.delta, "unverified base uses full");
    base.verified = true;
    base.sha256 = pinHash;
    check(!lib::planUpdate(package, true, target, base, {component}, true).delta, "wrong base uses full");
    auto old = target;
    old.runtimeApi = 1;
    check(!lib::planUpdate(package, true, old, base, {component}, true).allowed, "reject old API");
    lib::LocalCodepackIdentity identity{"sa", hash, hash, "generator", "abi1", hash, "macos", "arm64", "clang", hash};
    lib::LocalCodepack local{lib::codepackKey(identity), pinHash, true};
    check(local.key.size() == 64 && lib::canReuseCodepack(identity, local), "verified local codepack");
    identity.title = "lcs";
    check(!lib::canReuseCodepack(identity, local), "wrong title cannot reuse");
    identity.title = "sa";
    identity.discSha256 = baseHash;
    check(!lib::canReuseCodepack(identity, local), "stale disc cannot reuse");
    identity.discSha256.clear();
    check(lib::codepackKey(identity).empty(), "unknown provenance cannot reuse");
    identity.discSha256 = hash;
    local.verified = false;
    check(!lib::canReuseCodepack(identity, local), "unverified output cannot reuse");

    std::string body = "{\"schema\":1,\"launcher\":{\"repository\":\"example/launcher\"},"
        "\"projects\":{\"test\":{\"repository\":\"example/test\",\"package_manifest\":"
        "\"https://github.com/example/test/releases/download/v2/manifest.json\"}},"
        "\"titles\":[{\"id\":\"future\",\"project\":\"test\",\"name\":\"Future\",\"group\":\"Example\","
        "\"state\":\"coming-soon\",\"platforms\":[\"macos\"],\"color\":123,\"art\":1}]}";
    std::string response = body;
    sa_https::setTransport([&](const sa_https::Request &request, const std::atomic<bool> *) {
        if (request.url.find("manifest.json") != std::string::npos)
            return sa_https::Response{200, manifest};
        if (request.url.find("api.github.com") != std::string::npos)
            return sa_https::Response{200, R"([{"tag_name":"v2.0.0","draft":false,"prerelease":false,"assets":[{"name":"full.zip","download_count":12},{"name":"a.patch.zst","download_count":3},{"name":"notes.txt","download_count":90}]}])"};
        return sa_https::Response{200, response};
    });
    {
        lib::Catalog catalog;
        catalog.refresh("https://example.com/catalog.json");
        waitCatalog(catalog);
        check(catalog.discoveries().size() == 1 && catalog.discoveries()[0].state == "coming-soon" &&
              catalog.discoveries()[0].platforms.size() == 1, "catalogue availability");
        check(catalog.hasManifest(repo), "advertised manifest");
        catalog.inspectManifest(repo);
        waitCatalog(catalog);
        check(catalog.manifest(repo) != nullptr, "inspect manifest");
        response = "{invalid";
        catalog.refresh("https://example.com/bad.json");
        waitCatalog(catalog);
        check(catalog.discoveries().size() == 1 && catalog.source() == "https://example.com/catalog.json",
              "invalid refresh retains prior catalogue");
        response = "{\"schema\":1,\"projects\":{\"test\":{\"repository\":\"example/test\"}},"
            "\"titles\":[{\"id\":\"" + std::string(core::library::titles[0].id) +
            "\",\"project\":\"test\",\"name\":\"Replacement\",\"group\":\"Example\",\"color\":123,\"art\":1}]}";
        catalog.refresh("https://example.com/replace.json");
        waitCatalog(catalog);
        check(catalog.source() == "https://example.com/catalog.json", "reject replacement of built-in title");
        response = body;
        response.replace(response.find("coming-soon"), 11, "unknown");
        catalog.refresh("https://example.com/state.json");
        waitCatalog(catalog);
        check(catalog.discoveries()[0].state == "coming-soon", "reject unknown availability");
    }
    {
        lib::Catalog cached;
        check(cached.discoveries().size() == 1 && cached.launcherRepo() == "example/launcher", "offline cache");
        lib::Feeds feeds;
        feeds.check(repo);
        for (int i = 0; i < 500 && feeds.checking(repo); ++i)
        {
            feeds.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto counts = feeds.downloads(repo);
        check(counts.full == 12 && counts.patch == 3, "separate full and patch downloads");
    }
    sa_https::setTransport({});
    checkPopularity();
    checkLauncherChannel();
    checkDefaultCatalog();
    checkBuiltinAvailability();
    checkInterestReports();
    std::cout << "library metadata checks: " << failures << " failures\n";
    return failures ? 1 : 0;
}
