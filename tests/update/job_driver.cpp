// Runs launcher/model/tasks_update_job.cpp (the self-update's work) without the launcher: tools/update_job_check.py starts it
// against a loopback server that plays GitHub (SA_UPDATE_API) and a temp install. Prints the event lines, then one line
// "OUTCOME {json}".
//   job_driver --root DIR --tag v0.2.0 --release-json FILE [--installed 0.1.0] [--allow-unverified] [--channel main]
//              [--method auto|tarball|git] [--facts]      --facts: print gatherFacts + chooseMethod and stop
#include "model/tasks_update_job.h"

#include "platform/touch/touch_json.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <cstdlib>

#ifndef _WIN32
namespace launcher
{
    void closeInheritedFdsOnExec() {}                                  // the launcher's own helpers (system_*.cpp), not needed here
    std::string lastErrorText(unsigned long code) { return std::to_string(code); }
}
#endif

namespace J = touch::json;

int main(int argc, char **argv)
{
    namespace u = launcher::updatejob;
    u::Request req;
    req.projectId = "sa";
    req.projectRepo = std::string(update::kRepoOwner) + "/" + update::kRepoName;
    std::string releaseFile, method = "auto", tag;
    bool factsOnly = false, restoreInterrupted = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--root-only-check")
        {
            const auto rootOnly = std::filesystem::current_path().root_path();
            return update::stagingDir(rootOnly).empty() && update::prevDir(rootOnly).empty() &&
                   update::updateCacheDir(rootOnly).empty() ? 0 : 1;
        }
        if (a == "--root")
            req.root = next();
        else if (a == "--player-path")
            req.playerPaths.emplace_back(next());
        else if (a == "--tag")
            tag = next();
        else if (a == "--release-json")
            releaseFile = next();
        else if (a == "--installed")
            req.installedVersion = next();
        else if (a == "--allow-unverified")
            req.allowUnverified = true;
        else if (a == "--channel")
            req.channel = update::channelFromText(next());
        else if (a == "--method")
            method = next();
        else if (a == "--approved-full")
        {
            req.approvedSource.emplace();
            auto &full = req.approvedSource->full;
            full.url = next();
            full.sha256 = next();
            full.bytes = std::stoull(next());
        }
        else if (a == "--approved-delta" && req.approvedSource)
        {
            req.approvedSource->delta.emplace();
            auto &delta = *req.approvedSource->delta;
            delta.patch.url = next();
            delta.patch.sha256 = next();
            delta.patch.bytes = std::stoull(next());
            delta.baseArchive = next();
            delta.baseSha256 = next();
            delta.baseBytes = std::stoull(next());
        }
        else if (a == "--restore-interrupted")
            restoreInterrupted = true;
        else if (a == "--facts")
            factsOnly = true;
    }
    if (restoreInterrupted)
    {
        std::string error;
        const auto prev = update::prevDir(req.root);
        if (update::journalState(prev) == "swapping" && update::rollbackSwap(req.root, prev, error))
            return 0;
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (req.installedVersion.empty())
        req.installedVersion = "0.1.0";
    u::Events events;
    events.line = [](const std::string &l) { std::printf("%s\n", l.c_str()); std::fflush(stdout); };

    req.facts = u::gatherFacts(req.root, false, events);
    req.method = update::chooseMethod(req.facts, req.channel);
    if (factsOnly)
    {
        std::printf("FACTS git=%d available=%d clean=%d pinned=%d writable=%d branch=%s method=%d why=%d\n", req.facts.isGit, req.facts.gitAvailable,
                    req.facts.gitClean, req.facts.originPinned, req.facts.writable, req.facts.branch.c_str(), int(req.method.method), int(req.method.why));
        return 0;
    }
    if (method == "tarball")
        req.method = {update::Method::Tarball, update::Why::None};
    else if (method == "git")
        req.method = {update::Method::Git, update::Why::None}; // a test against a local repository: the pin is not what is tested

    std::ifstream in(releaseFile, std::ios::binary);
    const std::string body((std::istreambuf_iterator<char>(in)), {});
    update::Result r = req.channel == update::Channel::Main ? update::evaluateMain(200, body, "") : update::evaluate(200, body, update::parseVersion(req.installedVersion), false);
    if (std::getenv("JOB_TRANSITION"))
        r = update::transitionResult(200, body, update::parseVersion(req.installedVersion), false, "macos-arm64");
    if (r.outcome != update::Outcome::Available)
    {
        std::printf("OUTCOME {\"ok\":false,\"code\":\"test_not_available\",\"message\":\"%s\"}\n", r.message.c_str());
        return 2;
    }
    req.release = r.release;
    req.toolchainOk = std::getenv("JOB_NO_TOOLCHAIN") == nullptr;
    req.texts = {"Checking", "Updating with git", "Downloading", "Verifying", "Unpacking", "Replacing the source", "Restarting"};
    const u::Outcome out = u::apply(req, events);
    J::Value v = J::Value::makeObject();
    v.set("ok", J::Value::makeBool(out.ok));
    v.set("handoff", J::Value::makeBool(out.handoff));
    v.set("cancelled", J::Value::makeBool(out.cancelled));
    v.set("code", J::Value::makeString(out.code));
    v.set("message", J::Value::makeString(out.message));
    v.set("from", J::Value::makeString(out.from));
    v.set("to", J::Value::makeString(out.to));
    v.set("prev", J::Value::makeString(out.prev.string()));
    std::string one;
    bool lineStart = false;
    for (const char c : J::write(v))
    {
        if (c == '\n')
            lineStart = true;
        else if (!(lineStart && c == ' '))
            one += c, lineStart = false;
    }
    std::printf("OUTCOME %s\n", one.c_str());
    return out.ok ? 0 : 1;
}
