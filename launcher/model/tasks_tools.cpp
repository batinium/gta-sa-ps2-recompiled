// The Python tools the launcher runs (tools/*.py): the interpreter, the argument lists of every button's command, and
// the doctor check. Desktop only (Caps::runsTools): a phone cannot spawn a process, and its launcher has none of these.
// The result of a run is read in tasks_core.cpp (App::update, handleLine, finishTask).
#include "tasks.h"
#include "tasks_internal.h"
#include "util/env.h" // sa_env::isSet: the one parser (docs/HELPERS.md)

#include "core/i18n.h"
#include "os.h"
#include "system.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <cstdlib>

namespace fs = std::filesystem;

namespace launcher
{
    namespace
    {
        // what the launcher runs
        constexpr const char *kTools[] = {"doctor.py", "build.py", "toolchain.py", "recompile.py", "sa_disc.py",
                                          "vu1_recomp.py", "backup.py", "report.py", "mods.py", "build_dir.py",
                                          "rip_disc.py", "android.py", "sa_paths.py", "phone.py", "prepare.py",
                                          "bugreport.py", "ios.py"};

        std::string findOnPath(const char *name)
        {
#ifdef _WIN32
            wchar_t buffer[MAX_PATH * 2];
            const DWORD n = SearchPathW(nullptr, widen(name).c_str(), nullptr, DWORD(std::size(buffer)), buffer, nullptr);
            if (n == 0 || n >= std::size(buffer))
                return {};
            return narrow(buffer);
#else
            const char *path = std::getenv("PATH");
            std::string_view rest = path ? path : "/usr/local/bin:/usr/bin:/bin";
            while (!rest.empty())
            {
                const size_t colon = rest.find(':');
                const std::string_view dir = rest.substr(0, colon);
                rest = colon == std::string_view::npos ? std::string_view() : rest.substr(colon + 1);
                if (dir.empty())
                    continue;
                const fs::path candidate = pathFrom(std::string(dir)) / name;
                std::error_code ec;
                if (fs::is_regular_file(candidate, ec) &&
                    (fs::status(candidate, ec).permissions() & fs::perms::others_exec) != fs::perms::none)
                    return pathText(candidate);
            }
            return {};
#endif
        }

    }

#if defined(__APPLE__)
    // Apple's Command Line Tools (or Xcode) are installed: xcode-select knows a developer folder
    bool macCommandLineTools()
    {
        Process p;
        Process::Options options;
        std::string ignored;
        if (!p.start({"/usr/bin/xcode-select", "-p"}, options, ignored))
            return false;
        return p.wait() == 0;
    }
#endif

    void App::checkToolScripts()
    {
        // the scripts every button runs: all there, or the folder doesn't match this launcher
        {
            std::string missing;
            int count = 0;
            for (const char *tool : kTools)
                if (!fs::is_regular_file(root / "tools" / tool))
                {
                    missing += std::string(count ? ", " : "") + tool;
                    ++count;
                }
            if (count)
                toolsProblem = trf("Files are missing from {0} ({1}). Update the folder or build the launcher again.",
                                   {os::kTools, missing});
        }
    }

    bool App::findPython(std::string &error)
    {
        // the computer's Python 3, tried in turn (Windows: a py.exe can exist with no Python behind it, and the
        // Microsoft Store's python.exe stub only opens the Store)
        std::vector<std::vector<std::string>> candidates;
#ifdef _WIN32
        if (std::string exe = findOnPath("python.exe"); !exe.empty() && exe.find("WindowsApps") == std::string::npos)
            candidates.push_back({exe});
        if (std::string py = findOnPath("py.exe"); !py.empty())
            candidates.push_back({py, "-3"});
#else
#if defined(__APPLE__)
        // without Apple's Command Line Tools /usr/bin/python3 is a stub that opens their installer: ask for them first
        if (!macCommandLineTools())
        {
            error = tr("Run xcode-select --install to get Apple's Command Line Tools, then restart the launcher.");
            return false;
        }
#endif
        for (const char *name : {"python3", "python"})
            if (std::string exe = findOnPath(name); !exe.empty())
                candidates.push_back({exe});
#if defined(__APPLE__)
        // an app started from Finder gets a short PATH: the usual places too
        for (const char *exe : {"/opt/homebrew/bin/python3", "/usr/local/bin/python3", "/usr/bin/python3"})
            if (fs::is_regular_file(exe))
                candidates.push_back({exe});
#endif
#endif
        for (const auto &candidate : candidates)
        {
            std::vector<std::string> argv = candidate;
            argv.insert(argv.end(), {"-I", "-c", "import sys; print(sys.version_info >= (3, 8))"});
            Process probe;
            Process::Options options;
            std::string ignored;
            if (!probe.start(argv, options, ignored))
                continue;
            probe.wait();
            const auto lines = probe.takeLines();
            if (probe.exitCode() == 0 && !lines.empty() && lines.back() == "True")
            {
                python = candidate;
                break;
            }
        }
        if (python.empty())
        {
            error = os::kWindows ? tr("Python 3 wasn't found. Install Python from python.org and tick \"Add python.exe to PATH\".")
                    : os::kMac   ? tr("Python 3 wasn't found. Install Apple's Command Line Tools (xcode-select --install).")
                                 : tr("Python 3 wasn't found. Install your distribution's python3 package (Python 3.8 or newer).");
            return false;
        }
        pythonText = python[0];
        return true;
    }

    bool App::syncBundledSource(std::string &error)
    {
        if (bundledSource.empty())
            return true;
        // the app's source copied to <data home>/source when it changed (an update): the tools run there and the
        // CMake trees keep one source path wherever the app is moved
        Process sync;
        Process::Options options;
        options.env = homeEnv();
        options.env.push_back({"SA_HOME", pathText(paths.home)});
        std::vector<std::string> argv = python;
        argv.insert(argv.end(), {"-I", "-B", pathText(bundledSource / "tools" / "sa_paths.py"), "sync-source",
                                 pathText(bundledSource)});
        std::string ignored;
        if (!sync.start(argv, options, ignored) || sync.wait() != 0)
        {
            error = trf("Couldn't copy the game's source into {0}. Is the drive full?", {pathText(paths.source)});
            return false;
        }
        root = paths.source;
        return true;
    }

    void App::refresh()
    {
        if (m_doctor)
            return;
        if (!caps().runsTools) // no tools, no check: nothing to wait for
        {
            doctor = Json();
            doctorDone = true;
            doctorCached = doctorRunning = false;
            return;
        }
        if (!toolsProblem.empty()) // the scripts aren't there: nothing to run, say why
        {
            doctor = Json();
            doctorError = toolsProblem;
            doctorDone = true;
            return;
        }
        std::vector<std::string> argv = python;
        argv.insert(argv.end(), {"-I", toolPath(root, "doctor.py"), "--json"});
        if (disc.ok && !iso.empty())
            argv.insert(argv.end(), {"--iso", pathText(iso)});
        Process::Options options;
        options.cwd = root;
        options.env = {{"PYTHONUTF8", "1"}, {"PYTHONIOENCODING", "utf-8"}};
        for (const auto &kv : homeEnv())
            options.env.push_back(kv);
        m_doctor = std::make_unique<Process>();
        m_doctorOut.clear();
        std::string error;
        if (!m_doctor->start(argv, options, error))
        {
            doctorError = error;
            m_doctor.reset();
            return;
        }
        doctorRunning = true;
    }

    void App::runTool(const std::string &kind, const std::string &title, const std::vector<std::string> &args)
    {
        if (busy() || !caps().runsTools)
            return;
        task = std::make_unique<Task>();
        task->kind = kind;
        task->title = title;
        task->startTime = m_now;
        std::vector<std::string> argv = python;
        argv.push_back("-I");
        argv.insert(argv.end(), args.begin(), args.end());
        Process::Options options;
        options.cwd = root;
        options.env = {{"SA_PROGRESS", "json"}, {"PYTHONUTF8", "1"}, {"PYTHONIOENCODING", "utf-8"}, {"PYTHONUNBUFFERED", "1"}};
        for (const auto &kv : homeEnv())
            options.env.push_back(kv);
        // the Android build's Vulkan shaders: the glslang tools/shader_tools.py built for this project, when there is one
        if (kind.rfind("android", 0) == 0 && !std::getenv("SA_GLSLANG"))
        {
            const fs::path glslang = build / "build-tools" / "shader-tools" / "build" / "bin" / (os::kWindows ? "glslang.exe" : "glslang");
            std::error_code ec;
            if (fs::is_regular_file(glslang, ec))
                options.env.push_back({"SA_GLSLANG", pathText(glslang)});
        }
        // [sa] the player fetched NVIDIA's Streamline SDK (Get DLSS files): the build adds the Vulkan renderer and DLSS
        // (model/graphics.h buildEnv; the default renderer stays D3D11). A value in the launcher's own environment wins.
        if (kind == "build")
            for (const auto &kv : graphics::buildEnv(root, os::kWindows))
                if (!sa_env::isSet(kv.first.c_str()))
                    options.env.push_back(kv);
        std::vector<std::string> envKeys;
        for (const auto &kv : options.env)
            envKeys.push_back(kv.first);
        openTaskLog(*task, tasklog::homeAsTilde(tasklog::commandText(argv)), envKeys);
        task->process = std::make_unique<Process>();
        std::string error;
        if (!task->process->start(argv, options, error))
        {
            task->process.reset();
            task->errorCode = "python_failed";
            task->errorMessage = error;
            finishTask(*task);
        }
    }

    // any script as a task, to see what the task log does with a failure (tools/launcher_tasklog_check.py)
    void App::startTaskTest(const std::string &script, const std::string &kind)
    {
        runTool(kind, "Task log test", {script});
    }

    // the whole pipeline (README "Build and run"): build.py checks the disc, extracts SLUS_209.46 and the overlays,
    // recompiles them to the generated code (with the VU1 microcode) when it isn't current, then builds the game -
    // ThinLTO unless another optimisation was chosen in Settings
    // the one button: tools/prepare.py sets up the data home, checks the disc, the build tools (installing them where
    // the system allows: Apple's installer, the Linux password prompt), recompiles and builds - one build type, the
    // optimised one (ThinLTO). Resumable: each step skips what is done.
    void App::startBuild() { startPrepare(false); }

    // Get DLSS files (Settings > Graphics, Setup's DLSS row): NVIDIA's Streamline SDK as tools/deps.py streamline fetches it
    // (size and SHA-256 checked; an archive already in deps-nvidia/download is used), then its 4 DLLs next to the game
    void App::startDlssGet()
    {
        runTool("dlss_get", tr("Getting the DLSS files"), graphics::fetchArgs(toolPath(root, "deps.py"), gameBuild()));
    }

    void App::startPrepare(bool android)
    {
        std::vector<std::string> args = {toolPath(root, "prepare.py"), pathText(iso), "--progress", "json"};
        if (!os::kWindows)
            args.push_back("--install-deps");
        if (android)
            args.push_back("--android");
        runTool("build", android ? tr("Preparing the game and the phone pack") : tr("Building GTA: San Andreas"), args);
        if (busy())
            keepAwake(true);
    }

    void App::startPhoneStatus()
    {
        phoneAsked = true;
        if (mobileFixture)
            return; // canned answers (tests, screenshots): no tool is asked
        std::vector<std::string> args = {toolPath(root, "phone.py"), "status", "--json"};
        if (!apkPath.empty())
            args.insert(args.end(), {"--apk", apkPath});
        runTool("phone_status", tr("Looking for the phone"), args);
    }

    void App::startApkBuild() { startAndroidBuild(false); }

    void App::startAndroidBuild(bool release)
    {
        std::vector<std::string> args = {toolPath(root, "android.py"), "build"};
        if (release)
            args.push_back("--release");
        args.insert(args.end(), {"--progress", "json"});
        runTool(release ? "android_release" : "android_apk", release ? tr("Building the release APK") : tr("Building the Android app"), args);
        if (busy())
            keepAwake(true);
    }

    // ---- the guided flow's commands (tools/android.py doctor / licences / setup / keygen / key-backup, tools/phone.py) ----
    void App::startAndroidDoctor()
    {
        mobileDoctorAsked = true;
        runTool("android_doctor", tr("Checking this computer for Android"), {toolPath(root, "android.py"), "doctor", "--json"});
    }

    // the tools stop with `licences_pending` until the person has accepted: the button that says so passes --accept-licences
    void App::startAndroidLicences() { startAndroidSetup(true); }

    void App::startAndroidSetup(bool acceptLicences)
    {
        std::vector<std::string> args = {toolPath(root, "android.py"), "setup", "--json", "--progress", "json"};
        if (acceptLicences)
            args.push_back("--accept-licences");
        runTool("android_setup", tr("Setting up the Android tools"), args);
        if (busy())
            keepAwake(true);
    }

    void App::startPhoneOpen()
    {
        std::vector<std::string> args = {toolPath(root, "phone.py"), "open"};
        if (!phoneChosen.empty())
            args.insert(args.end(), {"--serial", phoneChosen});
        runTool("phone_open", tr("Opening the app on the phone"), args);
    }

    void App::startPhoneSelect(const std::string &serial)
    {
        phoneChosen = serial;
        runTool("phone_select", tr("Remembering the phone"),
                {toolPath(root, "phone.py"), "select", "--platform", "android", "--id", serial, "--json"});
        if (task && task->kind == "phone_select" && task->logFile)
            task->logFile->event("device chosen: Android " + serial + " (the report and Copy log hide it)");
    }

    void App::startIosSelect(const std::string &id, const std::string &name)
    {
        iosChosen = id;
        std::vector<std::string> args = {toolPath(root, "phone.py"), "select", "--platform", "ios", "--id", id, "--json"};
        if (!name.empty())
            args.insert(args.end(), {"--name", name});
        runTool("phone_select", tr("Remembering the device"), args);
        if (task && task->kind == "phone_select" && task->logFile)
            task->logFile->event("device chosen: iOS " + id + (name.empty() ? "" : " (" + name + ")") + " (the report and Copy log hide it)");
    }

    void App::startKeyCreate()
    {
        runTool("android_key", tr("Creating your signing key"), {toolPath(root, "android.py"), "keygen", "--auto", "--json"});
    }

    void App::startKeyBackup(const fs::path &folder)
    {
        runTool("android_keybackup", tr("Backing up your signing key"),
                {toolPath(root, "android.py"), "key-backup", "--to", pathText(folder)});
    }

    void App::startSdkSetup(bool acceptLicences)
    {
        std::vector<std::string> args = {toolPath(root, "phone.py"), "setup-sdk"};
        if (acceptLicences)
            args.push_back("--accept-licenses");
        runTool("android_sdk", tr("Installing the Android build tools"), args);
    }

    void App::startPhoneInstall(bool dryRun)
    {
        std::vector<std::string> args = {toolPath(root, "phone.py"), "install"};
        if (!apkPath.empty())
            args.insert(args.end(), {"--apk", apkPath});
        if (!phoneChosen.empty())
            args.insert(args.end(), {"--serial", phoneChosen});
        if (dryRun)
            args.push_back("--dry-run");
        runTool("phone_install", tr("Installing on the phone"), args);
    }

    void App::startPhoneCopy(const fs::path &folder)
    {
        runTool("phone_copy", tr("Copying the app and the pack"), {toolPath(root, "phone.py"), "copy-to", pathText(folder)});
    }

    void App::startPhoneLog() { runTool("phone_log", tr("The phone's log"), {toolPath(root, "phone.py"), "log"}); }

    void App::startIosStatus()
    {
        iosAsked = true;
        std::vector<std::string> args = {toolPath(root, "ios.py"), "setup", "--progress", "json"};
        if (homeMode()) // the recompiled code is in the data home
            args.insert(args.end(), {"--generated", pathText(paths.generated)});
        runTool("ios_status", tr("Checking Xcode, signing and the device"), args);
    }

    void App::startIosProvision()
    {
        runTool("ios_status", tr("Creating the app's provisioning profile"),
                {toolPath(root, "ios.py"), "setup", "--provision", "--progress", "json"});
    }

    void App::startIosBuild()
    {
        std::vector<std::string> args = {toolPath(root, "ios.py"), "build", "--progress", "json"};
        if (homeMode())
            args.insert(args.end(), {"--generated", pathText(paths.generated)});
        if (!iosOpt.empty())
            args.insert(args.end(), {"--opt", iosOpt});
        runTool("ios_build", tr("Building for iPhone / iPad"), args);
        if (busy())
            keepAwake(true);
    }

    void App::startIosInstall()
    {
        std::vector<std::string> args = {toolPath(root, "ios.py"), "install", "--progress", "json"};
        if (!iosOpt.empty())
            args.insert(args.end(), {"--opt", iosOpt}); // the same build that was made
        if (!iosChosen.empty())
            args.insert(args.end(), {"--device", iosChosen});
        runTool("ios_install", tr("Installing on the iPhone / iPad"), args);
    }

    void App::startIosRun()
    {
        std::vector<std::string> args = {toolPath(root, "ios.py"), "run", "--progress", "json"};
        if (!iosChosen.empty())
            args.insert(args.end(), {"--device", iosChosen});
        runTool("ios_run", tr("Opening the game on the device"), args);
    }

    // where ios.py build puts the app (build/ios/out, or out-nolto for --opt quick): is it there?
    bool App::iosAppBuilt() const
    {
        std::error_code ec;
        return fs::is_directory(root / "build" / "ios" / (iosOpt == "quick" ? "out-nolto" : "out") / "GTASARecompiled.app", ec);
    }

    void App::startIosPushDisc()
    {
        runTool("ios_disc", tr("Copying the disc to the iPhone / iPad"),
                {toolPath(root, "ios.py"), "push-disc", pathText(iso), "--progress", "json"});
        if (busy())
            keepAwake(true);
    }

    void App::startIosLog() { runTool("ios_log", tr("The iPhone / iPad's log"), {toolPath(root, "ios.py"), "log", "--progress", "json"}); }

    void App::startMigrate(bool dryRun)
    {
        std::vector<std::string> args = {toolPath(root, "sa_paths.py"), "migrate"};
        if (dryRun)
            args.push_back("--dry-run");
        runTool(dryRun ? "home_plan" : "home_migrate", tr("Copying your data"), args);
    }

    void App::startHomeSet(const fs::path &path)
    {
        runTool("home_set", tr("Changing the data folder"), {toolPath(root, "sa_paths.py"), "set", pathText(path)});
    }

    void App::startHomeReset() { runTool("home_set", tr("Changing the data folder"), {toolPath(root, "sa_paths.py"), "reset"}); }

    void App::startCopyDisc()
    {
        runTool("home_disc", tr("Copying the disc"), {toolPath(root, "sa_paths.py"), "copy-disc", pathText(iso)});
        if (busy())
            keepAwake(true);
    }

    void App::startBugReport() { runTool("bugreport", tr("Making a report zip"), {toolPath(root, "bugreport.py")}); }

    void App::startInstallTools()
    {
#ifdef _WIN32
        runTool("tools", tr("Checking the build tools"), {toolPath(root, "doctor.py")});
#elif defined(__APPLE__)
        // Apple's Command Line Tools: build.py --install-deps runs xcode-select --install (macOS' own installer)
        runTool("tools", tr("Installing Apple's Command Line Tools"), {toolPath(root, "build.py"), "--install-deps", "--progress", "json"});
#else
        // the distribution's packages, through pkexec (the desktop's password prompt): build.py --install-deps
        runTool("tools", tr("Installing the packages the build needs"),
                {toolPath(root, "build.py"), "--install-deps", "--progress", "json"});
#endif
    }

    void App::startBackup() { runTool("backup", tr("Backing up your saves"), {toolPath(root, "backup.py"), "create"}); }

    void App::startBackupList() { runTool("backup_list", tr("Listing backups"), {toolPath(root, "backup.py"), "list"}); }

    void App::startRestore(const std::string &name)
    {
        runTool("restore", tr("Restoring your saves"), {toolPath(root, "backup.py"), "restore", name});
    }

    void App::startReport(bool withSaves, const std::vector<std::string> &choices)
    {
        std::vector<std::string> args = {toolPath(root, "report.py"), "--progress", "json"};
        if (withSaves)
            args.push_back("--with-saves");
        args.insert(args.end(), choices.begin(), choices.end());
        runTool("report", tr("Making a report"), args);
    }

    // the Android game pack: android.py recompiles from the disc when the code isn't current (as the game's build), then
    // compiles it with the Android NDK into one file to copy to the phone. A phone can't do this (no compiler).
    void App::startAndroidPack()
    {
        runTool("android_pack", tr("Preparing the Android pack"),
                {toolPath(root, "android.py"), "pack", "--recompile-if-needed", pathText(iso), "--progress", "json"});
        if (busy())
            keepAwake(true);
    }

    void App::startBuildDirCheck(const fs::path &path)
    {
        buildDirCheck = Json();
        runTool("build_dir_check", tr("Checking the folder"), {toolPath(root, "build_dir.py"), "check", pathText(path)});
    }

    void App::startBuildDirSet(const fs::path &path)
    {
        runTool("build_dir_set", tr("Changing the build folder"), {toolPath(root, "build_dir.py"), "set", pathText(path)});
    }

    void App::startRipList() { runTool("rip_list", tr("Looking for discs"), {toolPath(root, "rip_disc.py"), "list"}); }

    void App::startRip(const std::string &drive, const fs::path &out)
    {
        runTool("rip", tr("Copying the disc"), {toolPath(root, "rip_disc.py"), "rip", drive, pathText(out)});
        if (busy())
            keepAwake(true);
    }

}
