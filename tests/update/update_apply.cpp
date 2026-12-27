// Desktop check of src/util/update_apply (canned data and temp folders, no network, no process).
//   update_apply            run the checks
//   update_apply --fixture DIR   write a swapped install (DIR/install, DIR/install.prev) for tools/update_check.py, which
//                                rolls it back with tools/update_handoff.py and looks at the result
#include "util/update_apply.h"
#include "../../launcher/model/apk_update.h"
#include "../test_files.h"
#include "util/file_io.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>

namespace fs = std::filesystem;
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)
using namespace update;

static void setEnv(const char *value)
{
#ifdef _WIN32
    _putenv_s("SA_UPDATE_API", value);
#else
    setenv("SA_UPDATE_API", value, 1);
#endif
}

// a player's install: source (v0.1.0) plus data the update must never touch
static void makeInstall(const fs::path &root)
{
    fs::remove_all(root);
    sa_test::writeFile(root / "VERSION", "0.1.0\n");
    sa_test::writeFile(root / "CMakeLists.txt", "old cmake");
    sa_test::writeFile(root / "start.sh", "old start");
    sa_test::writeFile(root / "tools/build.py", "old build");
    sa_test::writeFile(root / "tools/old_only.py", "gone in the new version");
    sa_test::writeFile(root / "tools/__pycache__/build.cpython.pyc", "cache");
    sa_test::writeFile(root / "launcher/CMakeLists.txt", "old launcher");
    sa_test::writeFile(root / "src/a.cpp", "old a");
    sa_test::writeFile(root / "src/removed.cpp", "old removed");
    sa_test::writeFile(root / "README.md", "old readme");
    // the player's
    sa_test::writeFile(root / "build/sa.ini", "iso=/disc/gta.iso");
    sa_test::writeFile(root / "build/sa", "the game binary");
    sa_test::writeFile(root / "deps/sdl/x.h", "deps");
    sa_test::writeFile(root / ".git/HEAD", "ref: refs/heads/main");
    sa_test::writeFile(root / "GTASALauncher", "launcher binary");
    sa_test::writeFile(root / "launcher.ini", "language=de");
    sa_test::writeFile(root / "mods/m1/readme.txt", "a mod");
    sa_test::writeFile(root / "third_party/parallel-gs/pgs.cpp", "submodule checkout");
    sa_test::writeFile(root / "third_party/lua/lua.c", "old lua");
    sa_test::writeFile(root / "my_disc.iso", "disc");
    sa_test::writeFile(root / "generated-sa/a.cpp", "generated");
}

static void makeStaged(const fs::path &staged)
{
    fs::remove_all(staged);
    sa_test::writeFile(staged / "VERSION", "0.2.0\n");
    sa_test::writeFile(staged / "CMakeLists.txt", "new cmake");
    sa_test::writeFile(staged / "start.sh", "new start");
    sa_test::writeFile(staged / "tools/build.py", "new build");
    sa_test::writeFile(staged / "launcher/CMakeLists.txt", "new launcher");
    sa_test::writeFile(staged / "src/a.cpp", "new a");
    sa_test::writeFile(staged / "src/new.cpp", "new file");
    sa_test::writeFile(staged / "README.md", "new readme");
    sa_test::writeFile(staged / "third_party/lua/lua.c", "new lua");
    sa_test::writeFile(staged / "docs/NEW.md", "new doc");
    sa_test::writeFile(staged / kCommitFile, "1a2b3c4\n");
    // things a tarball should never carry: skipped, never installed over the player's
    sa_test::writeFile(staged / "build/evil.txt", "x");
    sa_test::writeFile(staged / "sa.ini", "evil=1");
}

int main(int argc, char **argv)
{
    {
        Release r;
        r.apkVersion = parseVersion("1.2.3");
        const std::string name = "Game-1.2.3.apk", hash(64, 'a');
        r.assets.push_back({name, "https://github.com/owner/repo/releases/download/v1.2.3/" + name, 123});
        r.rawNotes = hash + "  " + name + "\n";
        CHECK(launcher::apkupdate::apkOffer(r, "Game-{0}.apk", "owner/repo").valid());
        r.rawNotes = "sha256: " + hash + "\n";
        CHECK(!launcher::apkupdate::apkOffer(r, "Game-{0}.apk", "owner/repo").valid());
        r.rawNotes = "sha256: " + hash + "  " + name + "\n";
        CHECK(launcher::apkupdate::apkOffer(r, "Game-{0}.apk", "owner/repo").valid());
        r.rawNotes = "sha256: " + hash + "  " + name + " \t\r\n";
        CHECK(launcher::apkupdate::apkOffer(r, "Game-{0}.apk", "owner/repo").sha == hash);
        r.rawNotes += "sha256: " + std::string(64, 'b') + "  " + name + "\r\n";
        CHECK(!launcher::apkupdate::apkOffer(r, "Game-{0}.apk", "owner/repo").valid());
        r.rawNotes = "sha256: " + hash + "  " + name + "\n";
        CHECK(!launcher::apkupdate::apkOffer(r, "Game-{0}.apk", "other/repo").valid());
        r.assets.push_back(r.assets.front());
        CHECK(!launcher::apkupdate::apkOffer(r, "Game-{0}.apk", "owner/repo").valid());
    }
    {
        Release r;
        r.tag = "sa-v0.1.4";
        r.apkVersion = parseVersion("0.1.4");
        const std::string pattern = "GTA-SA-PS2-Recompiled-{0}-Android-arm64.apk";
        const std::string folder = "https://github.com/owner/repo/releases/download/sa-v0.1.4/";
        const std::string name = "GTA-SA-PS2-Recompiled-0.1.4-Android-arm64.apk";
        const std::string patch = "GTA-SA-PS2-Recompiled-0.1.3-to-0.1.4-Android-arm64.dtd";
        const std::string hash(64, 'a'), deltaHash(64, 'b');
        const Asset apk{name, folder + name, 1000}, delta{patch, folder + patch, 400, "sha256:" + deltaHash};
        r.assets = {apk, delta};
        r.rawNotes = hash + "  " + name;
        auto offer = [&](const std::string &installed = "0.1.3") {
            return launcher::apkupdate::apkOffer(r, pattern, "owner/repo", installed);
        };
        auto fullOnly = [&](const std::string &installed = "0.1.3") {
            const auto o = offer(installed);
            CHECK(o.valid() && o.url == apk.url && o.size == apk.size && o.sha == hash);
            CHECK(!o.hasPatch() && o.patchUrl.empty() && o.patchSha.empty() && !o.patchSize);
        };
        const auto o = offer();
        CHECK(o.hasPatch() && o.patchUrl == delta.url && o.patchSha == deltaHash && o.patchSize == delta.size);
        CHECK(o.url == apk.url && o.size == apk.size && o.sha == hash);
        CHECK(!launcher::apkupdate::apkOffer(r, pattern, "owner/repo").hasPatch());
        for (const char *base : {"", "bad", "0.1.2", "0.1.4", "0.1.5"})
            fullOnly(base);
        r.manualMove = true;
        fullOnly();
        r.manualMove = false;
        r.assets.push_back(delta);
        fullOnly();
        r.assets.pop_back();
        for (int size : {-1, 0, 87, 1000, 1001})
        {
            r.assets[1].size = size;
            fullOnly();
        }
        r.assets[1] = delta;
        for (const auto &bad : {deltaHash, "sha256:" + std::string(64, 'B'), "sha256:" + std::string(64, 'x'),
                                "sha256:" + deltaHash + "0", "sha256:" + deltaHash.substr(1)})
        {
            r.assets[1].digest = bad;
            fullOnly();
        }
        r.assets[1] = delta;
        for (const auto &bad : {"https://github.com/owner/other/releases/download/sa-v0.1.4/" + patch,
                                "https://github.com/owner/repo/releases/download/sa-v0.1.3/" + patch,
                                folder + "other.dtd", folder + patch + "?query", folder + "../" + patch})
        {
            r.assets[1].url = bad;
            fullOnly();
        }
        r.assets[1] = delta;
        r.rawNotes.clear();
        CHECK(!offer().valid() && !offer().hasPatch());
    }
    const fs::path tmp = fs::temp_directory_path() / "sa_update_apply_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    if (argc == 3 && std::strcmp(argv[1], "--fixture") == 0)
    {
        const fs::path base = argv[2];
        fs::remove_all(base);
        const fs::path install = base / "install", staged = stagingDir(install) / "tree";
        makeInstall(install);
        makeStaged(staged);
        const Plan plan = planSwap(install, staged);
        std::string error;
        if (!plan.ok || !applySwap(plan, install, staged, prevDir(install), "0.1.0", "0.2.0", error))
        {
            std::printf("fixture failed: %s\n", error.c_str());
            return 1;
        }
        return 0;
    }

    // ---- SHA-256: the published vectors ----
    CHECK(sha256Hex("", 0) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256Hex("abc", 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    {
        const std::string two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"; // 56 bytes: the padding edge
        CHECK(sha256Hex(two.data(), two.size()) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
        std::string million(1000000, 'a');
        CHECK(sha256Hex(million.data(), million.size()) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
        sa_test::writeFile(tmp / "big.bin", million);
        std::string hex;
        CHECK(sha256File(tmp / "big.bin", hex) && hex == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
        CHECK(!sha256File(tmp / "nope.bin", hex));
    }

    // ---- the hash a release lists ----
    const std::string H = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    const std::string HU = "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD";
    CHECK(hashFromNotes("Notes\n\nsha256: " + H + "\n") == H);
    CHECK(hashFromNotes("- **SHA256**: `" + HU + "`") == H);
    CHECK(hashFromNotes("sha256 (source tarball): " + H) == H);
    CHECK(hashFromNotes("- **SHA256** (source tarball): `" + H + "`") == H); // the forms docs/RELEASING.md shows
    CHECK(hashFromNotes("## Checksums\n\n- **SHA256** (source tarball): `" + H + "`\n- app.dmg: 1234") == H);
    CHECK(hashFromNotes("> sha256 = " + H + " source") == H);
    CHECK(hashFromNotes("sha256: " + H + "  app.dmg").empty());                    // names another file
    CHECK(hashFromNotes("sha256: " + H + "  app.dmg", "app.dmg") == H);
    const std::string HU2 = sha256Hex("apk", 3); // another file's
    CHECK(hashFromNotes("sha256: " + HU2 + "  app.dmg\nsha256: " + HU) == H);         // the next, unnamed line is the tarball's
    // GTA Stories' notes: the phone app reads the bare line (its APK), a line with a file name is for people; ours says "source"
    CHECK(hashFromNotes("sha256 (source tarball): " + H + "\nsha256: " + HU2 + "  Game-1.0-android.apk\nsha256: " + HU2) == H);
    CHECK(hashFromNotes("sha256: " + HU2 + "\nsha256 (source tarball): " + H) == H); // in either order
    CHECK(hashFromNotes("sha256: " + HU2 + "\n```\n" + HU2 + "  Game-1.0-android.apk\n```").empty()); // the APK's alone
    CHECK(hashFromNotes("sha256: abc").empty() && hashFromNotes("sha256: " + H.substr(1)).empty() && hashFromNotes("").empty());
    CHECK(hashFromNotes("the sha256 of the tarball is " + H).empty());                 // not the documented form
    CHECK(hashFromNotes("sha256: " + H + "00").empty());                               // 66 digits
    CHECK(hashFromSidecar(H + "  source.tar.gz\n") == H && hashFromSidecar("SHA256 (x.tar.gz) = " + HU) == H);
    CHECK(hashFromSidecar("*" + H + " x") == H && hashFromSidecar("not a hash").empty() && hashFromSidecar("").empty());
    CHECK(checkHash(H, H) == HashCheck::Match && checkHash(HU, H) == HashCheck::Match);
    CHECK(checkHash(H, std::string(64, '0')) == HashCheck::Mismatch && checkHash("", H) == HashCheck::Unlisted);
    CHECK(checkHash(H, "") == HashCheck::Mismatch);

    // a release's .sha256 asset
    {
        Release r;
        r.assets.push_back({"app.dmg.sha256", "https://github.com/batinium/gta-sa-ps2-recompiled/releases/download/v1/app.dmg.sha256", 0});
        r.assets.push_back({"source.tar.gz.sha256", "https://github.com/batinium/gta-sa-ps2-recompiled/releases/download/v1/source.tar.gz.sha256", 0});
        CHECK(sidecarAsset(r) && sidecarAsset(r)->name == "source.tar.gz.sha256");
        r.assets.erase(r.assets.begin() + 1);
        CHECK(sidecarAsset(r) && sidecarAsset(r)->name == "app.dmg.sha256"); // the only one
        r.assets.push_back({"tools.sha256", "https://github.com/batinium/gta-sa-ps2-recompiled/releases/download/v1/tools.sha256", 0});
        CHECK(!sidecarAsset(r));                                              // two, none named: ambiguous
        Release zips; // a .zip's own checksum is not the tarball's
        for (const char *name : {"app-source.zip", "app-source.zip.sha256"})
            zips.assets.push_back({name, std::string("https://github.com/batinium/gta-sa-ps2-recompiled/releases/download/v1/") + name, 0});
        CHECK(!sidecarAsset(zips));
        Release evil;
        evil.assets.push_back({"source.sha256", "https://evil.example/source.sha256", 0});
        CHECK(!sidecarAsset(evil));
        CHECK(!sidecarAsset(Release{}));
    }

    // ---- urls ----
    CHECK(tarballUrl("v1.2.3") == "https://api.github.com/repos/batinium/gta-sa-ps2-recompiled/tarball/v1.2.3");
    CHECK(tarballUrl("main", "a/b") == "https://api.github.com/repos/a/b/tarball/main");
    CHECK(tarballUrl("").empty() && tarballUrl("../x").empty() && tarballUrl("a b").empty() && tarballUrl("v1?x=1").empty() && tarballUrl("-rf").empty() &&
          tarballUrl(".hidden").empty() && tarballUrl("a/b").empty() && tarballUrl(std::string(101, 'a')).empty());
    CHECK(downloadUrlAllowed(tarballUrl("v1.2.3")));
    CHECK(downloadUrlAllowed("https://github.com/batinium/gta-sa-ps2-recompiled/releases/download/v1/x.sha256"));
    CHECK(downloadUrlAllowed("https://codeload.github.com/batinium/gta-sa-ps2-recompiled/tar.gz/refs/tags/v1"));
    CHECK(!downloadUrlAllowed("http://api.github.com/repos/batinium/gta-sa-ps2-recompiled/tarball/v1"));            // not https
    CHECK(!downloadUrlAllowed("https://api.github.com/repos/someone/else/tarball/v1"));                              // another repository
    CHECK(!downloadUrlAllowed("https://github.com/someone/else/releases/download/v1/x"));
    CHECK(!downloadUrlAllowed("https://evil.example/batinium/gta-sa-ps2-recompiled/x"));
    CHECK(!downloadUrlAllowed("https://github.com.evil.example/batinium/gta-sa-ps2-recompiled/x"));
    CHECK(!downloadUrlAllowed("https://api.github.com@evil.example/repos/batinium/gta-sa-ps2-recompiled/x"));
    CHECK(!downloadUrlAllowed("https://api.github.com:8443/repos/batinium/gta-sa-ps2-recompiled/x"));
    CHECK(!downloadUrlAllowed("https://api.github.com/repos/batinium/gta-sa-ps2-recompiled/../../x"));
    CHECK(!downloadUrlAllowed("file:///tmp/x.tar.gz") && !downloadUrlAllowed("") && !downloadUrlAllowed("https://api.github.com/repos/batinium/gta-sa-ps2-recompiled/x y"));
    CHECK(downloadUrlAllowed("https://API.GitHub.com/repos/Batinium/GTA-SA-PS2-Recompiled/tarball/v1"));            // case does not matter
    CHECK(redirectTargetAllowed("https://codeload.github.com/o/r/legacy.tar.gz/refs/tags/v1") &&
          redirectTargetAllowed("https://objects.githubusercontent.com/github-production-release-asset/x") &&
          redirectTargetAllowed("https://release-assets.githubusercontent.com/x"));
    CHECK(!redirectTargetAllowed("http://codeload.github.com/x") && !redirectTargetAllowed("https://evilgithubusercontent.com/x") &&
          !redirectTargetAllowed("https://githubusercontent.com.evil.example/x") && !redirectTargetAllowed("https://evil.example/x"));
    {
        const std::string h = "HTTP/2 302 \r\nlocation: https://codeload.github.com/a/b/tar.gz/v1\r\nx: y\r\n\r\nHTTP/2 200 \r\ncontent-type: a\r\n\r\n";
        CHECK(headerStatus(h) == 200 && redirectLocation(h).empty());
        const std::string h2 = "HTTP/1.1 302 Found\r\nLocation: https://codeload.github.com/a/b/tar.gz/v1\r\n\r\n";
        CHECK(headerStatus(h2) == 302 && redirectLocation(h2) == "https://codeload.github.com/a/b/tar.gz/v1");
        CHECK(headerStatus("") == 0 && headerStatus("junk") == 0);
    }

    // the loopback override (tests only): honoured for 127.0.0.1 / localhost with a port, nothing else
    {
        setEnv("https://evil.example");
        CHECK(apiOrigin() == "https://api.github.com" && !testApiActive());
        setEnv("http://127.0.0.1:8123/");
        CHECK(apiOrigin() == "http://127.0.0.1:8123" && testApiActive());
        CHECK(tarballUrl("v1") == "http://127.0.0.1:8123/repos/batinium/gta-sa-ps2-recompiled/tarball/v1");
        CHECK(downloadUrlAllowed(tarballUrl("v1")) && redirectTargetAllowed("http://127.0.0.1:8123/x/y"));
        CHECK(!downloadUrlAllowed("http://127.0.0.1:9999/x") && !downloadUrlAllowed("http://127.0.0.1:8123/../x"));
        setEnv("http://127.0.0.1:80x");
        CHECK(!testApiActive());
        setEnv("http://evil.example:80");
        CHECK(!testApiActive() && !downloadUrlAllowed("http://evil.example:80/x"));
        setEnv("");
        CHECK(!testApiActive() && !downloadUrlAllowed("http://127.0.0.1:8123/x"));
    }

    // ---- the archive ----
    {
        CHECK(checkTarEntries({"o-r-1a2b3c4/", "o-r-1a2b3c4/VERSION", "o-r-1a2b3c4/src/a.cpp"}).ok);
        CHECK(checkTarEntries({"pax_global_header", "o-r-1a2b3c4/x"}).root == "o-r-1a2b3c4");
        CHECK(checkTarEntries({"./o-r-1/VERSION", "./o-r-1/a"}).ok);
        CHECK(!checkTarEntries({}).ok && !checkTarEntries({"pax_global_header"}).ok);
        CHECK(!checkTarEntries({"/etc/passwd"}).ok && !checkTarEntries({"C:/x"}).ok && !checkTarEntries({"c:\\x"}).ok);
        CHECK(!checkTarEntries({"o-r/../../x"}).ok && !checkTarEntries({"o-r/a/../../../x"}).ok && !checkTarEntries({"../x"}).ok);
        CHECK(!checkTarEntries({"a/x", "b/y"}).ok);                  // two top folders
        CHECK(!checkTarEntries({"o-r/a\nb"}).ok);
        CHECK(checkTarEntries({"o-r/a..b"}).ok);                      // a name with two dots is fine
        CHECK(commitFromRootFolder("batinium-gta-sa-ps2-recompiled-1a2b3c4") == "1a2b3c4");
        CHECK(commitFromRootFolder("o-r-" + std::string(40, 'f')) == std::string(40, 'f'));
        CHECK(commitFromRootFolder("o-r-v0.2.0").empty() && commitFromRootFolder("o-r-1A2B3C4").empty() && commitFromRootFolder("o-r-abc12").empty());
        CHECK(commitFromRootFolder("nodash").empty() && commitFromRootFolder("x-").empty() && commitFromRootFolder("").empty());
    }

    // ---- what is protected ----  dup-ok: a list of file names, it only looks like the other lists of words
    for (const char *p : {"build", "build/sa.ini", "build/release/x.o", "deps/sdl/a.h", "bundled/lib-sdl3.tar.xz", "python", "python/python314.dll", ".git", ".git/HEAD", "GTASALauncher", "GTASALauncher.app/Contents/x",
                          "GTASALauncher.exe", "BullyLauncher", "sa.ini", "launcher.ini", "mods/m/x.txt", "game.iso", "deep/dir/disc.ISO", "x/y/pack.sapack", "a/mc0/SLUS.ps2",
                          "third_party/parallel-gs", "third_party/parallel-gs/a.cpp", "generated-sa/x.cpp", "generated/y", "logs/a.log", "crashes/c",
                          "my.keystore", "x/release.jks", "./build/x", "build_launcher/x", "SLUS_209.46", "tools/__pycache__/x.pyc", "screenshots/a.png",
                          "BUILD/x", "update_check.json", ".env", "deep/sub/sa.ini", "disc/game.bin", ".sa-source-stamp", ".sa-source-files",
                          ".sa-build-dir", "games/bully/.bully-build-dir", "games/stories/.vcs-build-dir", "x/a.bullypack", "x/a.storiespack"})
    {
        if (!protectedPath(p))
            std::printf("FAIL protected expected: %s\n", p), ++g_fail;
    }
    for (const char *p : {"", "src/a.cpp", "tools/build.py", "launcher/screens/home.cpp", "docs/MODS.md", "third_party/lua/lua.c", "third_party/parallel-gs-notes.md",
                          "VERSION", "README.md", "buildscripts/x", "tools/python/x", "modsx/a", "start.sh", "android/app/src/Main.java", "examples/mods/a/b.txt",
                          "tools/build_dir.py", "tools/x-build-dir", "games/bully/.x-build-dirs"})
    {
        if (protectedPath(p))
            std::printf("FAIL not protected expected: %s\n", p), ++g_fail;
    }
    CHECK(!protectedTopLevel().empty());

    // ---- the swap on temp folders ----
    {
        const fs::path install = tmp / "gta sa" / "install";
        const fs::path staged = stagingDir(install) / "tree";
        CHECK(stagingDir(install) == tmp / "gta sa" / "install.update" && prevDir(install) == tmp / "gta sa" / "install.prev");
        CHECK(prevDir(install / "") == tmp / "gta sa" / "install.prev");
        makeInstall(install);
        makeStaged(staged);
        const Version want = parseVersion("v0.2.0");
        CHECK(checkStaged(staged, want).empty());
        CHECK(!checkStaged(staged, parseVersion("v0.3.0")).empty());                // the wrong release
        CHECK(checkStaged(staged, Version{}).empty());                              // main: any version
        CHECK(!checkStaged(tmp / "nothing", want).empty());
        {
            const fs::path odd = tmp / "odd";
            makeStaged(odd);
            fs::remove(odd / "tools/build.py");
            CHECK(!checkStaged(odd, want).empty());                                 // not this project
            makeStaged(odd);
            sa_test::writeFile(odd / "VERSION", "banana");
            CHECK(!checkStaged(odd, want).empty());
            makeStaged(odd);
            std::error_code ec;
            fs::create_symlink("/etc/passwd", odd / "src/link", ec);
            if (!ec)
                CHECK(!checkStaged(odd, want).empty());                             // a link that leaves the tree
            fs::remove(odd / "src/link", ec);
            fs::create_symlink("a.cpp", odd / "src/link2", ec);
            if (!ec)
                CHECK(checkStaged(odd, want).empty());                              // a link inside is fine
        }

        const Plan plan = planSwap(install, staged);
        CHECK(plan.ok);
        std::set<std::string> parks, installs;
        for (const Op &op : plan.ops)
            (op.kind == Op::Park ? parks : installs).insert(op.rel);
        for (const Op &op : plan.ops)
            CHECK(!protectedPath(op.rel));
        CHECK(parks.count("src") && parks.count("README.md") && parks.count("tools/build.py") && parks.count("tools/old_only.py"));
        CHECK(parks.count("VERSION") && parks.count("launcher") && parks.count("third_party/lua"));
        CHECK(!parks.count("build") && !parks.count("deps") && !parks.count(".git") && !parks.count("GTASALauncher") && !parks.count("launcher.ini"));
        CHECK(!parks.count("mods") && !parks.count("third_party") && !parks.count("third_party/parallel-gs") && !parks.count("my_disc.iso"));
        CHECK(!parks.count("tools/__pycache__") && !parks.count("generated-sa"));
        CHECK(installs.count("src") && installs.count("docs") && installs.count("tools/build.py") && installs.count("third_party/lua") && installs.count(kCommitFile));
        CHECK(!installs.count("build") && !installs.count("build/evil.txt") && !installs.count("sa.ini"));
        CHECK(plan.skippedNew.size() == 2);                                        // build, sa.ini
        // parks come first
        bool seenInstall = false, orderOk = true;
        for (const Op &op : plan.ops)
        {
            if (op.kind == Op::Install)
                seenInstall = true;
            else if (seenInstall)
                orderOk = false;
        }
        CHECK(orderOk);

        const fs::path prev = prevDir(install);
        std::string error;
        // an old .prev in the way is refused, not overwritten
        fs::create_directories(prev);
        CHECK(!applySwap(plan, install, staged, prev, "0.1.0", "0.2.0", error) && !error.empty());
        CHECK(sa_util::readFile(install / "src/a.cpp") == "old a");
        fs::remove_all(prev);

        CHECK(applySwap(plan, install, staged, prev, "0.1.0", "0.2.0", error));
        CHECK(sa_util::readFile(install / "VERSION") == "0.2.0\n" && sa_util::readFile(install / "src/a.cpp") == "new a" && sa_util::readFile(install / "src/new.cpp") == "new file");
        CHECK(sa_util::readFile(install / "docs/NEW.md") == "new doc" && sa_util::readFile(install / "third_party/lua/lua.c") == "new lua" && sa_util::readFile(install / kCommitFile) == "1a2b3c4\n");
        CHECK(!fs::exists(install / "src/removed.cpp") && !fs::exists(install / "tools/old_only.py"));
        // the player's data: byte for byte where it was
        CHECK(sa_util::readFile(install / "build/sa.ini") == "iso=/disc/gta.iso" && sa_util::readFile(install / "build/sa") == "the game binary" && !fs::exists(install / "build/evil.txt"));
        CHECK(sa_util::readFile(install / "deps/sdl/x.h") == "deps" && sa_util::readFile(install / ".git/HEAD") == "ref: refs/heads/main" && sa_util::readFile(install / "GTASALauncher") == "launcher binary");
        CHECK(sa_util::readFile(install / "launcher.ini") == "language=de" && sa_util::readFile(install / "mods/m1/readme.txt") == "a mod" && sa_util::readFile(install / "my_disc.iso") == "disc");
        CHECK(sa_util::readFile(install / "third_party/parallel-gs/pgs.cpp") == "submodule checkout" && sa_util::readFile(install / "generated-sa/a.cpp") == "generated");
        CHECK(!fs::exists(install / "sa.ini"));                                    // the tarball's sa.ini never lands
        CHECK(sa_util::readFile(install / "tools/__pycache__/build.cpython.pyc") == "cache");
        // the old tree is in prev, with its journal
        CHECK(sa_util::readFile(prev / "src/a.cpp") == "old a" && sa_util::readFile(prev / "src/removed.cpp") == "old removed" && sa_util::readFile(prev / "VERSION") == "0.1.0\n");
        CHECK(!fs::exists(prev / "build") && !fs::exists(prev / "deps") && !fs::exists(prev / "mods"));
        CHECK(journalFromVersion(prev) == "0.1.0" && journalState(prev) == "swapped");
        // a swap that was cut off leaves state "swapping": rollback still restores what was parked
        {
            std::string j = sa_util::readFile(prev / kJournalFile);
            const size_t at = j.find("swapped");
            CHECK(at != std::string::npos);
            sa_test::writeFile(prev / kJournalFile, j.replace(at, 7, "swapping"));
            CHECK(journalState(prev) == "swapping");
            sa_test::writeFile(prev / kJournalFile, j.replace(at, 8, "swapped"));
        }

        // rollback: the old tree again, the new gone, the data untouched
        CHECK(rollbackSwap(install, prev, error));
        CHECK(sa_util::readFile(install / "VERSION") == "0.1.0\n" && sa_util::readFile(install / "src/a.cpp") == "old a" && sa_util::readFile(install / "src/removed.cpp") == "old removed");
        CHECK(sa_util::readFile(install / "tools/old_only.py") == "gone in the new version" && sa_util::readFile(install / "third_party/lua/lua.c") == "old lua");
        CHECK(!fs::exists(install / "src/new.cpp") && !fs::exists(install / "docs") && !fs::exists(install / kCommitFile));
        CHECK(sa_util::readFile(install / "build/sa.ini") == "iso=/disc/gta.iso" && sa_util::readFile(install / "mods/m1/readme.txt") == "a mod" && sa_util::readFile(install / "my_disc.iso") == "disc");
        CHECK(sa_util::readFile(install / "third_party/parallel-gs/pgs.cpp") == "submodule checkout");
        CHECK(!fs::exists(prev));
        CHECK(!rollbackSwap(install, prev, error) && journalFromVersion(prev).empty());

        // a swap that fails half way puts everything back: the new tree is missing a file the plan lists
        makeInstall(install);
        makeStaged(staged);
        Plan broken = planSwap(install, staged);
        fs::remove_all(staged / "docs");                                              // an install op now has no source
        const std::string before = sa_util::readFile(install / "src/a.cpp");
        CHECK(!applySwap(broken, install, staged, prev, "0.1.0", "0.2.0", error) && !error.empty());
        CHECK(sa_util::readFile(install / "src/a.cpp") == before && sa_util::readFile(install / "VERSION") == "0.1.0\n" && sa_util::readFile(install / "src/removed.cpp") == "old removed");
        CHECK(sa_util::readFile(install / "build/sa.ini") == "iso=/disc/gta.iso" && !fs::exists(prev));
        CHECK(sa_util::readFile(staged / "src/a.cpp") == "new a" && sa_util::readFile(staged / "src/new.cpp") == "new file"); // the new tree is whole again

        // a plan that names protected data is refused
        Plan evil;
        evil.ok = true;
        evil.ops.push_back({Op::Park, "build"});
        CHECK(!applySwap(evil, install, staged, prev, "a", "b", error) && fs::exists(install / "build/sa"));
        CHECK(!planSwap(tmp / "missing", staged).ok && !planSwap(install, tmp / "missing").ok);

        // a fresh tarball install: no parallel-gs, no .git
        const fs::path plain = tmp / "plain";
        sa_test::writeFile(plain / "VERSION", "0.1.0\n");
        sa_test::writeFile(plain / "src/a.cpp", "old");
        sa_test::writeFile(plain / "build/sa.ini", "x");
        makeStaged(staged);
        const Plan p2 = planSwap(plain, staged);
        CHECK(p2.ok);
        CHECK(applySwap(p2, plain, staged, prevDir(plain), "0.1.0", "0.2.0", error) && sa_util::readFile(plain / "src/a.cpp") == "new a" && sa_util::readFile(plain / "build/sa.ini") == "x");
    }

    // ---- which way ----
    {
        InstallFacts f;
        CHECK(chooseMethod(f, Channel::Releases).method == Method::Tarball);
        f.bundledApp = true;
        CHECK(chooseMethod(f, Channel::Releases).why == Why::BundledApp);
        f = InstallFacts{};
        f.writable = false;
        CHECK(chooseMethod(f, Channel::Releases).why == Why::ReadOnly);
        f = InstallFacts{};
        f.isGit = true, f.gitAvailable = true, f.originPinned = true, f.gitClean = true, f.branch = "main";
        CHECK(chooseMethod(f, Channel::Releases).method == Method::Git && chooseMethod(f, Channel::Main).method == Method::Git);
        f.branch = "feature";
        CHECK(chooseMethod(f, Channel::Releases).method == Method::Git && chooseMethod(f, Channel::Main).why == Why::GitBranch);
        f.gitClean = false;
        CHECK(chooseMethod(f, Channel::Releases).method == Method::Unsupported && chooseMethod(f, Channel::Releases).why == Why::GitDirty);
        f.gitClean = true, f.originPinned = false;
        CHECK(chooseMethod(f, Channel::Releases).why == Why::GitForeign);
        f.originPinned = true, f.gitAvailable = false;
        CHECK(chooseMethod(f, Channel::Releases).why == Why::GitNoGit);
        CHECK(originMatchesRepo("https://github.com/batinium/gta-sa-ps2-recompiled.git") && originMatchesRepo("https://github.com/batinium/gta-sa-ps2-recompiled\n") &&
              originMatchesRepo("git@github.com:batinium/gta-sa-ps2-recompiled.git") && originMatchesRepo("ssh://git@github.com/Batinium/GTA-SA-PS2-Recompiled"));
        CHECK(!originMatchesRepo("https://github.com/someone/gta-sa-ps2-recompiled.git") && !originMatchesRepo("https://evil.example/batinium/gta-sa-ps2-recompiled") &&
              !originMatchesRepo("/Users/x/private.git") && !originMatchesRepo("") && !originMatchesRepo("https://github.com/batinium/gta-sa-ps2-recompiled-fork"));
        CHECK(originMatchesRepo("https://github.com/a/b", "a/b"));
        const auto steps = gitSteps(Channel::Releases, "v0.2.0");
        CHECK(steps.size() == 2 && steps[0][0] == "fetch" && steps[1][0] == "merge" && steps[1][2] == "refs/tags/v0.2.0" && steps[1][1] == "--ff-only");
        CHECK(gitSteps(Channel::Releases, "v1; rm -rf /").empty() && gitSteps(Channel::Main, "").size() == 1 && gitSteps(Channel::Main, "")[0][1] == "--ff-only");
        CHECK(gitStatusClean("") && gitStatusClean(" \n") && !gitStatusClean(" M src/a.cpp\n"));
    }

    fs::remove_all(tmp);
    if (g_fail)
    {
        std::printf("update_apply: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("update_apply: all passed\n");
    return 0;
}
