// The on-phone build's job (launcher/model/phone_build.h) with a folder for the package server and a script for Python:
// tools/phone_build_check.py makes both and runs this. Usage: phone_build_check <fixture> <scratch>
#include "model/phone_build.h"
#include "util/file_io.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace pb = launcher::phonebuild;
namespace fs = std::filesystem;

namespace
{
    int failures = 0;
    void check(bool ok, const char *what)
    {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
        failures += ok ? 0 : 1;
    }
}

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    const fs::path fixture = argv[1], scratch = argv[2], server = fixture / "server";
    int fetched = 0, gone = 0;
    bool offline = false;
    pb::Hooks hooks;
    hooks.fetch = [&](const std::string &url, const fs::path &to) {
        if (offline)
            return 0;
        const std::string rel = url.substr(url.find("server/") + 7);
        std::error_code ec;
        if (!fs::exists(server / rel, ec))
        {
            ++gone;
            return 404;
        }
        ++fetched;
        fs::copy_file(server / rel, to, fs::copy_options::overwrite_existing, ec);
        return ec ? 0 : 200;
    };
    hooks.unxz = [](const fs::path &xz, const fs::path &plain) {
        std::error_code ec;
        fs::copy_file(xz, plain, fs::copy_options::overwrite_existing, ec); // the fixture's data.tar is not compressed
        return !ec;
    };

    const auto index = pb::parseIndex("Package: clang\nVersion: 2\nFilename: pool/c.deb\nSHA256: " + std::string(64, 'a') +
                                      "\nSize: 7\nDepends: libx (>= 1), ndk-sysroot, liby | libz\n\n");
    check(index.size() == 1 && index.at("clang").size == 7 && index.at("clang").depends == std::vector<std::string>{"libx", "ndk-sysroot", "liby"},
          "the index: names, sizes and what each needs");
    std::vector<pb::Package> want;
    check(pb::chooseTools(index, want) == "index", "a package that is not in the index stops it");

    check(pb::wantedTool("./data/data/com.termux/files/usr/bin/clang-21", false) == "usr/bin/clang-21" &&
              pb::wantedTool("data/data/com.termux/files/usr/bin/clang-format", false).empty() &&
              pb::wantedTool("data/data/com.termux/files/usr/lib/python3.14/test/a.py", false).empty() &&
              pb::wantedTool("data/data/com.termux/files/usr/include/a.h", false).empty() && pb::wantedTool("etc/passwd", false).empty(),
          "only what the build needs is unpacked");

    pb::Job job;
    job.root = scratch / "phonebuild";
    job.kit = fixture / "kit.tar";
    job.programs = (fixture / "programs").string();
    job.source = "server/";
    job.linker = "/bin/sh"; // stands for the system's linker: the unpacked "Python" is started through it

    offline = true;
    check(!pb::run(job, hooks) && pb::buildState(job.root, false).code == "network", "no connection is said so");
    offline = false;

    check(!pb::run(job, hooks) && pb::buildState(job.root, false).code == "download", "a file that differs from the index's checksum is refused");
    std::error_code ec;
    fs::rename(fixture / "good.deb", server / "pool" / "python.deb", ec);

    const int before = fetched;
    const bool built = pb::run(job, hooks);
    pb::Status s = pb::buildState(job.root, false);
    check(built && s.state == "done" && s.tools, "tools fetched, unpacked, kit unpacked, build run");
    check(fetched - before == 2, "what was already fetched is not fetched again");
    const fs::path usr = job.root / "tools" / "usr";
    check(fs::is_regular_file(usr / "bin" / "clang-21", ec) && fs::is_symlink(usr / "lib" / "libx.so", ec) &&
              sa_util::readFile(usr / "lib" / "libx.so") == "library" && !fs::exists(usr / "bin" / "other", ec),
          "tools and their links are in place, other files are not");
    check((fs::status(usr / "bin" / "lld", ec).permissions() & fs::perms::owner_exec) != fs::perms::none, "a program stays runnable");
    check(!fs::exists(job.root.parent_path() / "escape", ec) && !fs::exists(usr / "lib" / "out.so", ec), "nothing is written or linked outside");
    check(!fs::exists(job.root / "download", ec), "the downloaded packages are removed");
    check(fs::last_write_time(job.root / "kit" / "kit.json", ec) < fs::file_time_type::clock::now() - std::chrono::hours(24),
          "unpacked files keep their time, so a continued build does not recompile");
    const std::string seen = sa_util::readFile(job.root / "build.log");
    check(seen.find("--libmain " + job.programs + "/libmain.so") != std::string::npos && seen.find("--lld") != std::string::npos &&
              seen.find("PYTHONHOME=" + usr.string()) != std::string::npos,
          "the build gets the app's programs, the linker command and its environment");

    pb::clearWork(job.root);
    s = pb::buildState(job.root, false);
    check(s.state.empty() && s.tools && !fs::exists(job.root / "work", ec), "after the import the work goes, the tools stay");

    std::ofstream(job.root / "status.txt") << "building\ncompile\n3\n10\n\n\n";
    check(pb::buildState(job.root, true).state == "building" && pb::buildState(job.root, true).done == 3, "progress is read");
    check(pb::buildState(job.root, false).state == "stopped", "a build whose service is gone is a stopped one");

    // status.txt: ..., start, last write, compile pace from (units, time)
    auto compiling = [&](int done, int since, int seen) {
        std::ofstream(job.root / "status.txt") << "building\ncompile\n" << done << "\n426\n\n\n1000\n" << seen << "\n10\n" << since << "\n";
    };
    compiling(110, 1400, 1900); // 100 units in 500 s, 316 to go
    s = pb::buildState(job.root, true, 1920);
    check(s.elapsed == 920 && s.left == 316 * 5 - 20, "time spent, and what is left at the pace seen");
    compiling(30, 1400, 1900);
    check(pb::buildState(job.root, true, 1920).left == -1, "no guess from a handful of units");
    compiling(110, 1880, 1900);
    check(pb::buildState(job.root, true, 1920).left == -1, "no guess from a few seconds");
    compiling(110, 1400, 1900);
    s = pb::buildState(job.root, false, 5000);
    check(s.state == "stopped" && s.code.empty() && s.elapsed == 900 && s.left == -1 && pb::stageIndex(s) == 3,
          "a build the phone closed keeps its place and its time");
    pb::markStopped(job.root);
    check(pb::buildState(job.root, false).code == "user", "Stop is told apart from that");
    fs::create_directories(job.root / "work", ec);
    std::ofstream(job.root / "work" / "pause") << "";
    s = pb::buildState(job.root, true, 1920);
    check(s.hot && s.left == -1, "while the phone cools there is no guess");

    std::ofstream(fixture / "fail") << "1";
    const bool again = pb::run(job, hooks);
    s = pb::buildState(job.root, false);
    check(!again && s.code == "build" && s.detail == "device_pack: no luck", "a failed build says its last line");
    check(s.stage == "compile" && s.done == 1 && s.total == 2 && pb::stageIndex(s) == 3, "a failed build says where it was");
    check(s.elapsed >= 900 && s.elapsed < 1000, "a continued build adds to the time already spent");
    check(!fs::exists(job.root / "stopped_by_user", ec), "a new run forgets the last Stop");

    std::printf("phone_build_check: %s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
