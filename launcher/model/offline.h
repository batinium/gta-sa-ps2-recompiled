// The Manual setup page's model: the downloads an antivirus or a proxy can block (launcher/data/offline_manifest.json, made
// into offline_data.h by tools/gen_offline_setup.py), where each one goes on this computer, whether it is there, and which
// entry a failed download is about. Reads folders and files only: no network, nothing is downloaded or unpacked here (the
// tools do that, and use a file put in the folder instead of downloading: tools/toolchain.py, android_deps.py,
// android_env.py). docs/OFFLINE_SETUP.md, docs/LAUNCHER.md "Manual setup".
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace launcher
{
    class App;
}

namespace launcher::offline
{
    struct Item
    {
        std::string id, group, title, why, needs, url, filename, sha256;
        long long size = 0;
        bool approx = false;
        std::string targetDir, marker, kind, steps;
        std::vector<std::string> platforms;
        bool required = false;
    };

    // where the {tokens} of a targetDir point on this computer
    struct Dirs
    {
        std::filesystem::path build, root, android, sdk, downloads;
    };

    enum class State
    {
        Missing, // nothing there
        Found,   // the file is there but its checksum was not compared yet (the quick look); Check compares it
        Done,    // what the entry puts there is there (and its checksum fits when one is listed)
        Wrong,   // a file of that name is there and its checksum differs: a cut-off or replaced download
        Manual,  // instructions only: the launcher cannot tell
    };

    struct Status
    {
        State state = State::Missing;
        std::string detail; // what was compared ("sha256 differs: ..."), for the row's second line
    };

    // the folders of this launcher's data layout (sa_home: the data home, or a git clone's build/)
    Dirs dirsFor(const App &app);

    // The built-in list, or the file SA_OFFLINE_MANIFEST names (tests and screenshots only: the same JSON).
    const std::vector<Item> &items();
    const Item *find(const std::string &id);

    // "windows", "macos", "linux-x86_64", "linux-aarch64", "android", "ios" for this launcher (caps; SA_OFFLINE_PLATFORM
    // replaces it for tests)
    std::string hostKey();
    // the entry is for this computer: its platforms hold the key, or the key's family (linux-x86_64 is linux)
    bool appliesTo(const Item &item, const std::string &host);
    std::vector<const Item *> itemsHere();

    std::filesystem::path targetDir(const Item &item, const Dirs &dirs);
    // the quick look (no hashing) or the full check (the checksum of a file with a listed one)
    Status check(const Item &item, const Dirs &dirs, bool full);

    // What a failed download looks like. `blocked`: the text reads like a certificate, TLS, proxy or connection problem (or the
    // code is one of the download failures), so "Blocked? Install manually" is offered. `entry`: the manifest entry the failure
    // is about ("" when it cannot tell: the page opens at its top).
    struct Failure
    {
        bool blocked = false;
        std::string entry;
    };
    Failure classify(const std::string &code, const std::string &message, const std::string &log);
}
