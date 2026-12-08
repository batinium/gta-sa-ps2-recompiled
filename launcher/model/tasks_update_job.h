// The self-update's work, off the UI thread (docs/LAUNCHER.md, "Updating from GitHub"). The decisions live in
// src/util/update_apply.h; this runs them: curl for the download, tar for the unpacking, git for a checkout's fast-forward,
// then the swap. It prints the same "@sa {...}" event lines the Python tools print, so the task screen (stages, progress,
// error, result) needs nothing new. Desktop only (tasks_update.cpp is not in the phone set).
//
// Nothing here is translated: the caller hands in the stage titles, and an error is a code (model/tasks_core.cpp's table
// has the words) plus a detail line for the log.
#pragma once

#include "../../src/util/update_apply.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>

namespace launcher::updatejob
{
    struct Texts
    {
        std::string check, git, download, verify, unpack, swap, restart;
    };

    struct Request
    {
        std::filesystem::path root;       // the install: the source tree (a clone, or a tarball's)
        update::Channel channel = update::Channel::Releases;
        update::Release release;          // what the check found
        update::InstallFacts facts;       // gatherFacts' answer
        update::MethodChoice method;      // chooseMethod's answer
        std::string installedVersion;     // VERSION's first line
        bool toolchainOk = true;          // the doctor's compiler check: no compiler, no update
        bool allowUnverified = false;     // the player agreed to install a download the release lists no hash for
        Texts texts;
    };

    struct Events
    {
        std::function<void(const std::string &)> line; // one printed line (an "@sa {...}" event or plain text); any thread
        const std::atomic<bool> *cancel = nullptr;     // set: stop and kill what runs
    };

    struct Outcome
    {
        bool ok = false;
        bool handoff = false;      // the source is new: the launcher must close so tools/update_handoff.py can rebuild it
        bool cancelled = false;
        std::string code;          // an error code for the task's table ("update_hash_mismatch")
        std::string message;       // a detail line, English, for the log
        std::string from, to;      // versions (or commits) before and after
        std::filesystem::path prev; // where the old source waits (tarball path only)
    };

    // what the install allows (git, writable, origin): cheap, runs `git` a few times
    update::InstallFacts gatherFacts(const std::filesystem::path &root, bool bundledApp, const Events &events);
    // the whole update; blocks until done (run it on a thread)
    Outcome apply(const Request &request, const Events &events);
}
