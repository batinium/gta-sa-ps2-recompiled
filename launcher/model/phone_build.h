// Building the game pack on the phone (docs/ANDROID.md "Build the pack on the phone"). Two halves, one folder (files/
// phonebuild) between them:
//
//   the job      run(): in the app's build service, a process of its own. Gets the build tools (Termux's clang, lld and
//                Python: its package index first, then the files it names, each checked against the index's SHA-256),
//                unpacks them and the app's own kit, and runs tools/device_pack.py. Writes status.txt as it goes.
//   the screen   buildState(): in the launcher. Where the job is, from status.txt and whether the service lives.
//
// The platform gives what C++ can't do there (HTTPS, xz), so all the rest runs in the desktop check too
// (tools/phone_build_check.py).
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace launcher::phonebuild
{
    constexpr const char *kSource = "https://packages-cf.termux.dev/apt/termux-main/";
    constexpr const char *kSourceName = "packages-cf.termux.dev";
    constexpr const char *kIndex = "dists/stable/main/binary-aarch64/Packages.gz";
    constexpr int kAboutDownloadMb = 90;          // what the player is told before the first request
    constexpr uint64_t kMaxDownload = 220000000;  // far more than that: not fetched
    constexpr uint64_t kNeedFree = 2500000000ull; // tools, generated code, objects and the pack

    struct Package
    {
        std::string name, version, file, sha256;
        uint64_t size = 0;
        std::vector<std::string> depends;
    };
    std::map<std::string, Package> parseIndex(const std::string &text);
    // clang, lld and python with all they need, as the index has them today. "" or a code: "index" (a package is not
    // there), "updating" (the compiler's packages are not one version)
    std::string chooseTools(const std::map<std::string, Package> &index, std::vector<Package> &out);

    // The files of a tar below `dest`. `keep` maps an entry's name to the path under dest ("" = left out); `target` maps
    // a symbolic link's target ("" = the link is left out). Nothing is ever written outside dest.
    bool untar(const std::filesystem::path &tar, const std::filesystem::path &dest,
               const std::function<std::string(const std::string &name, bool link)> &keep,
               const std::function<std::string(const std::string &target)> &target);
    // what of Termux's files the build needs: the entry's name under the tools folder, or ""
    std::string wantedTool(const std::string &name, bool link);

    struct Hooks
    {
        // `url` into `to`, going on after what `to` already holds. 200 = complete, 404 = gone, 0 = no connection
        std::function<int(const std::string &url, const std::filesystem::path &to)> fetch;
        std::function<bool(const std::filesystem::path &xz, const std::filesystem::path &plain)> unxz;
    };

    struct Job
    {
        std::filesystem::path root;      // files/phonebuild
        std::filesystem::path kit;       // the app's kit as a tar (headers, tools, sysroot)
        std::string programs;            // where libps2recomp.so, libps2analyzer.so and libmain.so are
        std::string linker;              // /system/bin/linker64; "" starts programs directly (the check)
        std::string source = kSource;
        int disc = -1;                   // the disc image, open for reading
    };
    // Does everything; true when work/phone.sapack is there. status.txt says what happened either way.
    bool run(const Job &job, const Hooks &hooks);

    struct Status
    {
        std::string state; // "" never started, "tools", "building", "done", "failed", "stopped"
        std::string stage; // tools: "download" / "unpack"; building: disc, recompile, headers, compile, link
        long long done = 0, total = 0; // tools: bytes; compile: units
        std::string code;  // failed: space, network, index, updating, download, unpack, kit, build; stopped: "user" or ""
        std::string detail;
        long long elapsed = -1; // seconds spent building (a continued build adds up), -1 unknown
        long long left = -1;    // seconds the compile still takes, -1 until enough of it was seen
        bool tools = false; // the build tools are on the phone
        bool hot = false;   // waiting for the phone to cool
    };
    // `now`: seconds since 1970, 0 = the clock's
    Status buildState(const std::filesystem::path &root, bool serviceRunning, long long now = 0);
    // what the screen lists, in order: build tools, disc, translate, compile, make the pack
    constexpr int kStages = 5;
    int stageIndex(const Status &s);
    // the player pressed Stop (a build that ended without this was ended by the phone)
    void markStopped(const std::filesystem::path &root);
    std::filesystem::path packFile(const std::filesystem::path &root);
    // after the pack was imported: the generated code and objects go, the tools stay
    void clearWork(const std::filesystem::path &root);

    // what only the platform's app can do, for the screen; none set: the launcher offers no on-phone build
    struct Control
    {
        std::function<bool()> available; // this app has the recompiler in it
        std::function<std::filesystem::path()> root;
        std::function<bool()> running;
        std::function<void(const std::string &disc)> start; // starts the service, or goes on with a stopped build
        std::function<void()> stop;
    };
    void setControl(Control control);
    const Control *control(); // null when there is none or it is not available
}
