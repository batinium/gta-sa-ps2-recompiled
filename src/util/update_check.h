// The update checker's logic, once for every launcher (docs/LAUNCHER.md, "Update check"): semantic versions, what
// GitHub's releases answer means, when to ask next, and the banner text. No network, no clock, no files of its own
// except the small state file: the caller does the one plain GET (url()) and hands status + body to evaluate(), so the
// desktop test (tests/update) runs on canned JSON.
//
// Privacy: the request is a bare GET of a public URL (no account, no id, no installed version in it; the
// User-Agent is the generic "GTASARecompiled-update-check"). The check itself installs nothing: the banner offers the
// release page and, on a desktop, the "Update" button that runs update_apply.h (only after the player presses it).
//
// Header + update_check.cpp: standard C++ and touch::json (src/platform/touch/touch_json.h) only.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace update
{
    // THE one place that names the project's releases. The owner and repository of the public project; the
    // environment variable SA_UPDATE_REPO ("owner/repo") replaces them for a fork or a test.
    inline constexpr const char *kRepoOwner = "batinium";
    inline constexpr const char *kRepoName = "gta-sa-ps2-recompiled";
    inline constexpr const char *kUserAgent = "GTASARecompiled-update-check";
    inline constexpr int kTimeoutSeconds = 4;           // the caller's connect + read limit
    inline constexpr int64_t kIntervalSeconds = 24 * 3600; // at most one check per day
    inline constexpr int64_t kRetrySeconds = 6 * 3600;     // after a network failure
    inline constexpr const char *kPageHost = "https://github.com/"; // a release page must start with this to be offered

    struct Version
    {
        bool ok = false;
        int64_t major = 0, minor = 0, patch = 0;
        std::string pre;   // "rc.1" (empty: a release)
        std::string text;  // as given, without a leading v
    };
    // "v1.2.3", "1.2", "1.2.3-rc.1+build5": false in `ok` for anything else
    Version parseVersion(const std::string &text);
    // -1 / 0 / +1 by semantic versioning (a pre-release is older than its release; build metadata is ignored)
    int compareVersions(const Version &a, const Version &b);
    // the first line of a VERSION file ("0.1.0")
    Version installedVersion(const std::string &versionFileText);

    // which newest thing is offered: published releases (default), or the newest commit of the main branch (opt-in, for testers)
    enum class Channel
    {
        Releases,
        Main,
    };
    Channel channelFromText(const std::string &text); // "main" -> Main, anything else -> Releases
    const char *channelText(Channel c);               // "releases" / "main"

    struct Asset
    {
        std::string name, url; // url: browser_download_url
        int64_t size = 0;
    };

    inline constexpr size_t kFullNotesChars = 6000;

    struct Release
    {
        std::string tag, name, pageUrl, notes; // notes: the first lines, plain text
        std::string fullNotes;                 // the whole body as plain text, capped (kFullNotesChars): "What's new"
        std::string rawNotes;                  // the body as written (markdown), for the hash line (update_apply.h)
        std::string commit;                    // Main channel: the commit's full sha; else empty
        std::vector<Asset> assets;
        Version version;
        bool prerelease = false;
        bool fromMain = false;                 // Main channel: tag is "main@<short sha>", no version
    };

    enum class Outcome
    {
        UpToDate,    // the newest usable release is not newer than the installed build
        Available,   // `release` is newer
        NoReleases,  // 404, or an empty list: nothing published yet
        RateLimited, // 403 / 429 from the API
        NetworkError,// status 0 (no network, timeout) or a 5xx
        Malformed,   // an answer that is not the release JSON
    };

    struct Result
    {
        Outcome outcome = Outcome::NetworkError;
        Release release;     // Available / UpToDate: the newest usable one
        std::string message; // one line for a log; never shown as an error to the player
    };

    // The URL to GET: .../releases/latest (GitHub leaves out drafts and pre-releases) or, with pre-releases opted
    // in, .../releases?per_page=10. `repo` "owner/repo" or empty for the constant / SA_UPDATE_REPO.
    std::string url(bool includePrerelease, const std::string &repo = "");
    // The origin every request goes to: "https://api.github.com", or, for tests only, the loopback address in SA_UPDATE_API
    // ("http://127.0.0.1:PORT" / "http://localhost:PORT"; anything else in it is ignored). A fixed test server then plays GitHub.
    std::string apiOrigin();
    bool testApiActive(); // apiOrigin() is the loopback override
    // "owner/repo" the checker and the updater talk to: the argument, else SA_UPDATE_REPO, else the constants; an unsafe
    // text falls back to the constants. THE pin: update_apply.h builds every download URL from this.
    std::string repoSlug(const std::string &repo = "");
    // Main channel: GET this with "Accept: application/vnd.github.sha": the answer is the newest commit's sha as plain text
    std::string mainShaUrl(const std::string &repo = "");
    // `status`: the HTTP status, 0 when the request failed. `body`: the response text.
    Result evaluate(int status, const std::string &body, const Version &installed, bool includePrerelease);
    // Main channel: `body` is that sha text. `installedCommit`: the installed tree's commit (full or short; empty = unknown,
    // then an update is offered). Available when it differs; the release is {tag "main@<short>", commit, the commit's page}.
    Result evaluateMain(int status, const std::string &body, const std::string &installedCommit);
    // the first `maxLines` lines of a release's markdown body as plain text (headings, bullets, links, emphasis
    // flattened; at most `maxChars` characters in all)
    std::string plainNotes(const std::string &markdown, int maxLines = 6, size_t maxChars = 600);
    // the whole body as plain text: every line, `maxChars` in all (cut at a line end, then "...")
    std::string fullNotes(const std::string &markdown, size_t maxChars = kFullNotesChars);
    // breaks `text` into lines of at most `columns` characters at spaces (a longer word is cut); input lines stay lines
    std::vector<std::string> wrapText(const std::string &text, size_t columns);
    // "Update available: v1.2.3" (the release's own tag text)
    std::string bannerTitle(const Release &r);
    // true when `url` is a page this checker may open (https://github.com/...)
    bool pageUrlAllowed(const std::string &url);

    // --- when to ask -------------------------------------------------------------------------------------------
    struct State
    {
        int64_t lastCheck = 0;      // UTC seconds of the last attempt
        int64_t retryAfter = 0;     // the earliest next attempt (0: lastCheck + interval)
        std::string lastTag;        // the newest release seen
        std::string dismissedTag;   // the player closed the banner for this one
        std::string lastChannel;    // the channel lastTag belongs to ("" = releases)
    };
    State loadState(const std::filesystem::path &file);
    bool saveState(const std::filesystem::path &file, const State &s);
    // `enabled`: the "Check for updates" setting. A clock that went backwards (lastCheck in the future) checks again.
    bool shouldCheck(bool enabled, int64_t now, const State &s);
    // The state after an attempt: a network failure retries in kRetrySeconds, everything else in a day.
    State afterCheck(State s, int64_t now, const Result &r);
    // the banner is shown for an Available result the player has not dismissed
    bool shouldShowBanner(const Result &r, const State &s);
}
