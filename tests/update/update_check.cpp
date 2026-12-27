// Desktop check of src/util/update_check (canned JSON, no network).
#include "util/update_check.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)
using namespace update;

static Version V(const char *s) { return parseVersion(s); }

static const char *kLatest = R"({"tag_name":"v0.2.0","name":"Second","html_url":"https://github.com/o/r/releases/tag/v0.2.0",
 "draft":false,"prerelease":false,"body":"## What is new\r\n- **Faster** menus\n- See [the docs](https://x.y/z)\n\n```\ncode\n```\nlast"})";

int main()
{
    // versions
    CHECK(V("v1.2.3").ok && V("1.2").ok && V("1.2.3-rc.1+b5").ok);
    CHECK(!V("").ok && !V("abc").ok && !V("1").ok && !V("1.2.3.4").ok && !V("1.x.3").ok && !V("1.2.3-").ok);
    CHECK(compareVersions(V("0.1.0"), V("0.1.0")) == 0);
    CHECK(compareVersions(V("0.1.9"), V("0.1.10")) < 0); // numeric, not text
    CHECK(compareVersions(V("1.0.0"), V("0.99.99")) > 0);
    CHECK(compareVersions(V("1.0.0-rc.1"), V("1.0.0")) < 0);
    CHECK(compareVersions(V("1.0.0-rc.2"), V("1.0.0-rc.10")) < 0);
    CHECK(compareVersions(V("1.0.0-alpha"), V("1.0.0-beta")) < 0);
    CHECK(compareVersions(V("0.2.0-preview.9"), V("0.2.0-preview.10")) < 0 && compareVersions(V("0.2.0-preview.10"), V("0.2.0")) < 0); // docs/RELEASING.md
    CHECK(compareVersions(V("0.1.9"), V("0.2.0-preview.1")) < 0);
    CHECK(compareVersions(V("1.0.0-1"), V("1.0.0-alpha")) < 0);
    CHECK(compareVersions(V("1.0.0+a"), V("1.0.0+b")) == 0);
    CHECK(compareVersions(V("v1.2"), V("1.2.0")) == 0);
    CHECK(installedVersion("0.1.0\n").ok && installedVersion("0.1.0\r\nx").text == "0.1.0");

    // url: one constant, an override, no injection
    CHECK(url() == "https://api.github.com/repos/batinium/gta-sa-ps2-recompiled/releases?per_page=30");
    CHECK(url("a/b").find("/repos/a/b/releases?per_page=30") != std::string::npos);
    CHECK(url("a/b?x=1").find("batinium") != std::string::npos);
    CHECK(url("../x").find("batinium") != std::string::npos);

    // evaluate
    Result r = evaluate(200, kLatest, V("0.1.0"), false);
    CHECK(r.outcome == Outcome::Available && r.release.tag == "v0.2.0");
    CHECK(r.release.notes == "What is new\n- Faster menus\n- See the docs\nlast");
    CHECK(bannerTitle(r.release) == "Update available: v0.2.0");
    CHECK(evaluate(200, kLatest, V("0.2.0"), false).outcome == Outcome::UpToDate);
    CHECK(evaluate(200, kLatest, V("0.3.0"), false).outcome == Outcome::UpToDate);
    CHECK(evaluate(404, "{\"message\":\"Not Found\"}", V("0.1.0"), false).outcome == Outcome::NoReleases);
    CHECK(evaluate(403, "{\"message\":\"API rate limit exceeded\"}", V("0.1.0"), false).outcome == Outcome::RateLimited);
    CHECK(evaluate(429, "", V("0.1.0"), false).outcome == Outcome::RateLimited);
    CHECK(evaluate(0, "", V("0.1.0"), false).outcome == Outcome::NetworkError);
    CHECK(evaluate(502, "<html>", V("0.1.0"), false).outcome == Outcome::NetworkError);
    CHECK(evaluate(200, "{not json", V("0.1.0"), false).outcome == Outcome::Malformed);
    CHECK(evaluate(200, "", V("0.1.0"), false).outcome == Outcome::Malformed);
    CHECK(evaluate(200, "{\"hello\":1}", V("0.1.0"), false).outcome == Outcome::Malformed);
    CHECK(evaluate(200, "[1,2]", V("0.1.0"), false).outcome != Outcome::Available);
    CHECK(evaluate(200, "{\"tag_name\":\"nightly\",\"html_url\":\"x\"}", V("0.1.0"), false).outcome != Outcome::Available);
    CHECK(evaluate(418, "x", V("0.1.0"), false).outcome == Outcome::Malformed);
    CHECK(evaluate(200, "[]", V("0.1.0"), true).outcome == Outcome::NoReleases);
    CHECK(evaluate(200, kLatest, Version{}, false).outcome == Outcome::UpToDate); // unknown installed: never nags

    // pre-releases and drafts
    const char *list = R"([
      {"tag_name":"v0.4.0-rc.1","prerelease":true,"draft":false,"html_url":"https://github.com/o/r/releases/tag/v0.4.0-rc.1","body":"rc"},
      {"tag_name":"v0.9.0","prerelease":false,"draft":true,"html_url":"https://github.com/o/r/releases/tag/v0.9.0"},
      {"tag_name":"v0.3.0","prerelease":false,"draft":false,"html_url":"https://github.com/o/r/releases/tag/v0.3.0","body":"three"}])";
    Result a = evaluate(200, list, V("0.1.0"), false);
    CHECK(a.outcome == Outcome::Available && a.release.tag == "v0.3.0"); // rc ignored, draft ignored
    Result b = evaluate(200, list, V("0.1.0"), true);
    CHECK(b.outcome == Outcome::Available && b.release.tag == "v0.4.0-rc.1" && b.release.prerelease);
    CHECK(evaluate(200, list, V("0.4.0"), true).outcome == Outcome::UpToDate); // rc.1 is older than 0.4.0
    // GTA Stories' list: a release of the Android app alone is GitHub's latest; the desktop's is still found, and never the app's
    const char *phoneFirst = R"([
      {"tag_name":"android-v0.4.0-1","prerelease":false,"draft":false,"html_url":"https://github.com/o/r/releases/tag/android-v0.4.0-1"},
      {"tag_name":"v0.3.3","prerelease":false,"draft":false,"html_url":"https://github.com/o/r/releases/tag/v0.3.3"},
      {"tag_name":"v0.3.4","prerelease":false,"draft":false,"html_url":"https://github.com/o/r/releases/tag/v0.3.4"}])";
    Result p = evaluate(200, phoneFirst, V("0.3.3"), false);
    CHECK(p.outcome == Outcome::Available && p.release.tag == "v0.3.4");
    CHECK(evaluate(200, phoneFirst, V("0.3.4"), false).outcome == Outcome::UpToDate);
    const char *onlyPre = R"({"tag_name":"v2.0.0-beta","prerelease":true,"html_url":"https://github.com/o/r/x"})";
    CHECK(evaluate(200, onlyPre, V("0.1.0"), false).outcome == Outcome::NoReleases);

    // page url
    CHECK(pageUrlAllowed("https://github.com/o/r/releases/tag/v1"));
    CHECK(!pageUrlAllowed("http://github.com/o/r") && !pageUrlAllowed("https://evil.example/x") && !pageUrlAllowed("file:///etc/passwd"));
    CHECK(!pageUrlAllowed("https://github.com.evil.com/x"));
    CHECK(!pageUrlAllowed(""));

    // schedule
    State s;
    CHECK(shouldCheck(true, 1000, s));
    CHECK(!shouldCheck(false, 1000, s));
    s = afterCheck(s, 1000, r);
    CHECK(!shouldCheck(true, 1000 + 3600, s));
    CHECK(!shouldCheck(true, 1000 + kIntervalSeconds - 1, s));
    CHECK(shouldCheck(true, 1000 + kIntervalSeconds, s));
    CHECK(!shouldCheck(false, 1000 + 10 * kIntervalSeconds, s));
    CHECK(shouldCheck(true, 500, s)); // clock went backwards
    State f = afterCheck(State{}, 5000, evaluate(0, "", V("0.1.0"), false));
    CHECK(!shouldCheck(true, 5000 + 3600, f) && shouldCheck(true, 5000 + kRetrySeconds, f));
    CHECK(s.lastTag == "v0.2.0");
    // banner: it stays until the player has updated (there is no "Not now"); no connection shows the last newer release
    {
        Banner b0 = bannerFor(r, s, V("0.1.0"), false);
        CHECK(b0.show && !b0.offline && b0.release.tag == "v0.2.0");
        CHECK(!bannerFor(r, s, V("0.2.0"), false).show && !bannerFor(r, s, V("0.3.0"), false).show); // updated: gone by itself
        // an old file's dismissed version is ignored
        {
            const auto old = std::filesystem::temp_directory_path() / "sa_update_check_old" / "update_check.json";
            std::filesystem::create_directories(old.parent_path());
            FILE *g = std::fopen(old.string().c_str(), "wb");
            std::fputs("{\"last_check\":5,\"retry_after\":6,\"last_tag\":\"v0.2.0\",\"dismissed_tag\":\"v0.2.0\"}", g);
            std::fclose(g);
            CHECK(bannerFor(r, loadState(old), V("0.1.0"), false).show);
            std::filesystem::remove_all(old.parent_path());
        }
        Result bad = r;
        bad.release.pageUrl = "https://evil.example/";
        CHECK(!bannerFor(bad, State{}, V("0.1.0"), false).show);
        CHECK(!bannerFor(evaluate(404, "", V("0.1.0"), false), State{}, V("0.1.0"), false).show);
        // offline: the saved state speaks; a clean state says nothing; an answer that is up to date clears it
        State known = afterCheck(State{}, 1000, r);
        CHECK(known.known.tag == "v0.2.0" && known.known.headline == "What is new");
        const Result off = evaluate(0, "", V("0.1.0"), false);
        Banner bo = bannerFor(off, known, V("0.1.0"), false);
        CHECK(bo.show && bo.offline && bo.release.tag == "v0.2.0" && bo.release.headline == "What is new");
        CHECK(bannerFor(Result{}, known, V("0.1.0"), false).show);                     // nothing asked yet
        CHECK(bannerFor(evaluate(403, "", V("0.1.0"), false), known, V("0.1.0"), false).show);
        CHECK(!bannerFor(off, known, V("0.2.0"), false).show);                         // installed meanwhile
        CHECK(!bannerFor(off, State{}, V("0.1.0"), false).show);
        known = afterCheck(known, 2000, off);                                          // a failed answer keeps it
        CHECK(known.known.tag == "v0.2.0");
        known = afterCheck(known, 3000, evaluate(200, kLatest, V("0.2.0"), false));    // up to date: cleared
        CHECK(known.known.tag.empty() && !bannerFor(off, known, V("0.1.0"), false).show);
    }
    CHECK(shouldCheck(true, 1000 + kIntervalSeconds, afterCheck(State{}, 1000, r)));

    // the banner's sentence: the "New in X.Y.Z:" line when there is one, else the first line
    {
        CHECK(headlineFromNotes("A small fix release.\n\n## Fixed\n- x") == "A small fix release.");
        CHECK(headlineFromNotes("GTA SA, recompiled.\n\nNew in 0.2.0: Saves survive an update.\n- x") == "Saves survive an update.");
        CHECK(headlineFromNotes("**New in 0.2.0:** Saves survive an update.") == "Saves survive an update.");
        CHECK(headlineFromNotes("new in v1.0: lower case works") == "lower case works");
        CHECK(headlineFromNotes("New in nothing: not a version\nsecond") == "New in nothing: not a version");
        CHECK(headlineFromNotes("New in 0.2.0:\nnothing after the colon") == "New in 0.2.0:");
        CHECK(headlineFromNotes("").empty());
        CHECK(headlineFromNotes(std::string(400, 'x')).size() == 243);
        Result nr = evaluate(200, R"({"tag_name":"v0.2.0","html_url":"https://github.com/o/r/releases/tag/v0.2.0","body":"New in 0.2.0: Faster menus.\nAPK: 0.2.0"})", V("0.1.0"), false);
        CHECK(nr.release.headline == "Faster menus.");
    }

    // a phone offers an update only when the release really carries a newer APK (0.1.1 shipped the 0.1.0 APK)
    {
        auto rel = [](const char *notes) {
            std::string body = std::string("{\"tag_name\":\"v0.1.1\",\"html_url\":\"https://github.com/o/r/releases/tag/v0.1.1\",\"body\":\"") + notes + "\"}";
            return evaluate(200, body, V("0.1.0"), false);
        };
        const Result unchanged = rel("A small fix release.\\nAPK: 0.1.0 (unchanged)\\nPack interface: 0123456789abcdef");
        CHECK(unchanged.outcome == Outcome::Available && unchanged.release.apkVersion.ok && unchanged.release.apkVersion.text == "0.1.0");
        CHECK(bannerFor(unchanged, State{}, V("0.1.0"), false).show);   // a computer still gets the source update
        CHECK(!bannerFor(unchanged, State{}, V("0.1.0"), true).show);   // the phone's app 0.1.0 is not offered 0.1.0 again
        CHECK(!bannerFor(rel("No APK line at all."), State{}, V("0.1.0"), true).show);
        CHECK(!bannerFor(rel("APK: garbage"), State{}, V("0.1.0"), true).show);
        CHECK(!bannerFor(rel("APK: 0.1.1"), State{}, V("0.1.1"), true).show && !bannerFor(rel("APK: 0.0.9"), State{}, V("0.1.0"), true).show);
        const Result newer = rel("New in 0.1.1: A new app.\\n- **APK**: `0.1.1`");
        CHECK(bannerFor(newer, State{}, V("0.1.0"), true).show && bannerFor(newer, State{}, V("0.1.0"), true).release.apkVersion.text == "0.1.1");
        // offline, a phone keeps what it knew only when that release had the newer APK
        State sNew = afterCheck(State{}, 10, newer), sOld = afterCheck(State{}, 10, unchanged);
        CHECK(bannerFor(Result{}, sNew, V("0.1.0"), true).show && !bannerFor(Result{}, sOld, V("0.1.0"), true).show);
        CHECK(noteValue("APK: 0.1.0", "apk") == "0.1.0" && noteValue("```\nAPK: 1.0.0\n```", "APK").empty() && noteValue("APKs: 1.0.0", "APK").empty());
    }

    // the game pack on a phone: said only when the notes carry the interface id
    {
        const char *notes = "{\"tag_name\":\"v0.2.0\",\"html_url\":\"https://github.com/o/r/releases/tag/v0.2.0\",\"body\":\"%s\"}";
        auto rel = [&](const std::string &n) {
            char buf[1024];
            std::snprintf(buf, sizeof buf, notes, n.c_str());
            return evaluate(200, buf, V("0.1.0"), false).release;
        };
        const Release same = rel("Pack interface: 0123456789ABCDEF"), none = rel("nothing"), other = rel("Pack interface: ffffffffffffffff");
        const Release withRev = rel("Pack interface: 0123456789abcdef\\nPack revision: 2");
        CHECK(same.packAbi == "0123456789abcdef" && none.packAbi.empty() && rel("Pack interface: xyz").packAbi.empty() && withRev.packRevision == 2 &&
              same.packRevision == -1 && rel("Pack revision: x1").packRevision == -1);
        CHECK(packAdvice(other, "0123456789abcdef", 0) == PackAdvice::Remake);          // another interface id: must be made again
        CHECK(packAdvice(same, "0123456789abcdef", 0) == PackAdvice::Keep);             // the same: "your game pack keeps working"
        CHECK(packAdvice(same, "0123456789ABCDEF", 0) == PackAdvice::Keep);
        CHECK(packAdvice(withRev, "0123456789abcdef", 0) == PackAdvice::Remake);        // the release says packs older than revision 2 do not work
        CHECK(packAdvice(withRev, "0123456789abcdef", 2) == PackAdvice::Keep);
        CHECK(packAdvice(none, "0123456789abcdef", 0) == PackAdvice::Unknown);          // no line: never guess
        CHECK(packAdvice(other, "", 0) == PackAdvice::Unknown);                         // no pack
    }

    // "New in" after an update, once, never on a first install; the sentence ships with the build
    {
        CHECK(newsSentence("0.2.0: Saves survive an update.\n", V("0.2.0")) == "Saves survive an update.");
        CHECK(newsSentence("0.1.1: old\n", V("0.2.0")).empty() && newsSentence("nonsense", V("0.2.0")).empty() && newsSentence("", V("0.2.0")).empty());
        CHECK(newsSentence("0.2.0: x", Version{}).empty());
        State fresh;                                          // a first install: no run recorded, no check ever made
        CHECK(!newsDue(fresh, "0.2.0"));
        fresh = afterNews(fresh, "0.2.0");
        CHECK(!newsDue(fresh, "0.2.0"));                      // the next start of the same version
        CHECK(newsDue(fresh, "0.2.1") && newsDue(fresh, "0.3.0"));
        CHECK(!newsDue(afterNews(fresh, "0.2.1"), "0.2.1"));  // shown once
        CHECK(!newsDue(fresh, "0.1.0"));                      // a downgrade says nothing
        State used;
        used.lastCheck = 5;                                   // had run its update check before the field existed
        CHECK(newsDue(used, "0.2.0") && !newsDue(afterNews(used, "0.2.0"), "0.2.0"));
        CHECK(!newsDue(State{}, "development"));
        CHECK(newsDue(State{}, "0.2.0", true) && !newsDue(afterNews(State{}, "0.2.0"), "0.2.0", true)); // a phone with a pack, once
    }

    // state file round trip and damage
    const auto file = std::filesystem::temp_directory_path() / "sa_update_check_state" / "update_check.json";
    std::filesystem::remove_all(file.parent_path());
    State w;
    w.lastCheck = 123456, w.retryAfter = 999999, w.lastTag = "v1.0.0", w.lastRun = "0.9.0";
    w.known = evaluate(200, R"({"tag_name":"v1.0.0","html_url":"https://github.com/o/r/releases/tag/v1.0.0","body":"New in 1.0.0: Big.\nAPK: 1.0.0\nPack interface: 0123456789abcdef\nPack revision: 1"})", V("0.9.0"), false).release;
    CHECK(saveState(file, w));
    State l = loadState(file);
    CHECK(l.lastCheck == 123456 && l.retryAfter == 999999 && l.lastTag == "v1.0.0" && l.lastRun == "0.9.0");
    CHECK(l.known.tag == "v1.0.0" && l.known.headline == "Big." && l.known.apkVersion.text == "1.0.0" && l.known.packAbi == "0123456789abcdef" &&
          l.known.packRevision == 1 && l.known.version.ok && l.known.pageUrl == w.known.pageUrl);
    CHECK(loadState(file.parent_path() / "missing.json").lastCheck == 0);
    { FILE *g = std::fopen(file.string().c_str(), "wb"); std::fputs("{{{", g); std::fclose(g); }
    CHECK(loadState(file).lastCheck == 0);

    // A renamed SA repository carries unrelated projects and its own version sequence.
    {
        const std::string before = R"([{"tag_name":"v0.1.3","html_url":"https://github.com/batinium/gta-sa-ps2-recompiled/releases/tag/v0.1.3"}])";
        CHECK(transitionResult(200, before, V("0.1.3"), false, "macos-arm64").outcome == Outcome::UpToDate);
        // [sa] A renamed historical tag is enough to move support. There need not be
        // a DiscTailor build for this device yet, and no game installer is implied.
        bool renamed = true;
        const auto prior = transitionResult(200, before, V("0.1.3"), false, "android", &renamed);
        CHECK(!renamed && prior.outcome == Outcome::UpToDate);
        const std::string moved = R"([{"tag_name":"v0.1.3","html_url":"https://github.com/batinium/DiscTailor/releases/tag/v0.1.3"}])";
        const auto same = transitionResult(200, moved, V("0.1.3"), false, "android", &renamed);
        CHECK(renamed && same.outcome == Outcome::UpToDate && same.release.assets.empty());
        State movedState;
        movedState.repoRenamed = renamed;
        CHECK(saveState(file, afterCheck(movedState, 1200, same)));
        CHECK(loadState(file, "", true).repoRenamed && !loadState(file).repoRenamed);
        for (int status : {0, 403, 404, 429, 500})
        {
            transitionResult(status, before, V("0.1.3"), false, "android", &renamed);
            CHECK(renamed);
        }
        renamed = false;
        for (const char *bad : {"", "[]", "{}", "not-json",
                R"([{"tag_name":"v0.1.3","html_url":"https://github.com/example/DiscTailor/releases/tag/v0.1.3"}])",
                R"([{"tag_name":"v0.1.3","html_url":"https://github.com/batinium/DiscTailor/releases/tag/v0.1.4"}])",
                R"([{"tag_name":"v0.1.3","draft":true,"html_url":"https://github.com/batinium/DiscTailor/releases/tag/v0.1.3"}])"})
        {
            transitionResult(200, bad, V("0.1.3"), false, "android", &renamed);
            CHECK(!renamed);
        }
        const std::string history = R"({"tag_name":"v9.0.0","html_url":"https://github.com/batinium/DiscTailor/releases/tag/v9.0.0"},
            {"tag_name":"bully-v4.0.0"},{"tag_name":"stories-v5.0.0"},{"tag_name":"sa-v9.1.0"})";
        const std::string base = "https://github.com/batinium/DiscTailor/releases/";
        auto transition = [&](std::string name, std::string extra = "", std::string owner = "batinium") {
            return "[" + history + R"(,{"tag_name":"disctailor-v0.1.0","html_url":"https://github.com/)" + owner +
                   R"(/DiscTailor/releases/tag/disctailor-v0.1.0","assets":[{"size":123,"name":")" + name +
                   R"(","browser_download_url":")" + base + "download/disctailor-v0.1.0/" + name + "\"}]" + (extra.empty() ? R"(,"draft":false,"prerelease":false)" : extra) + "}]";
        };
        const auto zip = "DiscTailor-launcher-0.1.0-macos-arm64.zip";
        const auto apk = "DiscTailor-0.1.0-android.apk";
        auto answer = transitionResult(200, transition(zip), V("0.1.3"), false, "macos-arm64", &renamed);
        CHECK(renamed);
        CHECK(transitionResult(200, transition(zip), V("0.1.3"), false, "windows-x64").outcome == Outcome::NoReleases);
        CHECK(answer.outcome == Outcome::Available && answer.release.manualMove && answer.release.assets.empty());
        CHECK(answer.release.pageUrl == base + "tag/disctailor-v0.1.0");
        CHECK(bannerFor(answer, {}, V("0.1.3"), false).show);
        CHECK(transitionResult(200, transition(zip), V("0.1.3"), false, "android").outcome == Outcome::NoReleases);
        CHECK(transitionResult(200, transition(apk), V("0.1.3"), false, "macos-arm64").outcome == Outcome::NoReleases);
        CHECK(transitionResult(200, transition(apk, "", "other"), V("0.1.3"), false, "android").outcome == Outcome::NoReleases);
        for (const auto extra : {R"(,"draft":true)", R"(,"prerelease":true)"})
            CHECK(transitionResult(200, transition(zip, extra), V("0.1.3"), true, "macos-arm64").outcome == Outcome::NoReleases);
        const auto phone = transitionResult(200, transition(apk), V("0.1.3"), false, "android");
        CHECK(phone.release.manualMove && bannerFor(phone, {}, V("0.1.3"), true).show);
        CHECK(saveState(file, afterCheck({}, 123456, phone)));
        const auto saved = loadState(file, "", true);
        CHECK(loadState(file).known.tag.empty());
        CHECK(saved.known.manualMove && bannerFor(transitionResult(0, "", V("0.1.3"), false, "android"), saved, V("0.1.3"), true).show);
        CHECK(transitionResult(200, "[" + history + "]", V("0.1.3"), false, "macos-arm64").outcome == Outcome::NoReleases);
        Announcement notice;
        CHECK(readAnnouncement(R"({"schema":1,"id":"welcome-1","message":"Back up saves","expires":1900000000})", notice));
        CHECK(notice.message == "Back up saves" && notice.id == "welcome-1" && notice.expires == 1900000000);
        CHECK(!readAnnouncement(R"({"schema":1,"id":"bad","message":"x","expires":0,"url":"https://example.org"})", notice));
        CHECK(!readAnnouncement(R"({"schema":1,"id":"bad","message":"x\nline","expires":0})", notice));
        CHECK(!readAnnouncement(std::string(4100, 'x'), notice) && notice.id == "welcome-1");
        CHECK(readAnnouncement(R"({"schema":1,"id":"off","message":"","expires":0})", notice) && notice.message.empty());
    }

    // full notes, wrapping, assets, the main channel
    {
        Result full = evaluate(200, R"({"tag_name":"v0.5.0","html_url":"https://github.com/o/r/releases/tag/v0.5.0","body":"# One\n- a\n- b\n- c\n- d\n- e\n- f\n- g\n- h",
            "assets":[{"name":"source.tar.gz.sha256","browser_download_url":"https://github.com/o/r/releases/download/v0.5.0/source.tar.gz.sha256","size":90},{"name":"x"}]})",
                              V("0.1.0"), false);
        CHECK(full.outcome == Outcome::Available);
        CHECK(full.release.notes.find("- f") == std::string::npos);          // the short notes stop at 6 lines
        CHECK(full.release.fullNotes.find("- h") != std::string::npos);      // the full ones do not
        CHECK(full.release.assets.size() == 1 && full.release.assets[0].name == "source.tar.gz.sha256" && full.release.assets[0].size == 90);
        std::string many;
        for (int i = 0; i < 2000; ++i)
            many += "- line number " + std::to_string(i) + "\n";
        const std::string capped = fullNotes(many);
        CHECK(capped.size() <= kFullNotesChars + 8 && capped.size() > kFullNotesChars / 2 && capped.substr(capped.size() - 3) == "...");
        CHECK(capped.find("line number 0") != std::string::npos);
        const auto lines = wrapText("alpha beta gamma\n\nsupercalifragilistic", 10);
        CHECK(lines.size() == 5 && lines[0] == "alpha beta" && lines[1] == "gamma" && lines[2].empty() && lines[3] == "supercalif" && lines[4] == "ragilistic");
        for (const std::string &l : lines)
            CHECK(l.size() <= 10);
        CHECK(wrapText("x", 0).size() == 1);

        const std::string sha(40, 'a');
        Result m = evaluateMain(200, sha + "\n", "");
        CHECK(m.outcome == Outcome::Available && m.release.fromMain && m.release.tag == "main@aaaaaaa" && m.release.commit == sha);
        CHECK(pageUrlAllowed(m.release.pageUrl) && bannerTitle(m.release) == "New commit on main: aaaaaaa");
        CHECK(evaluateMain(200, sha, "aaaaaaa").outcome == Outcome::UpToDate);       // a short sha of the same commit
        CHECK(evaluateMain(200, sha, sha).outcome == Outcome::UpToDate);
        CHECK(evaluateMain(200, sha, "bbbbbbb").outcome == Outcome::Available);
        CHECK(evaluateMain(200, "<html>", "").outcome == Outcome::Malformed && evaluateMain(200, "abc", "").outcome == Outcome::Malformed);
        CHECK(evaluateMain(0, "", "").outcome == Outcome::NetworkError && evaluateMain(403, "", "").outcome == Outcome::RateLimited);
        CHECK(evaluateMain(404, "", "").outcome == Outcome::NoReleases);
        CHECK(mainShaUrl("a/b") == "https://api.github.com/repos/a/b/commits/main");
        CHECK(bannerFor(m, State{}, V("0.1.0"), false).show);
        CHECK(afterCheck(State{}, 1, m).known.tag.empty()); // main is not remembered
        CHECK(channelFromText("main") == Channel::Main && channelFromText("") == Channel::Releases && channelFromText("x") == Channel::Releases);
        CHECK(std::string(channelText(Channel::Main)) == "main" && repoSlug("a/b") == "a/b" && repoSlug("a/../b") == "batinium/gta-sa-ps2-recompiled");
        State cs;
        cs.lastChannel = "main", cs.lastTag = "main@aaaaaaa";
        CHECK(saveState(file, cs) && loadState(file).lastChannel == "main");
    }

    if (g_fail)
    {
        std::printf("update_check: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("update_check: all passed\n");
    return 0;
}
