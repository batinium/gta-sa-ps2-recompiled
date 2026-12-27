// Updating from GitHub (docs/LAUNCHER.md, "Updating from GitHub"): the part that needs a process and a thread. The rules are
// src/util/update_apply.h; the work (download, hash, unpack, swap, git) is tasks_update_job.cpp; this connects them to the
// App: the install's facts when the panel opens, the update as the task "self_update", the hand-off to
// tools/update_handoff.py (which rebuilds the launcher after it closes), and the rollback. Desktop only (a phone's launcher has
// tasks_phone.cpp's empty versions of these).
#include "tasks.h"
#include "tasks_internal.h"

#include "core/i18n.h"
#include "os.h"
#include "platform/platform.h"
#include "system.h"
#include "util/env.h"
#include "util/playtime_lock.h"

#include <chrono>
#include <fstream>

namespace fs = std::filesystem;

namespace launcher
{
    namespace
    {
        // what the launcher is, for the helper to start again: the .app on a Mac, else the program
        fs::path launcherTarget()
        {
            fs::path exe = exePath();
            for (fs::path p = exe; !p.empty() && p != p.parent_path(); p = p.parent_path())
                if (p.extension() == ".app")
                    return p;
            return exe;
        }

        bool appImage() { return sa_env::is1("SA_SYNC_INCREMENTAL"); } // tools/appimage/AppRun sets it

        fs::path noteFile(const App &app) { return app.gameBuild() / "update_result.json"; }
    }

    void App::openUpdatePanel()
    {
        updatePanelOpen = true;
        updateUnverifiedOk = false;
        if (m_updateJob || busy())
            return; // a job is running: the facts of the last time stay
        updateFactsReady = false;
        updateFactsRunning = true;
        m_updateJob = std::make_unique<UpdateJob>();
        m_updateJob->mode = UpdateJob::Mode::Facts;
        UpdateJob *job = m_updateJob.get();
        const fs::path where = root;
        // an AppImage's source is a copy in the data home (root), which an update may replace like any other
        const bool bundled = !bundledSource.empty() && !appImage();
        job->thread = std::thread([job, where, bundled] {
            updatejob::Events events;
            job->facts = updatejob::gatherFacts(where, bundled, events);
            job->done = true;
            Process::wakeUi();
        });
    }

    void App::startUpdateApply()
    {
        if (busy() || m_updateJob || gameRunning || !updateAvailable() || !updateFactsReady || root.empty())
            return;
        if (updateMethod.method == update::Method::Unsupported || !updateToolchainOk())
            return;
        if (updateMethod.method != update::Method::Git && updateHashState() == UpdateHash::Unlisted && !updateUnverifiedOk)
            return;
        updatePanelOpen = false;

        updatejob::Request request;
        request.root = root;
        request.playerPaths = {build, paths.home, savesFolder(), modsFolder()};
        if (const auto home = sa_home::defaultHome(); !home.empty())
            request.playerPaths.push_back(home / "metadata");
        for (const auto &title : core::kTitles)
        {
            request.playerPaths.push_back(titleBuild(title));
            if (core::kGame.dataFolder)
                request.playerPaths.push_back(titleData(title));
        }
        request.channel = updateChannelValue();
        request.release = updateResult.release;
        request.facts = updateFacts;
        request.method = updateMethod;
        request.projectId = core::kGame.id;
        request.projectRepo = core::kGame.updateRepo ? core::kGame.updateRepo
                                                    : std::string(update::kRepoOwner) + "/" + update::kRepoName;
        request.installedVersion = installedVersionText();
        request.toolchainOk = updateToolchainOk();
        request.allowUnverified = updateUnverifiedOk;
        request.texts = {tr("Checking this copy"), tr("Updating with git"), tr("Downloading the new source"), tr("Checking the download"),
                         tr("Unpacking"), tr("Replacing the source (your data stays)"), tr("Restarting to rebuild the launcher")};

        task = std::make_unique<Task>();
        task->kind = "self_update";
        task->title = tr("Updating");
        task->startTime = m_now;
        openTaskLog(*task, "(in the launcher) update " + std::string(update::channelText(request.channel)) + " " + request.release.tag +
                               (updateMethod.method == update::Method::Git ? " with git" : " from the tarball"),
                    {});
        keepAwake(true);

        m_updateJob = std::make_unique<UpdateJob>();
        m_updateJob->mode = UpdateJob::Mode::Apply;
        UpdateJob *job = m_updateJob.get();
        job->thread = std::thread([job, request] {
            updatejob::Events events;
            events.eventPrefix = core::kGame.eventPrefix;
            events.cancel = &job->cancel;
            events.line = [job](const std::string &line) {
                {
                    std::lock_guard<std::mutex> guard(job->lock);
                    job->lines.push_back(line);
                }
                Process::wakeUi();
            };
            job->outcome = updatejob::apply(request, events);
            job->done = true;
            Process::wakeUi();
        });
    }

    void App::pollUpdateJob()
    {
        if (!m_updateJob)
            return;
        const bool finished = m_updateJob->done.load(); // everything printed before the end is in the queue by now
        std::deque<std::string> lines;
        {
            std::lock_guard<std::mutex> guard(m_updateJob->lock);
            lines.swap(m_updateJob->lines);
        }
        if (m_updateJob->mode == UpdateJob::Mode::Apply && task)
            for (const std::string &l : lines)
                handleLine(*task, l);
        if (!finished)
            return;

        if (m_updateJob->mode == UpdateJob::Mode::Facts)
        {
            updateFacts = m_updateJob->facts;
            updateMethod = update::chooseMethod(updateFacts, updateChannelValue());
            updateFactsReady = true;
            updateFactsRunning = false;
            m_updateJob.reset();
            return;
        }

        const updatejob::Outcome out = m_updateJob->outcome;
        m_updateJob.reset(); // joins the thread
        if (!task)
            return;
        task->exitCode = out.ok ? 0 : 1;
        if (out.cancelled)
        {
            task->cancelled = true;
            task->errorCode.clear();
            task->errorMessage.clear();
        }
        bool restart = false;
        if (out.ok && out.handoff)
        {
            std::string error;
            if (spawnUpdateHandoff(error))
            {
                restart = true;
                updateResult = update::Result(); // done: no banner for the release that is now installed
                updateStatus = tr("Updated. The launcher restarts to rebuild itself.");
            }
            else
            {
                task->exitCode = 1;
                task->errorCode = "update_handoff";
                task->errorMessage = error;
            }
        }
        finishTask(*task);
        if (restart)
            platform::window.quitRequested = true; // the helper waits for this process to end, then builds and starts the new launcher
    }

    bool App::spawnUpdateHandoff(std::string &error)
    {
        if (python.empty())
        {
            error = "no Python to run the hand-off";
            return false;
        }
        std::vector<std::string> argv = python;
        argv.insert(argv.end(), {"-I", "-X", "utf8", toolPath(root, "update_handoff.py"), "--pid", std::to_string(processId()), "--root", pathText(root), "--exe",
                                 pathText(appImage() ? root / core::kGame.launcher : launcherTarget()), "--note", pathText(noteFile(*this)), "--build", toolPath(root, "build.py")});
        if (appImage()) // the image's launcher is read-only: the new one is built into the source, the old one is the way back
            argv.insert(argv.end(), {"--fallback", pathText(launcherTarget())});
        static std::unique_ptr<Process> helper; // outlives this launcher on purpose: it waits for it to end
        helper = std::make_unique<Process>();
        Process::Options options;
        options.cwd = root;
        options.killOnClose = false;
        options.outputFile = noteFile(*this).parent_path() / "update_handoff.log"; // not a pipe: it breaks when this launcher closes, and an older version's helper (Go back) ends with it
        options.env = {{"PYTHONUTF8", "1"}, {"PYTHONIOENCODING", "utf-8"}};
        for (const auto &kv : homeEnv())
            options.env.push_back(kv);
        std::error_code ec;
        fs::remove(noteFile(*this), ec);
        if (!helper->start(argv, options, error))
        {
            helper.reset();
            return false;
        }
        if (task && task->logFile)
            task->logFile->event("the hand-off helper runs: it rebuilds the launcher when this one has closed");
        return true;
    }

    void App::readUpdateNote()
    {
        std::error_code ec;
        // an update cut off half way (the launcher closed, the power went): the journal says "swapping". The program is still the
        // old one, so putting the old source back makes the install whole again
        const auto cacheDir = update::updateCacheDir(root);
        if (!root.empty() && update::journalState(update::prevDir(root)) == "swapping" && update::prepareUpdateCache(cacheDir))
        {
            const sa_util::playtime::MetadataLock lock(cacheDir);
            std::string error;
            const auto prev = update::prevDir(root);
            if (lock && update::journalState(prev) == "swapping" && update::rollbackSwap(root, prev, error))
            {
                updateNoteOk = false;
                updateNote = tr("An update was interrupted. The previous version is back.");
                say(updateNote);
            }
        }
        const fs::path file = noteFile(*this);
        if (!fs::is_regular_file(file, ec))
            return;
        bool ok = false;
        const Json j = Json::parse(readFile(file), &ok);
        fs::remove(file, ec);
        if (!ok || !j.isObject())
            return;
        updateNoteOk = j["ok"].boolean(true);
        if (updateNoteOk)
            updateNote = trf("Now on version {0}. Use \"Update the build\" on Home.", {installedVersionText()});
        else if (j["stage"].str() == "recovery")
            updateNote = tr("The update failed. Recovery is incomplete. Check the update log before trying again.");
        else if (j["stage"].str() == "wait")
            updateNote = tr("Close the launcher and run start.sh (start-windows.bat on Windows).");
        else
            updateNote = tr("The new version didn't build, so the previous one is back.");
        say(updateNote);
    }

    bool App::updatePrevExists() const
    {
        std::error_code ec;
        return !root.empty() && fs::exists(update::prevDir(root) / update::kJournalFile, ec);
    }

    std::string App::updatePrevVersion() const { return updatePrevExists() ? update::journalFromVersion(update::prevDir(root)) : std::string(); }

    void App::rollbackUpdate()
    {
        if (busy() || m_updateJob || gameRunning || !updatePrevExists())
            return;
        std::string error;
        const auto cacheDir = update::updateCacheDir(root);
        if (!update::prepareUpdateCache(cacheDir))
            return;
        const sa_util::playtime::MetadataLock lock(cacheDir);
        if (!lock)
        {
            say(trf("Couldn't go back: {0}", {"another update may be in progress"}));
            return;
        }
        if (!update::rollbackSwap(root, update::prevDir(root), error))
        {
            say(trf("Couldn't go back: {0}", {error}));
            return;
        }
        // the launcher that runs was built from the source that just went away: the helper builds it again from the old one
        if (!spawnUpdateHandoff(error))
        {
            say(tr("Close the launcher and run start.sh (start-windows.bat on Windows)."));
            return;
        }
        updateResult = update::Result();
        platform::window.quitRequested = true;
    }

    void App::removeUpdatePrev()
    {
        const fs::path prev = update::prevDir(root);
        std::error_code ec;
        if (root.empty() || prev.filename().string().size() <= 5 || prev.extension() != ".prev")
            return;
        const auto cacheDir = update::updateCacheDir(root);
        if (!update::prepareUpdateCache(cacheDir))
            return;
        const sa_util::playtime::MetadataLock lock(cacheDir);
        if (lock && update::ownedPreviousSwap(prev))
            fs::remove_all(prev, ec);
    }
}
