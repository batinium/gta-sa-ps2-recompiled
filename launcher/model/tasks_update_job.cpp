// See tasks_update_job.h.
#include "tasks_update_job.h"

#include "core/files.h"
#include "core/text.h"
#include "process.h"
#include "system.h"

#include "platform/touch/touch_json.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;
namespace J = touch::json;

namespace launcher::updatejob
{
    namespace
    {
        constexpr const char *kEvent = "@sa ";
        constexpr uintmax_t kMaxDownload = 1024ull * 1024 * 1024; // a source tarball is tens of MB: a gigabyte is not one
        constexpr uint64_t kNeedFree = 600ull * 1024 * 1024;      // the download, its unpacked copy, and room to swap

        struct Run
        {
            const Request *request = nullptr;
            const Events *events = nullptr;
            Outcome out;

            bool cancelled() const { return events->cancel && events->cancel->load(); }
            void say(const std::string &text) const
            {
                if (events->line)
                    events->line(text);
            }
            // touch::json writes indented lines: an event is one line (a newline inside a string is already escaped)
            void event(const J::Value &v) const
            {
                std::string one;
                bool lineStart = false;
                for (const char c : J::write(v))
                {
                    if (c == '\n')
                        lineStart = true;
                    else if (!(lineStart && c == ' '))
                        one += c, lineStart = false;
                }
                say(kEvent + one);
            }
            void stage(const std::string &id, const std::string &title) const
            {
                J::Value v = J::Value::makeObject();
                v.set("stage", J::Value::makeString(id));
                v.set("title", J::Value::makeString(title));
                event(v);
            }
            void progress(int done, int total, const std::string &note) const
            {
                J::Value v = J::Value::makeObject();
                v.set("progress", J::Value::makeNumber(done));
                v.set("total", J::Value::makeNumber(total));
                v.set("note", J::Value::makeString(note));
                event(v);
            }
            bool fail(const std::string &code, const std::string &message)
            {
                out.ok = false;
                out.code = code;
                out.message = message;
                J::Value v = J::Value::makeObject();
                v.set("error", J::Value::makeString(code));
                v.set("message", J::Value::makeString(message));
                event(v);
                return false;
            }
        };

        std::string megabytes(uintmax_t bytes)
        {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.1f MB", double(bytes) / (1024.0 * 1024.0));
            return buf;
        }

        // runs a program to its end; its output lines go to `lines` (and the log). Cancel kills it. `watch`: called about
        // every 200 ms (progress)
        int runProgram(const Run &run, const std::vector<std::string> &argv, const fs::path &cwd, std::vector<std::string> &lines,
                       const std::function<bool()> &watch = {}, bool noGitPrompt = false)
        {
            Process p;
            Process::Options options;
            options.cwd = cwd;
            if (noGitPrompt)
                options.env = {{"GIT_TERMINAL_PROMPT", "0"}};
            std::string error;
            if (!p.start(argv, options, error))
            {
                lines.push_back(error);
                return 127;
            }
            auto drain = [&] {
                for (std::string &l : p.takeLines())
                {
                    run.say(l);
                    lines.push_back(std::move(l));
                }
            };
            while (p.running())
            {
                drain();
                if (run.cancelled() || (watch && !watch()))
                {
                    p.kill();
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            const int code = p.wait();
            drain();
            return run.cancelled() ? 130 : code;
        }

        std::string tail(const std::vector<std::string> &lines)
        {
            std::string t;
            for (size_t i = lines.size() > 3 ? lines.size() - 3 : 0; i < lines.size(); ++i)
                t += (t.empty() ? "" : " | ") + lines[i];
            return t;
        }

        // GET `url` to `out`, following redirects by hand so each hop is checked (https; GitHub's hosts only)
        bool download(Run &run, const std::string &firstUrl, const fs::path &out, const std::string &what)
        {
            std::string url = firstUrl;
            const fs::path headers = fs::path(out).concat(".headers");
            for (int hop = 0; hop < 6; ++hop)
            {
                const bool allowed = hop == 0 ? update::downloadUrlAllowed(url) : update::redirectTargetAllowed(url);
                if (!allowed)
                    return run.fail("update_unsafe", "refusing to download from " + url.substr(0, 120));
                std::error_code ec;
                fs::remove(out, ec);
                std::vector<std::string> argv = {"curl", "-sS", "--proto", update::testApiActive() ? "=https,http" : "=https", "--max-time", "1200",
                                                 "--connect-timeout", "20", "-A", update::kUserAgent, "-H", "Accept: application/vnd.github+json",
                                                 "-D", pathText(headers), "-o", pathText(out), url};
                std::vector<std::string> lines;
                bool tooBig = false;
                const int code = runProgram(run, argv, run.request->root.parent_path(), lines, [&] {
                    std::error_code e;
                    const uintmax_t size = fs::exists(out, e) ? fs::file_size(out, e) : 0;
                    run.progress(0, 0, what + " " + megabytes(size));
                    if (size > kMaxDownload)
                        tooBig = true;
                    return !tooBig;
                });
                if (run.cancelled())
                {
                    run.out.cancelled = true;
                    return run.fail("cancelled", "stopped");
                }
                if (tooBig)
                    return run.fail("update_download", "the download is larger than a source archive can be");
                if (code != 0)
                    return run.fail("update_download", "curl failed (" + std::to_string(code) + "): " + tail(lines));
                const std::string head = core::readFile(headers);
                const int status = update::headerStatus(head);
                if (status >= 300 && status < 400)
                {
                    url = update::redirectLocation(head);
                    if (url.empty())
                        return run.fail("update_download", "a redirect without a place to go");
                    continue;
                }
                if (status == 200)
                {
                    fs::remove(headers, ec);
                    return true;
                }
                if (status == 403 || status == 429)
                    return run.fail("update_download", "GitHub is limiting requests (" + std::to_string(status) + "): try again later");
                if (status == 404)
                    return run.fail("update_download", "GitHub has no source archive for this release (404)");
                return run.fail("update_download", "the server answered " + std::to_string(status));
            }
            return run.fail("update_download", "too many redirects");
        }
    }

    update::InstallFacts gatherFacts(const fs::path &root, bool bundledApp, const Events &events)
    {
        update::InstallFacts f;
        f.bundledApp = bundledApp;
        auto canWrite = [](const fs::path &dir) {
            std::error_code ec;
            const fs::path probe = dir / ".sa-write-test";
            {
                std::ofstream o(probe, std::ios::binary | std::ios::trunc);
                if (!o)
                    return false;
                o << "x";
            }
            fs::remove(probe, ec);
            return true;
        };
        f.writable = canWrite(root) && canWrite(root.parent_path());
        std::error_code ec;
        f.isGit = fs::exists(root / ".git", ec);
        if (!f.isGit)
            return f;
        Run run;
        Request none;
        none.root = root;
        run.request = &none;
        Events quiet = events;
        quiet.line = nullptr; // the answers are read here, not logged
        run.events = &quiet;
        auto git = [&](std::vector<std::string> args, std::vector<std::string> &lines) {
            std::vector<std::string> argv = {"git", "-C", pathText(root)};
            argv.insert(argv.end(), args.begin(), args.end());
            return runProgram(run, argv, root, lines, {}, true);
        };
        std::vector<std::string> lines;
        f.gitAvailable = git({"--version"}, lines) == 0;
        if (!f.gitAvailable)
            return f;
        lines.clear();
        if (git({"remote", "get-url", "origin"}, lines) == 0 && !lines.empty())
            f.originPinned = update::originMatchesRepo(lines[0]);
        lines.clear();
        if (git({"status", "--porcelain", "--untracked-files=no"}, lines) == 0)
        {
            std::string all;
            for (const std::string &l : lines)
                all += l + "\n";
            f.gitClean = update::gitStatusClean(all);
        }
        lines.clear();
        if (git({"rev-parse", "--abbrev-ref", "HEAD"}, lines) == 0 && !lines.empty() && lines[0] != "HEAD")
            f.branch = lines[0];
        return f;
    }

    Outcome apply(const Request &request, const Events &events)
    {
        // a failed or stopped update leaves no staging folder behind (its unpacked copy is a download, nothing of the player's)
        struct Tidy
        {
            const Outcome &out;
            fs::path folder;
            ~Tidy()
            {
                std::error_code ec;
                if (!out.ok && core::endsWith(folder.filename().string(), ".update"))
                    fs::remove_all(folder, ec);
            }
        };
        Run run;
        run.request = &request;
        run.events = &events;
        const Texts &t = request.texts;
        const fs::path &root = request.root;
        run.out.from = request.installedVersion;
        run.out.to = request.release.fromMain ? request.release.commit.substr(0, 7) : request.release.version.text;

        run.stage("check", t.check);
        if (!request.toolchainOk)
        {
            run.fail("update_no_toolchain", "the build tools are missing: the doctor's compiler check failed");
            return run.out;
        }
        if (request.method.method == update::Method::Unsupported)
        {
            run.fail("update_blocked", "this install cannot be updated from here (reason " + std::to_string(int(request.method.why)) + ")");
            return run.out;
        }
        const std::string ref = request.release.fromMain ? request.release.commit : request.release.tag;

        // ---- a git checkout: fast-forward it ----
        if (request.method.method == update::Method::Git)
        {
            run.stage("git", t.git);
            const auto steps = update::gitSteps(request.channel, ref);
            if (steps.empty())
            {
                run.fail("update_unsafe", "the release name is not a plain tag name");
                return run.out;
            }
            for (const auto &step : steps)
            {
                std::vector<std::string> argv = {"git", "-C", pathText(root)};
                argv.insert(argv.end(), step.begin(), step.end());
                std::vector<std::string> lines;
                const int code = runProgram(run, argv, root, lines, {}, true);
                if (run.cancelled())
                {
                    run.out.cancelled = true;
                    run.fail("cancelled", "stopped");
                    return run.out;
                }
                if (code != 0)
                {
                    run.fail("update_git", "git " + step[0] + " failed (" + std::to_string(code) + "): " + tail(lines));
                    return run.out;
                }
            }
            run.out.ok = run.out.handoff = true;
            run.stage("restart", t.restart);
            return run.out;
        }

        // ---- the tarball ----
        std::error_code ec;
        if (const fs::space_info space = fs::space(root.parent_path(), ec); !ec && space.available < kNeedFree)
        {
            run.fail("disk_full", "less than 600 MB free next to the install");
            return run.out;
        }
        const fs::path staging = update::stagingDir(root), prev = update::prevDir(root);
        Tidy tidy{run.out, staging};
        if (!core::endsWith(staging.filename().string(), ".update") || !core::endsWith(prev.filename().string(), ".prev"))
        {
            run.fail("update_unsafe", "the install folder has no usable name");
            return run.out;
        }
        fs::remove_all(staging, ec);
        fs::create_directories(staging / "tree", ec);
        if (ec)
        {
            run.fail("update_swap", "cannot make " + pathText(staging) + ": " + ec.message());
            return run.out;
        }
        const fs::path tarball = staging / "source.tar.gz";

        // the hash the release lists: its notes, else its .sha256 asset (a tiny download of its own)
        run.stage("download", t.download);
        std::string expected = update::hashFromNotes(request.release.rawNotes);
        if (expected.empty() && !request.release.fromMain)
            if (const update::Asset *side = update::sidecarAsset(request.release))
            {
                const fs::path file = staging / "source.sha256";
                if (!download(run, side->url, file, "checksum"))
                    return run.out;
                expected = update::hashFromSidecar(core::readFile(file));
                if (expected.empty())
                    run.say("the .sha256 asset holds no SHA-256");
            }
        if (expected.empty() && !request.allowUnverified)
        {
            run.fail("update_unverified", "the release lists no SHA-256 and the download was not confirmed without one");
            return run.out;
        }

        const std::string url = update::tarballUrl(ref);
        if (url.empty())
        {
            run.fail("update_unsafe", "the release name is not a plain tag name");
            return run.out;
        }
        if (!download(run, url, tarball, "download"))
            return run.out;

        run.stage("verify", t.verify);
        std::string actual;
        if (!update::sha256File(tarball, actual))
        {
            run.fail("update_download", "the download cannot be read back");
            return run.out;
        }
        run.say("sha256 " + actual);
        switch (update::checkHash(expected, actual))
        {
        case update::HashCheck::Match: run.say("the SHA-256 matches the release's"); break;
        case update::HashCheck::Unlisted: run.say("the release lists no SHA-256: installing unverified, as the player confirmed"); break;
        case update::HashCheck::Mismatch:
            fs::remove_all(staging, ec);
            run.fail("update_hash_mismatch", "the download's SHA-256 is " + actual + ", the release says " + expected);
            return run.out;
        }

        run.stage("unpack", t.unpack);
        {
            std::vector<std::string> lines;
            if (runProgram(run, {"tar", "-tzf", pathText(tarball)}, staging, lines) != 0)
            {
                if (run.cancelled())
                {
                    run.out.cancelled = true;
                    run.fail("cancelled", "stopped");
                    return run.out;
                }
                run.fail("update_unsafe", "the download is not a readable archive: " + tail(lines));
                return run.out;
            }
            const update::TarCheck check = update::checkTarEntries(lines);
            if (!check.ok)
            {
                fs::remove_all(staging, ec);
                run.fail("update_unsafe", "the archive is not safe to unpack: " + check.problem);
                return run.out;
            }
            std::vector<std::string> unpackLines;
            if (runProgram(run, {"tar", "-xzf", pathText(tarball), "-C", pathText(staging / "tree"), "--no-same-owner"}, staging, unpackLines) != 0)
            {
                if (run.cancelled())
                {
                    run.out.cancelled = true;
                    run.fail("cancelled", "stopped");
                    return run.out;
                }
                run.fail("update_unsafe", "the archive did not unpack: " + tail(unpackLines));
                return run.out;
            }
            const fs::path tree = staging / "tree" / check.root;
            const update::Version expectVersion = request.release.fromMain ? update::Version{} : request.release.version;
            if (const std::string problem = update::checkStaged(tree, expectVersion); !problem.empty())
            {
                fs::remove_all(staging, ec);
                run.fail("update_unsafe", problem);
                return run.out;
            }
            // the commit this source is: GitHub names the folder <owner>-<repo>-<short sha>
            std::string commit = update::commitFromRootFolder(check.root);
            if (commit.empty() && request.release.fromMain)
                commit = request.release.commit.substr(0, 7);
            if (!commit.empty())
            {
                std::ofstream c(tree / update::kCommitFile, std::ios::binary | std::ios::trunc);
                c << commit << "\n";
            }

            // ---- the swap ----
            run.stage("swap", t.swap);
            const update::Plan plan = update::planSwap(root, tree);
            if (!plan.ok)
            {
                fs::remove_all(staging, ec);
                run.fail("update_swap", plan.error);
                return run.out;
            }
            for (const std::string &s : plan.skippedNew)
                run.say("not installed (it is yours, or generated): " + s);
            if (run.cancelled())
            {
                run.out.cancelled = true;
                run.fail("cancelled", "stopped");
                return run.out;
            }
            fs::remove_all(prev, ec); // the version before the last update: no longer needed
            std::string error;
            if (!update::applySwap(plan, root, tree, prev, request.installedVersion, run.out.to, error))
            {
                run.fail("update_swap", error);
                return run.out;
            }
            fs::remove_all(staging, ec);
            run.out.prev = prev;
        }
        run.out.ok = run.out.handoff = true;
        run.stage("restart", t.restart);
        return run.out;
    }
}
