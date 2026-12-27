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
#include <string_view>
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
        std::string digest; // GitHub release asset digest, when the API reports one
    };

    inline constexpr size_t kFullNotesChars = 6000;

    struct Release
    {
        std::string tag, name, pageUrl, notes; // notes: the first lines, plain text
        std::string fullNotes;                 // the whole body as plain text, capped (kFullNotesChars): "What's new"
        std::string headline;                  // the banner's one sentence: the "New in X.Y.Z:" line of the notes, else their first line
        Version apkVersion;                    // the notes' "APK: X.Y.Z" line: the version of the APK attached (ok = false: no line)
        std::string packAbi;                   // the notes' "Pack interface:" line ("" = none): the interface id a game pack must have
        int packRevision = -1;                 // the notes' "Pack revision:" line (-1 = none): the oldest pack content revision the app works with
        std::string rawNotes;                  // the body as written (markdown), for the hash line (update_apply.h)
        std::string commit;                    // Main channel: the commit's full sha; else empty
        std::vector<Asset> assets;
        Version version;
        bool prerelease = false;
        bool manualMove = false; // A different application. Only open its release page, never apply it over this install.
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

    // The URL to GET: the list of the newest releases, of which evaluate() takes the highest version. Not releases/latest: a
    // release of the Android app alone (GTA Stories' old tags android-v...) can be GitHub's latest and would hide the desktop's.
    // `repo` "owner/repo" or empty for the constant / SA_UPDATE_REPO.
    std::string url(const std::string &repo = "");
    // [sa] The same public repository before and after renaming. Never follow a reused name.
    // Only the pinned API response can switch the support page. Never accept a URL from a notice.
    inline constexpr char kOriginalProject[] = "batinium/gta-sa-ps2-recompiled";
    inline constexpr char kRenamedProject[] = "batinium/DiscTailor";
    inline constexpr char kTransitionFeed[] = "https://api.github.com/repositories/1467410758/releases?per_page=30";
    inline constexpr char kAnnouncements[] = "https://api.github.com/repositories/1467410758/contents/announcements.json";
    inline constexpr char kAnnouncementAccept[] = "application/vnd.github.raw+json";
    struct Announcement
    {
        std::string id, message;
        int64_t expires = 0;
    };
    bool readAnnouncement(const std::string &body, Announcement &out);
    Result transitionResult(int status, const std::string &body, const Version &installed, bool previews, std::string_view platform,
                            bool *repoRenamed = nullptr);
    // The origin every request goes to: "https://api.github.com", or, for tests only, the loopback address in SA_UPDATE_API
    // ("http://127.0.0.1:PORT" / "http://localhost:PORT"; anything else in it is ignored). A fixed test server then plays GitHub.
    std::string apiOrigin();
    bool testApiActive(); // apiOrigin() is the loopback override
    // "owner/repo" the checker and the updater talk to: the argument, else SA_UPDATE_REPO, else the constants; an unsafe
    // text falls back to the constants. THE pin: update_apply.h builds every download URL from this.
    std::string repoSlug(const std::string &repo = "");
    bool validRepoSlug(std::string_view repo);
    // the repository of the launcher that is built for another game ("owner/repo"; core/game.h updateRepo), once at the start
    void setDefaultRepo(const std::string &repo);
    // Main channel: GET this with "Accept: application/vnd.github.sha": the answer is the newest commit's sha as plain text
    std::string mainShaUrl(const std::string &repo = "");
    // `status`: the HTTP status, 0 when the request failed. `body`: the response text.
    Result evaluate(int status, const std::string &body, const Version &installed, bool includePrerelease, std::string_view tagPrefix = "");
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

    // --- what the release notes carry for the apps (docs/RELEASING.md, "Release notes") ---------------------------------
    // The value of a machine-readable line "Key: value" (bullets, bold and back quotes around it are ignored, the key's case
    // does not matter); the first word of the value, "" when there is no such line.
    std::string noteValue(const std::string &markdown, const std::string &key);
    // The banner's sentence: the text after "New in X.Y.Z:" on the first line that has it, else the first line of the notes
    // (as plain text, at most 240 characters).
    std::string headlineFromNotes(const std::string &markdown);
    // A phone's rule (an APK is only worth offering when the release really carries a newer one): the notes' APK line names a
    // version newer than `installed`. No line, or an older or equal version: false (0.1.1 shipped the 0.1.0 APK).
    bool apkIsNewer(const Release &r, const Version &installed);
    // What the new release means for a game pack the player already made (a phone: hours of work)
    enum class PackAdvice
    {
        Unknown, // say nothing: no pack, or the notes do not say enough
        Keep,    // the pack still fits the new app
        Remake,  // the pack's interface id is not the new app's: it must be made again
    };
    // `packAbi` / `packRevision`: the installed pack's pack.json (launcher/model/pack_status.h; abi "" = no pack; revision 0 =
    // the pack names none). Remake when the release names another interface id, or a content revision above the pack's (the
    // release says the app can no longer run an older pack). Else Keep: the commit and the pack's other content never decide
    // (the app calls a pack with other content "works; a newer pack is available", not old), but only when the notes carry
    // the interface id; without that line nothing is said.
    PackAdvice packAdvice(const Release &r, const std::string &packAbi, int packRevision);

    // "What's new in this version": the NEWS file ships with the build ("X.Y.Z: one sentence" on its first line). The sentence
    // when X.Y.Z is `installed`, else "" (a stale file says nothing).
    std::string newsSentence(const std::string &fileText, const Version &installed);
    // true when `url` is a page this checker may open (https://github.com/...)
    bool pageUrlAllowed(const std::string &url);

    // --- when to ask -------------------------------------------------------------------------------------------
    struct State
    {
        int64_t lastCheck = 0;      // UTC seconds of the last attempt
        int64_t retryAfter = 0;     // the earliest next attempt (0: lastCheck + interval)
        std::string lastTag;        // the newest release seen
        std::string lastChannel;    // the channel lastTag belongs to ("" = releases)
        Release known;              // the last newer release seen (tag "" = none): the banner's text with no connection
        std::string lastRun;        // the version that ran last ("" = never recorded): "New in" shows once after a change
        bool repoRenamed = false;   // [sa] Last verified name of the same repository. No URL is persisted here.
        // (an old file's "dismissed_tag" is read as nothing and not written: the banner has no "Not now")
    };
    State loadState(const std::filesystem::path &file, std::string_view tagPrefix = "", bool transition = false);
    bool saveState(const std::filesystem::path &file, const State &s);
    // `enabled`: the "Check for updates" setting. A clock that went backwards (lastCheck in the future) checks again.
    bool shouldCheck(bool enabled, int64_t now, const State &s);
    // The state after an attempt: a network failure retries in kRetrySeconds, everything else in a day.
    State afterCheck(State s, int64_t now, const Result &r);

    // What Home's banner shows. It stays until the player has updated (there is no "Not now"): the newest release of the last
    // answer, or, when that answer is not one (no connection, a rate limit, a malformed answer, nothing asked yet), the last newer
    // release saved in the state. It goes by itself once `installed` is that version or newer. `apkOnly` (a phone): only a
    // release whose notes carry a newer APK (apkIsNewer). The release page must be one this checker may open.
    struct Banner
    {
        bool show = false;
        bool offline = false; // from the saved state, not from an answer
        Release release;
    };
    Banner bannerFor(const Result &r, const State &s, const Version &installed, bool apkOnly);

    // "New in X.Y.Z": due when the build changed since the last run and this is not a first install (no lastRun and no check
    // ever made = a first install). `installed`: the version text. `usedBefore`: the caller knows this install has been used (a phone
    // app from before the check existed has no saved state, but it has a game pack).
    bool newsDue(const State &s, const std::string &installed, bool usedBefore = false);
    State afterNews(State s, const std::string &installed); // records the run, so the news shows once
}
