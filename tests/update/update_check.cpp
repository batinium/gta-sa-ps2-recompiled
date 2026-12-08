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
    CHECK(compareVersions(V("1.0.0-1"), V("1.0.0-alpha")) < 0);
    CHECK(compareVersions(V("1.0.0+a"), V("1.0.0+b")) == 0);
    CHECK(compareVersions(V("v1.2"), V("1.2.0")) == 0);
    CHECK(installedVersion("0.1.0\n").ok && installedVersion("0.1.0\r\nx").text == "0.1.0");

    // url: one constant, an override, no injection
    CHECK(url(false) == "https://api.github.com/repos/batinium/gta-sa-ps2-recompiled/releases/latest");
    CHECK(url(true, "a/b").find("/repos/a/b/releases?per_page=10") != std::string::npos);
    CHECK(url(false, "a/b?x=1").find("batinium") != std::string::npos);
    CHECK(url(false, "../x").find("batinium") != std::string::npos);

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
    // banner: shown once per release, dismissal sticks until a newer one
    CHECK(shouldShowBanner(r, s));
    s.dismissedTag = "v0.2.0";
    CHECK(!shouldShowBanner(r, s));
    Result newer = evaluate(200, list, V("0.1.0"), false);
    CHECK(shouldShowBanner(newer, s));
    Result bad = r;
    bad.release.pageUrl = "https://evil.example/";
    s.dismissedTag.clear();
    CHECK(!shouldShowBanner(bad, s));
    CHECK(!shouldShowBanner(evaluate(404, "", V("0.1.0"), false), s));

    // state file round trip and damage
    const auto file = std::filesystem::temp_directory_path() / "sa_update_check_state" / "update_check.json";
    std::filesystem::remove_all(file.parent_path());
    State w;
    w.lastCheck = 123456, w.retryAfter = 999999, w.lastTag = "v1.0.0", w.dismissedTag = "v0.9.0";
    CHECK(saveState(file, w));
    State l = loadState(file);
    CHECK(l.lastCheck == 123456 && l.retryAfter == 999999 && l.lastTag == "v1.0.0" && l.dismissedTag == "v0.9.0");
    CHECK(loadState(file.parent_path() / "missing.json").lastCheck == 0);
    { FILE *g = std::fopen(file.string().c_str(), "wb"); std::fputs("{{{", g); std::fclose(g); }
    CHECK(loadState(file).lastCheck == 0);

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
        CHECK(shouldShowBanner(m, State{}));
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
