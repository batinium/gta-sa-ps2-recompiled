// The launcher's state, platform-neutral: the Task a tool run fills in (stages, progress, errors, the result), what a
// finished task changes, the disc, the settings and profiles, the update check, starting and ending the game, and the
// readings of the mods folder. It never builds a command line: that is tasks_tools.cpp (the Python tools), which the
// phones' launcher does not have.
#include "tasks.h"
#include "util/env.h"
#include "util/str.h" // environment switches: the one parser (docs/HELPERS.md)
#include "tasks_internal.h"

#include "core/i18n.h"
#include "documents.h"
#include "os.h"
#include "system.h"
#include "modlog.h"
#include "offline.h"
#include "readiness.h"
#include "disc/iso_image.h"

#ifdef _WIN32
#include <windows.h>
#endif

#ifndef _WIN32
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>
#include <map>

namespace fs = std::filesystem;

namespace launcher
{
    namespace
    {
        constexpr const char *kEventPrefix = "@sa "; // tools/toolchain.py EVENT_PREFIX
        constexpr size_t kLogLines = 4000;

        const std::map<std::string, ErrorHelp> kErrors = {
            {"no_vs", {TR_NOOP("Visual Studio's C++ tools aren't installed"),
                 TR_NOOP("Install Visual Studio with the C++ and Clang tools, then check again.")}},
            {"no_cpp_tools", {TR_NOOP("Visual Studio has no C++ tools"),
                 TR_NOOP("In the Visual Studio Installer, add \"Desktop development with C++\" and \"C++ Clang tools for Windows\".")}},
            {"no_clang", {TR_NOOP("The C++ Clang tools are missing"),
                 TR_NOOP("Add \"C++ Clang tools for Windows\" in the Visual Studio Installer.")}},
            {"old_clang", {TR_NOOP("Your compiler is too old"),
                 TR_NOOP("Update it (Visual Studio, or Xcode's Command Line Tools).")}},
            {"no_cmake", {TR_NOOP("CMake wasn't found and couldn't be downloaded"),
                 TR_NOOP("Install CMake (brew install cmake ninja), then build again.")}},
            {"no_disc", {TR_NOOP("No disc image yet"),
                 TR_NOOP("Choose your disc again on the Disc step.")}},
            {"disc_not_found", {TR_NOOP("The disc image is gone"),
                 TR_NOOP("Choose your disc again on the Disc step.")}},
            {"wrong_disc", {TR_NOOP("This isn't the right disc"),
                 TR_NOOP("Only GTA: San Andreas PS2 USA v1.03 works.")}},
            {"download_failed", {TR_NOOP("A download failed"),
                 TR_NOOP("The first build downloads some libraries. Check your connection and try again.")}},
            {"configure_failed", {TR_NOOP("Setting up the build failed"),
                 TR_NOOP("Open the log to see why, or make a report to get help.")}},
            {"disk_full", {TR_NOOP("The drive is full"),
                 TR_NOOP("Free some space (a build needs about 3 GB), then build again.")}},
            // updating from GitHub (model/tasks_update_job.cpp)
            {"update_no_toolchain", {TR_NOOP("This computer can't build yet"),
                 TR_NOOP("Updating needs the build tools. Install them in Setup first.")}},
            {"update_blocked", {TR_NOOP("This copy can't be updated from here"),
                 TR_NOOP("Update it the same way you installed it. Nothing was changed.")}},
            {"update_download", {TR_NOOP("The download failed"),
                 TR_NOOP("Check your internet connection and try again.")}},
            {"update_hash_mismatch", {TR_NOOP("The download doesn't match its checksum"),
                 TR_NOOP("Nothing was changed. If it keeps happening, tell us on GitHub.")}},
            {"update_unverified", {TR_NOOP("This release lists no checksum"),
                 TR_NOOP("Tick \"Install without a checksum\" to go on anyway.")}},
            {"update_unsafe", {TR_NOOP("The download was refused"),
                 TR_NOOP("The download isn't safe to use. Nothing was changed.")}},
            {"update_swap", {TR_NOOP("The source couldn't be replaced"),
                 TR_NOOP("The old version is still in place. Close anything using the folder and try again.")}},
            {"update_git", {TR_NOOP("git couldn't update this copy"),
                 TR_NOOP("Nothing was changed. The log says why.")}},
            {"update_handoff", {TR_NOOP("The launcher couldn't restart itself"),
                 TR_NOOP("Close the launcher and run start.sh (start-windows.bat on Windows).")}},
            {"path_too_long", {TR_NOOP("A path is too long"),
                 TR_NOOP("Move the folder to a short path like C:\\Games\\SA.")}},
            {"file_locked", {TR_NOOP("A file is locked"),
                 TR_NOOP("Antivirus or cloud sync often causes this. Build again, or move the folder.")}},
            {"out_of_memory", {TR_NOOP("The computer ran out of memory"),
                 TR_NOOP("Close other programs and build again.")}},
            {"file_dates", {TR_NOOP("Some files are dated in the future"),
                 TR_NOOP("Check your computer's clock and time zone, then build again.")}},
            {"build_failed", {TR_NOOP("The build failed"),
                 TR_NOOP("Open the log to see why, or make a report to get help.")}},
            {"recompiler_failed", {TR_NOOP("Recompiling the game failed"),
                 TR_NOOP("Open the log to see why, or make a report to get help.")}},
            {"no_generated_code", {TR_NOOP("The game's code isn't ready yet"),
                 TR_NOOP("Choose your disc, then build again.")}},
            {"cpu_unsupported", {TR_NOOP("This processor is too old for the game"),
                 TR_NOOP("The game needs a newer processor (SSE4.2 or Apple Silicon).")}},
            {"illegal_instruction", {TR_NOOP("A program used an instruction this processor doesn't have"),
                 TR_NOOP("Build again so it matches this computer's processor.")}},
            {"python_failed", {TR_NOOP("A tool couldn't run"),
                 TR_NOOP("Python stopped with an error. Open the log.")}},
            {"build_dir_refused", {TR_NOOP("You can't use that folder"),
                 TR_NOOP("Choose another folder for the build.")}},
            {"no_card", {TR_NOOP("No memory card yet"),
                 TR_NOOP("The game hasn't saved anything yet. Play and save first.")}},
            {"game_running", {TR_NOOP("The game is running"),
                 TR_NOOP("Quit the game first: it keeps the memory card open.")}},
            {"no_backup", {TR_NOOP("That backup is gone"),
                 TR_NOOP("It was moved or deleted. Back up again.")}},
            {"no_android_sdk", {TR_NOOP("The Android SDK isn't installed"),
                 TR_NOOP("Install the Android tools on the Mobile page.")}},
            {"no_android_ndk", {TR_NOOP("The Android NDK or its CMake is missing"),
                 TR_NOOP("Add NDK 28.2.13676358 and CMake 3.31.5 in Android Studio's SDK Manager.")}},
            {"no_glslang", {TR_NOOP("glslangValidator isn't installed"),
                 TR_NOOP("Install glslang (brew install glslang, or your Linux package), then try again.")}},
            {"android_failed", {TR_NOOP("Preparing the Android pack failed"),
                 TR_NOOP("Open the log to see why, or make a report to get help.")}},
            {"pack_mismatch", {TR_NOOP("The app and the pack don't fit together"),
                 TR_NOOP("Prepare the pack again, or use the app from the same release.")}},
            {"device_unauthorized", {TR_NOOP("The phone hasn't allowed this computer"),
                 TR_NOOP("On the phone, tap Allow for USB debugging, then try again.")}},
            {"device_offline", {TR_NOOP("The phone isn't answering"),
                 TR_NOOP("Unplug the phone, plug it in again and retry.")}},
            {"device_no_permissions", {TR_NOOP("This computer may not use the phone"),
                 TR_NOOP("Choose File transfer on the phone, then try again.")}},
            {"stale_generated", {TR_NOOP("The game's code is out of date"),
                 TR_NOOP("Your game code is out of date. Prepare the game pack again.")}},
            {"no_space", {TR_NOOP("Not enough free space"),
                 TR_NOOP("Free some space on the computer or phone, then try again.")}},
            {"no_device", {TR_NOOP("No phone or tablet found"),
                 TR_NOOP("Connect and unlock it. On Android allow USB debugging; on iPhone tap Trust and turn on Developer Mode.")}},
            {"many_devices", {TR_NOOP("More than one device is connected"),
                 TR_NOOP("Several devices are connected. Choose one.")}},
            {"device_recovery", {TR_NOOP("The phone isn't in normal mode"),
                 TR_NOOP("Restart it normally, then try again.")}},
            {"device_bootloader", {TR_NOOP("The phone isn't in normal mode"),
                 TR_NOOP("Restart it normally, then try again.")}},
            {"device_authorizing", {TR_NOOP("The phone is waiting for you"),
                 TR_NOOP("Accept USB debugging on the phone, then try again.")}},
            {"device_connecting", {TR_NOOP("The phone is still connecting"),
                 TR_NOOP("Wait a moment and try again.")}},
            {"device_unsupported", {TR_NOOP("The game can't run on this phone"),
                 TR_NOOP("It needs a 64-bit phone with Android 10 and Vulkan 1.3.")}},
            {"licences_pending", {TR_NOOP("Google's licences aren't accepted yet"),
                 TR_NOOP("Set up the Android tools and accept the licences.")}},
            {"licences_failed", {TR_NOOP("The licences couldn't be accepted"),
                 TR_NOOP("Open the log to see why, or make a report to get help.")}},
            {"sdk_package_failed", {TR_NOOP("An Android tool didn't install"),
                 TR_NOOP("Try again. Check your internet connection and free space.")}},
            {"dependency_failed", {TR_NOOP("A source library couldn't be fetched"),
                 TR_NOOP("Check your internet connection and try again.")}},
            {"key_error", {TR_NOOP("The signing key step failed"),
                 TR_NOOP("Open the log to see why. Nothing was changed on an existing key.")}},
            {"no_release_key", {TR_NOOP("No signing key yet"),
                 TR_NOOP("Create your signing key first.")}},
            {"no_apk", {TR_NOOP("The app isn't built yet"),
                 TR_NOOP("Build the app or use a ready-made APK.")}},
            {"no_pack", {TR_NOOP("There is no game pack yet"),
                 TR_NOOP("Prepare the game pack on the Mobile page.")}},
            {"no_adb", {TR_NOOP("The phone tool (adb) isn't installed"),
                 TR_NOOP("Set up the Android tools on the Mobile page.")}},
            {"adb_failed", {TR_NOOP("The phone didn't accept that"),
                 TR_NOOP("Open the log to see what the phone said, then try again.")}},
            {"push_incomplete", {TR_NOOP("The pack didn't arrive whole"),
                 TR_NOOP("The copy stopped. Check the cable and retry.")}},
            {"no_app_folder", {TR_NOOP("The app has no folder on the phone yet"),
                 TR_NOOP("Install the app first and open it once, then copy the pack.")}},
            {"no_profile", {TR_NOOP("No provisioning profile for this app"),
                 TR_NOOP("Create the provisioning profile on the Mobile page first.")}},
            {"is_simulator", {TR_NOOP("That's a simulator, not a device"),
                 TR_NOOP("Choose a connected iPhone or iPad instead.")}},
            {"no_xcode", {TR_NOOP("Xcode isn't installed"),
                 TR_NOOP("Install Xcode from the App Store and open it once.")}},
            {"no_ios_sdk", {TR_NOOP("Xcode has no iOS platform"),
                 TR_NOOP("Install iOS in Xcode > Settings > Components.")}},
            {"xcode_licence", {TR_NOOP("You haven't accepted Xcode's licence yet"),
                 TR_NOOP("Open Xcode and accept its licence, then try again.")}},
            {"not_set_up", {TR_NOOP("Signing isn't set up yet"),
                 TR_NOOP("Add your Apple ID in Xcode > Settings > Accounts, then check again.")}},
            {"provision_failed", {TR_NOOP("Xcode couldn't create the profile"),
                 TR_NOOP("Add your Apple ID in Xcode > Settings > Accounts, then check again.")}},
            {"no_app", {TR_NOOP("The app isn't built yet"),
                 TR_NOOP("Choose Build for iPhone / iPad first.")}},
            {"ios_developer_mode", {TR_NOOP("Developer Mode is off on the device"),
                 TR_NOOP("Turn on Developer Mode in Settings > Privacy & Security, then install again.")}},
            {"ios_untrusted", {TR_NOOP("The device doesn't trust your certificate yet"),
                 TR_NOOP("On the device, trust your Apple ID in Settings > General > VPN & Device Management.")}},
            {"ios_locked", {TR_NOOP("The device is locked"),
                 TR_NOOP("Unlock it and keep it unlocked while installing, then try again.")}},
            {"ios_failed", {TR_NOOP("The iPhone / iPad step failed"),
                 TR_NOOP("Open the log to see why, or make a report to get help.")}},
            {"not_macos", {TR_NOOP("iOS builds need a Mac"),
                 TR_NOOP("The iPhone / iPad app is built and signed with Xcode, on a Mac.")}},
        };
#ifndef _WIN32
        // the same codes where Linux needs other words, and its own (tools/build.py --install-deps, doctor.py)
        const std::map<std::string, ErrorHelp> kLinuxErrors = {
            {"missing_packages", {TR_NOOP("Packages the build needs are missing"),
                 TR_NOOP("Use \"Install packages\" or \"Install in a terminal\" in Setup.")}},
            {"no_polkit", {TR_NOOP("No password prompt could be shown"),
                 TR_NOOP("Use \"Install packages\" or \"Install in a terminal\" in Setup.")}},
            {"elevation_denied", {TR_NOOP("The password prompt was cancelled"),
                 TR_NOOP("Try \"Install packages\" again and enter your password.")}},
            {"install_failed", {TR_NOOP("The package manager didn't finish"),
                 TR_NOOP("Another update may be running. Try again later, or use \"Install in a terminal\".")}},
        };
#endif
#if defined(__APPLE__)
        // macOS' own words (checked before Linux's)
        const std::map<std::string, ErrorHelp> kMacErrors = {
            {"no_clt", {TR_NOOP("Apple's Command Line Tools aren't installed"),
                 TR_NOOP("Use \"Install the Command Line Tools\" in Setup, then check again.")}},
            {"install_failed", {TR_NOOP("The Command Line Tools didn't install"),
                 TR_NOOP("Install Apple's Command Line Tools or Xcode, then check again.")}},
            {"cpu_unsupported", {TR_NOOP("This Mac has an Intel processor"),
                 TR_NOOP("The macOS version of the game is for Apple Silicon Macs (M1 and newer).")}},
        };
#endif
        const ErrorHelp kUnknown = {TR_NOOP("Something went wrong"), TR_NOOP("Open the log to see why, or make a report to get help.")};
    }

    namespace
    {
        // a text in the player's language (translated) or in English (the boot log, a file for bug reports); the pattern is
        // marked with TR_NOOP where it is written
        std::string textIn(bool translated, const char *pattern, std::initializer_list<std::string> values)
        {
            return translated ? trf(pattern, values) : i18n::fmt(pattern, values);
        }

        std::string exitText(bool translated, int gameExit)
        {
            const unsigned code = static_cast<unsigned>(gameExit);
            switch (gameExit)
            {
            case 0: return "";
            case 2: return textIn(translated, TR_NOOP("The game found no disc image. Choose your disc again."), {});
            case 3: return textIn(translated, TR_NOOP("The game couldn't read the disc image. Was it moved, or is its drive gone?"), {});
            case 4: return textIn(translated, TR_NOOP("Only GTA: San Andreas PS2 USA v1.03 works."), {});
            case 5: return textIn(translated, TR_NOOP("The game couldn't start graphics or sound."), {});
            default: break;
            }
#ifndef _WIN32
            // a death by signal N is 128 + N (model/process_posix.cpp)
            if (gameExit > 128 && gameExit < 128 + 32)
            {
                const int sig = gameExit - 128;
                const char *what = sig == 11 ? TR_NOOP("segmentation fault") : sig == 4 ? TR_NOOP("illegal instruction: built for a newer processor?")
                                 : sig == 6  ? TR_NOOP("aborted") : sig == 10 || sig == 7 ? TR_NOOP("bus error") : sig == 8 ? TR_NOOP("arithmetic error")
                                 : sig == 9  ? TR_NOOP("killed: out of memory?") : nullptr;
                if (sig == 15 || sig == 2 || sig == 1)
                    return textIn(translated, TR_NOOP("The game was stopped from outside (signal {0})."), {std::to_string(sig)});
                const std::string name = what ? textIn(translated, what, {}) : textIn(translated, TR_NOOP("signal {0}"), {std::to_string(sig)});
                return textIn(translated, TR_NOOP("The game crashed ({0}). Make a report from the Logs page."), {name});
            }
#endif
            if (code >= 0xC0000000u)
            {
                char hex[16];
                std::snprintf(hex, sizeof(hex), "0x%08X", code);
                return textIn(translated, TR_NOOP("The game crashed ({0}). Make a report from the Logs page."), {hex});
            }
            return textIn(translated, TR_NOOP("The game stopped with an error (code {0}). The log has the details."), {std::to_string(gameExit)});
        }
    }

    // the table holds English (TR_NOOP); the caller gets the player's language. One entry per row, refreshed at every call
    // (a language change moves the texts), so two calls in one expression stay valid.
    const ErrorHelp &errorHelp(const std::string &code)
    {
        const ErrorHelp *raw = nullptr;
#ifndef _WIN32
#if defined(__APPLE__)
        if (const auto it = kMacErrors.find(code); it != kMacErrors.end())
            raw = &it->second;
#endif
        if (!raw)
            if (const auto it = kLinuxErrors.find(code); it != kLinuxErrors.end())
                raw = &it->second;
#endif
        if (!raw)
        {
            const auto it = kErrors.find(code);
            raw = it == kErrors.end() ? &kUnknown : &it->second;
        }
        static std::map<const ErrorHelp *, ErrorHelp> shown;
        ErrorHelp &e = shown[raw];
        e.title = tr(raw->title).c_str();
        e.fix = tr(raw->fix).c_str();
        return e;
    }

    std::vector<std::pair<std::string, std::string>> App::homeEnv() const
    {
        std::vector<std::pair<std::string, std::string>> env;
        if (homeMode() && !std::getenv("SA_HOME"))
            env.push_back({"SA_HOME", pathText(paths.home)});
        if (!bundledSource.empty())
            env.push_back({"PYTHONDONTWRITEBYTECODE", "1"});
        return env;
    }

    bool App::init(std::string &error)
    {
        // the source: a clone the launcher sits in (the exe's folder, or one above it: GTASALauncher.app/Contents/MacOS
        // in the repository root), else the copy of the source the app carries (Resources/source; source/ next to the
        // exe on Windows and Linux), which runs from <data home>/source
        for (fs::path dir = exePath().parent_path(); root.empty() && !dir.empty(); dir = dir.parent_path())
        {
            if (fs::is_regular_file(dir / "tools" / "build.py"))
            {
                root = dir;
                break;
            }
            if (dir == dir.parent_path())
                break;
        }
        if (root.empty())
            for (const fs::path &candidate : {exePath().parent_path().parent_path() / "Resources" / "source",
                                              exePath().parent_path() / "source"})
                if (fs::is_regular_file(candidate / "tools" / "build.py"))
                {
                    bundledSource = candidate;
                    break;
                }
        // a phone's app carries no source and builds nothing: it is the game's own folder (SA_APP_DIR: the iOS app's
        // Documents, where sa.ini lives) and no tools, so no source is not an error there
        const bool standalone = root.empty() && bundledSource.empty() && !caps().runsTools;
        if (root.empty() && bundledSource.empty() && !standalone)
        {
            error = trf("{0} can't find the game's source. Keep it in the project folder, or use the packaged app. Started from {1}.",
                        {os::kLauncherExe, pathText(exePath().parent_path())});
            return false;
        }
        // where everything of the player's lives (src/util/sa_home.h; tools/sa_paths.py the same in Python)
        if (standalone)
        {
            const char *appDir = std::getenv("SA_APP_DIR");
            paths = sa_home::Paths();
            paths.mode = "legacy"; // sa.ini next to the game, the saves where the game puts them (no data home)
            paths.build = paths.home = appDir && *appDir ? pathFrom(appDir) : knownFolder(Folder::Documents);
        }
        else
            paths = sa_home::resolve(root);
        build = paths.build;

        if (caps().runsTools && (!findPython(error) || !syncBundledSource(error)))
            return false;
        loadFolder();
        if (caps().hasPackImport)
            refreshPack();
        return true;
    }

    // ---- the game pack (model/pack_status.h) ---------------------------------------------------------------------------
    fs::path App::packFolder() const
    {
        if (const char *env = std::getenv("SA_PACK_DIR"); env && *env)
            return pathFrom(env);
        return build / "pack";
    }

    void App::refreshPack(bool deep)
    {
        if (packDemo)
            return;
        pack::Expect expect = pack::expected();
        if (expect.appVersion.empty())
            expect.appVersion = sourceVersion;
        packStatus = pack::inspect(packFolder(), expect, deep);
    }

    bool App::importPack(const pack::PackSource &source, std::string &message)
    {
        const pack::ImportResult r = pack::importer().importPack(source, packFolder(), pack::expected());
        if (r.ok)
        {
            packDemo = false;
            refreshPack(true);
            message = tr("Game pack imported");
            return true;
        }
        message = pack::line(r.status);
        return false;
    }

    void App::loadFolder()
    {
        if (caps().runsTools)
            checkToolScripts();

        // VERSION, and the clone's commit (the same number covers many commits)
        sourceVersion = root.empty() ? std::string() : trim(readFile(root / "VERSION"));
        if (root.empty()) // an app without source: the version it was built as
        {
#if defined(SA_LAUNCHER_VERSION)
            sourceVersion = SA_LAUNCHER_VERSION;
#elif defined(SA_VERSION_MAJOR)
            sourceVersion = std::to_string(SA_VERSION_MAJOR) + "." + std::to_string(SA_VERSION_MINOR) + "." + std::to_string(SA_VERSION_PATCH);
#else
            sourceVersion = "development";
#endif
        }
        else
        {
            std::string head = trim(readFile(root / ".git" / "HEAD"));
            const std::string gitFile = trim(readFile(root / ".git"));
            if (head.empty() && gitFile.rfind("gitdir:", 0) == 0) // a worktree: .git is a file naming the real folder
            {
                const fs::path gitdir = pathFrom(trim(gitFile.substr(7)));
                head = trim(readFile(gitdir / "HEAD"));
                if (head.rfind("ref:", 0) == 0)
                {
                    const std::string ref = trim(head.substr(4));
                    std::string commit = trim(readFile(gitdir / ref));
                    if (commit.empty()) // the shared refs live in the main repository's .git
                        commit = trim(readFile(gitdir.parent_path().parent_path() / ref));
                    head = commit;
                }
            }
            else if (head.rfind("ref:", 0) == 0)
                head = trim(readFile(root / ".git" / trim(head.substr(4))));
            // no git (a tarball, an update): the commit the update wrote beside the source
            if (head.size() < 7 || head.rfind("ref:", 0) == 0)
                head = trim(readFile(root / update::kCommitFile));
            sourceCommit = head.size() >= 7 ? head : std::string();
            if (head.size() >= 7)
                sourceVersion = sourceVersion.empty() ? "git " + head.substr(0, 7) : sourceVersion + " (" + head.substr(0, 7) + ")";
            else if (sourceVersion.empty())
                sourceVersion = "development";
        }
        if (!keepSettings) // versioned settings: a newer launcher backs them up and migrates (src/settings/profiles.h)
        {
            const settings::profiles::Report rep = settings::profiles::startup(profileRoots(), sourceVersion.substr(0, sourceVersion.find(' ')));
            if (rep.appliedDefault)
                say(tr("Your default profile was applied to this install."));
        }
        loadSettings();
        readUpdateNote();
        loadGame();
        refreshProfiles();
    }

    std::string App::gameExe() const { return os::kGameExe; }

    const char *App::title() const { return gameTitle(); }

    void App::loadGame()
    {
        iso.clear();
        disc = DiscResult();
        discChecked = discFound = false;
        doctor = backups = saves = Json();
        doctorDone = doctorCached = false;
        doctorError.clear();
        // the disc the game would use: iso= in build/sa.ini
        std::string iniIso;
        {
            std::ifstream in(gameBuild() / "sa.ini");
            std::string line;
            while (std::getline(in, line))
                if (line.rfind("iso=", 0) == 0)
                    iniIso = trim(line.substr(4));
        }
        if (!iniIso.empty() && iniIso.front() == '"')
            iniIso = iniIso.substr(1, iniIso.size() - 2);
        if (!iniIso.empty())
        {
            // a relative iso= (written by hand) is the build folder's, or the source folder's, not the launcher's cwd
            fs::path isoPath = pathFrom(iniIso);
            std::error_code ec;
            if (isoPath.is_relative())
                for (const fs::path &base : {gameBuild(), root})
                    if (fs::is_regular_file(base / isoPath, ec))
                    {
                        isoPath = base / isoPath;
                        break;
                    }
            iso = isoPath;
            disc = checkDisc(isoPath);
            discChecked = true;
        }
        if (!disc.ok)
        {
            // SA_ISO, as the tools read it (toolchain.find_iso), then the places players keep discs
            if (const char *env = std::getenv("SA_ISO"); env && *env)
                chooseDisc(pathFrom(env), true);
            if (!disc.ok)
                scanForDisc();
        }
        {
            bool ok = false;
            Json cached = Json::parse(readFile(gameBuild() / "launcher_state.json"), &ok);
            if (caps().runsTools && ok && cached.isObject() && !cached["next"].str().empty() && cached["game"]["id"].str() == gameId)
            {
                doctor = cached;
                doctorDone = doctorCached = true;
            }
        }
        refresh();
    }

    void App::say(const std::string &text, double now)
    {
        toast = text;
        toastTime = now < 0 ? m_now : now;
    }

    void App::update(double now)
    {
        m_now = now;
        if (m_update)
        {
            const auto lines = m_update->takeLines();
            if (!m_update->running())
            {
                int status = 0;
                for (const std::string &l : m_update->takeLines())
                    status = std::atoi(l.c_str());
                for (const std::string &l : lines)
                    status = std::atoi(l.c_str());
                const std::string body = status == 0 ? std::string() : readFile(m_updateBody);
                std::error_code ec;
                fs::remove(m_updateBody, ec);
                m_update.reset();
                updateResult = m_updateAsked == update::Channel::Main
                                   ? update::evaluateMain(status, body, sourceCommit)
                                   : update::evaluate(status, body, update::installedVersion(readFile(root / "VERSION")), settings.updatePrerelease);
                updateState = update::afterCheck(updateState, int64_t(std::time(nullptr)), updateResult);
                updateState.lastChannel = update::channelText(m_updateAsked);
                if (!keepSettings)
                    update::saveState(gameBuild() / "update_check.json", updateState);
                updateChecking = false;
                updateChecked = true;
                switch (updateResult.outcome)
                {
                case update::Outcome::Available: updateStatus = trf("Update available: {0}", {updateResult.release.tag}); break;
                case update::Outcome::UpToDate: updateStatus = tr("You're up to date"); break;
                case update::Outcome::NoReleases: updateStatus = tr("No release has been published yet"); break;
                default: updateStatus = tr("Couldn't check for updates"); break;
                }
            }
        }
        if (m_doctor)
        {
            for (auto &line : m_doctor->takeLines())
                m_doctorOut.push_back(std::move(line));
            if (!m_doctor->running())
            {
                for (auto &line : m_doctor->takeLines())
                    m_doctorOut.push_back(std::move(line));
                bool ok = false;
                for (auto it = m_doctorOut.rbegin(); it != m_doctorOut.rend() && !ok; ++it)
                    if (!it->empty() && (*it)[0] == '{')
                    {
                        Json parsed = Json::parse(*it, &ok);
                        if (ok)
                        {
                            doctor = parsed;
                            if (!keepSettings) // the self-test and screenshots leave the build folder as it was
                            {
                                std::error_code ec;
                                fs::create_directories(gameBuild(), ec);
                                std::ofstream(gameBuild() / "launcher_state.json", std::ios::binary | std::ios::trunc) << *it << '\n';
                            }
                        }
                    }
                doctorError.clear();
                if (!ok)
                {
                    doctor = Json(); // no answer: nothing below may read an old or empty one as "missing"
                    doctorError = tr("Checking your setup failed");
                    for (size_t i = m_doctorOut.size() > 12 ? m_doctorOut.size() - 12 : 0; i < m_doctorOut.size(); ++i)
                        doctorError += "\n" + m_doctorOut[i];
                }
                doctorRunning = false;
                doctorDone = true;
                doctorCached = false;
                m_doctor.reset();
            }
        }

        if (task && task->process)
        {
            for (const auto &line : task->process->takeLines())
                handleLine(*task, line);
            if (!task->process->running())
            {
                for (const auto &line : task->process->takeLines())
                    handleLine(*task, line);
                task->exitCode = task->process->exitCode();
                task->process.reset();
                finishTask(*task);
            }
        }

        pollUpdateJob();

        if (task && m_modsJob && m_modsJob->done)
        {
            modsnative::Outcome out = std::move(m_modsJob->outcome);
            m_modsJob.reset(); // joins the thread
            if (task->logFile)
                task->logFile->line(out.ok ? out.json.substr(0, 4000) : out.errorMessage);
            if (out.ok)
                task->result = Json::parse(out.json);
            else
            {
                task->errorCode = out.errorCode.empty() ? "error" : out.errorCode;
                task->errorMessage = out.errorMessage;
                task->exitCode = 1;
            }
            finishTask(*task);
        }

        if (game && gameRunning && !game->running())
        {
            gameExit = game->exitCode();
            gameRunning = false;
            gameEnded = true;
            gameEnd = now;
            game.reset();
            checkGameEnd(gameStopAsked > 0 || gameKilled);
            gameStopAsked = 0;
            gameKilled = false;
        }
        else if (game && gameRunning && gameStopAsked > 0 && !gameKilled && now - gameStopAsked >= kGameStopGrace)
        {
            gameKilled = true; // it did not close: it is ended
            game->kill();
        }
    }

    // the task's file in <logs>/launcher: its header, then every line the tool prints (handleLine), then its end (finishTask)
    void App::openTaskLog(Task &t, const std::string &command, const std::vector<std::string> &envKeys)
    {
        auto log = std::make_shared<tasklog::Log>();
        const std::string header = "Launcher:  " + installedVersionText() + "\nSource:    " + sourceVersion +
                                   "\nPython:    " + tasklog::homeAsTilde(pythonText) + "\nData home: " + tasklog::homeAsTilde(pathText(paths.home)) + "\n";
        if (log->open(taskLogsFolder(), t.kind, t.title, command, envKeys, header))
            t.logFile = log;
    }

    std::string App::taskLogForCopy(const Task &t) const
    {
        std::string text;
        std::error_code ec;
        if (t.logFile && fs::is_regular_file(t.logFile->path(), ec))
            text = tasklog::tail(t.logFile->path(), tasklog::kCopyLines);
        else
        {
            const size_t from = t.log.size() > size_t(tasklog::kCopyLines) ? t.log.size() - size_t(tasklog::kCopyLines) : 0;
            for (size_t i = from; i < t.log.size(); ++i)
                text += t.log[i] + "\n";
            if (!t.errorMessage.empty())
                text += t.errorMessage + "\n";
        }
        return tasklog::scrub(text);
    }

    void App::handleLine(Task &t, const std::string &line)
    {
        if (t.logFile)
            t.logFile->line(line);
        if (line.rfind(kEventPrefix, 0) == 0)
        {
            bool ok = false;
            const Json e = Json::parse(std::string_view(line).substr(std::char_traits<char>::length(kEventPrefix)), &ok);
            if (!ok)
                return;
            if (e.has("stage"))
            {
                if (!t.stages.empty() && t.stages.back().end == 0)
                    t.stages.back().end = m_now;
                t.stages.push_back({e["stage"].str(), e["title"].str(), m_now, 0});
                t.done = t.total = 0;
                t.eta = -1;
                t.lastStep = m_now;
                t.note.clear();
            }
            if (e.has("progress"))
            {
                if (int(e["progress"].num()) != t.done || t.lastStep == 0)
                    t.lastStep = m_now;
                t.done = int(e["progress"].num());
                t.total = int(e["total"].num());
                t.eta = e["eta"].type() == Json::Type::Number ? int(e["eta"].num()) : -1;
                t.note = e["note"].str();
            }
            if (e.has("error") && t.errorCode.empty())
            {
                t.errorCode = e["error"].str();
                t.errorMessage = e["message"].str();
                t.errorLog = e["log"].str();
            }
            if (e.has("result"))
                t.result = e;
            return;
        }
        t.log.push_back(line);
        if (t.log.size() > kLogLines)
            t.log.pop_front();
    }

    void App::finishTask(Task &t)
    {
        t.finished = true;
        t.endTime = m_now;
        if (!t.stages.empty() && t.stages.back().end == 0)
            t.stages.back().end = m_now;
        keepAwake(false);
        if (!t.cancelled && t.exitCode != 0 && t.errorCode.empty())
        {
            t.errorCode = "python_failed";
            t.errorMessage = trf("{0} stopped (exit code {1})", {t.title, std::to_string(t.exitCode)});
        }
        // iOS: devicectl and xcodebuild say what is wrong in words: the plain-language codes for the error screen
        if (t.kind.rfind("ios_", 0) == 0 && (t.errorCode == "ios_failed" || t.errorCode == "python_failed"))
        {
            std::string all;
            for (const auto &l : t.log)
                all += l + "\n";
            auto has = [&all](const char *w) { return all.find(w) != std::string::npos; };
            const std::string before = t.errorCode;
            if (has("Developer Mode") || has("developer mode"))
                t.errorCode = "ios_developer_mode";
            else if (has("not been explicitly trusted") || has("untrusted") || has("not trusted") || has("Untrusted"))
                t.errorCode = "ios_untrusted";
            else if (has("license") || has("licence"))
                t.errorCode = "xcode_licence";
            else if (has("locked") || has("Locked"))
                t.errorCode = "ios_locked";
            if (t.logFile && t.errorCode != before)
                t.logFile->event("the output says what is wrong: error code " + before + " becomes " + t.errorCode);
        }
        // a download that failed the way an antivirus or a proxy makes it fail: the card offers the manual way (model/offline.h)
        if (!t.cancelled && !t.errorCode.empty() && !t.ok())
        {
            std::string tail;
            for (size_t i = t.log.size() > 200 ? t.log.size() - 200 : 0; i < t.log.size(); ++i)
                tail += t.log[i] + "\n";
            const offline::Failure f = offline::classify(t.errorCode, t.errorMessage, tail);
            t.manualBlocked = f.blocked;
            t.manualEntry = f.entry;
            if (f.blocked && t.logFile)
                t.logFile->event("this looks like a blocked download: the Manual setup page" + (f.entry.empty() ? std::string() : " (" + f.entry + ")") + " has the way by hand");
        }
        if (t.kind == "dlss_get")
        {
            gfxAt = {}; // the files changed: look again
            if (t.manualBlocked && t.manualEntry.empty())
                t.manualEntry = graphics::kManualEntry;
        }
        // the task's log ends here: what the launcher made of it, then the exit code, the time and a one-line result
        if (t.logFile)
        {
            if (!t.errorCode.empty())
                t.logFile->event("error code: " + t.errorCode + (t.errorMessage.empty() ? "" : " - " + t.errorMessage));
            if (t.errorCode == "licences_pending")
                t.logFile->event("Google's licences are not accepted yet: the Mobile page asks the person, then runs this again with --accept-licences");
            if (t.cancelled)
                t.logFile->event("stopped by the person");
            const std::string result = t.cancelled ? "stopped by the person"
                                       : t.ok()    ? "ok" + (t.result["message"].str().empty() ? std::string() : ": " + t.result["message"].str())
                                       : t.errorMessage.empty() ? "failed (" + t.errorCode + ")"
                                                                : "failed (" + t.errorCode + "): " + t.errorMessage;
            t.logFile->end(t.exitCode, t.endTime - t.startTime, result);
            // the quiet questions the pages ask again and again: only a failed one keeps its file
            static const char *kQuiet[] = {"mods_list", "phone_status", "phone_selected", "android_doctor", "android_keystatus",
                                           "ios_devices", "ios_status", "backup_list", "rip_list", "build_dir_check"};
            if (t.ok() && std::find_if(std::begin(kQuiet), std::end(kQuiet), [&](const char *k) { return t.kind == k; }) != std::end(kQuiet))
                t.logFile->discard();
        }
        if (t.kind == "build_dir_check" && t.result.has("path"))
        {
            buildDirCheck = t.result; // "can't use it" is an answer too (exit 1): the confirmation shows why
            task.reset();
            return;
        }
        if (t.kind == "build_dir_set" && t.ok())
        {
            build = pathFrom(t.result["path"].str());
            loadSettings(); // launcher.ini came along
            say(t.result["old_built"].boolean()
                    ? trf("The game will be built in the new folder. You can then delete {0}",
                          {t.result["previous"].str()})
                    : trf("Build folder changed: {0}", {t.result["path"].str()}));
            task.reset();
            loadGame();
            return;
        }
        // an import or export of saves (model/saves_native.h): its answer for the Saves sheet, then the lists again
        if (t.kind == "saves_import" || t.kind == "saves_export")
        {
            const std::string kind = t.kind, path = t.result["path"].str();
            const std::string message = t.ok() ? t.result["message"].str() : t.errorMessage;
            const bool ok = t.ok();
            task.reset();
            finishSavesTask(kind, ok, message, path);
            startBackupList();
            return;
        }
        // a mod command: its answer, then the list again; the list: kept for the Mods sheet
        if (t.kind == "mods_list" || t.kind == "mods")
        {
            const bool change = t.kind == "mods";
            if (t.ok())
            {
                if (change || modsErrorOfList) // the list read after a failed install must not wipe its reason
                    modsError.clear();
                if (!change)
                    mods = t.result;
                else
                {
                    modsNote = t.result["message"].str().empty() ? tr("Done. It applies at the next start.") : t.result["message"].str();
                    queuedArchives.clear();
                    for (size_t i = 0; i < t.result["queued"].size(); ++i)
                        queuedArchives += (i ? ", " : "") + t.result["queued"][i].str();
                    modsAsk = t.result["ask_big"].str(); // the others are installed, this one waits for a yes
                }
            }
            else if (change && t.errorCode == "mod_ask_big")
                modsAsk = t.errorMessage;
            else
            {
                modsError = t.errorMessage.empty() ? trf("{0} failed", {t.title}) : t.errorMessage;
                modsErrorOfList = !change;
            }
            if (!change && m_bootPending) // a game started before the list was read: its boot log's header
                writeBootLog();
            task.reset();
            if (change)
                startModsList();
            return;
        }
        if (t.kind == "backup_list" && t.ok())
        {
            backups = t.result["backups"];
            saves = t.result["saves"];
        }
        if (t.kind == "rip_list" && t.ok())
            drives = t.result["drives"];
        if (t.kind == "rip" && t.ok() && t.result.has("iso"))
            chooseDisc(pathFrom(t.result["iso"].str()));
        if (t.kind == "backup" && t.ok())
            say(trf("Saves backed up: {0}", {t.result["path"].str()}));
        if (t.kind == "restore" && t.ok())
            say(tr("Saves restored. The card from before was backed up too."));
        if (t.kind == "android_pack" && t.ok())
            androidPackPath = t.result["path"].str();
        if ((t.kind == "android_pack" || t.kind == "android_apk" || t.kind == "android_release") && t.ok())
        {
            phoneAsked = false; // the Mobile page asks again: the new APK / pack
            phoneInstalledRun = false; // what is on the phone is not this one
        }
        // the guided flow's steps (model/mobile_flow.h): the doctor is quiet and may not exist in an older tools folder
        // doctor and key-status answer with one JSON line and exit 1 when something is missing: that is an answer, not a failure
        if (t.kind == "android_doctor" || t.kind == "android_keystatus" || t.kind == "phone_selected")
        {
            Json parsed;
            if (t.result.isObject() && (t.result.has("items") || t.result.has("exists") || t.result.has("android")))
                parsed = t.result;
            for (auto it = t.log.rbegin(); !parsed.isObject() && it != t.log.rend(); ++it)
            {
                bool ok = false;
                if (!it->empty() && (*it)[0] == '{')
                {
                    Json j = Json::parse(*it, &ok);
                    if (ok && j.isObject())
                        parsed = j;
                }
            }
            if (t.kind == "android_doctor")
            {
                mobileDoctor = parsed;
                task.reset();
                if (!mobileFixture)
                    runTool("android_keystatus", tr("Looking for your signing key"), {toolPath(root, "android.py"), "key-status", "--json"});
            }
            else if (t.kind == "android_keystatus")
            {
                mobileKey = parsed;
                task.reset();
                if (!mobileFixture)
                    runTool("phone_selected", tr("Looking up the phone you chose"), {toolPath(root, "phone.py"), "selected", "--json"});
            }
            else
            {
                // {android: {id, name, present} | null, ios: {id, name} | null}: what phone.py select remembered
                if (phoneChosen.empty() && parsed["android"]["present"].boolean())
                    phoneChosen = parsed["android"]["id"].str();
                iosChosen = parsed["ios"]["id"].str();
                task.reset();
            }
            return;
        }
        if (t.ok() && (t.kind == "android_setup" || t.kind == "android_key" || t.kind == "android_keybackup" ||
                       t.kind == "phone_open" || t.kind == "phone_select"))
        {
            if (t.kind == "android_key")
                mobileNote = tr("Back up your signing key now. Without it, your app can't be updated.");
            else if (t.kind == "android_keybackup")
                mobileNote = trf("The key was copied. Keep that copy safe and private: {0}", {t.result["path"].str()});
            else if (t.kind == "phone_open")
                say(tr("The app is starting on the phone."));
            task.reset();
            phoneAsked = false;
            mobileDoctorAsked = false; // the page asks again
            return;
        }
        if (t.kind == "ios_status")
        {
            ios = t.result;
            if (!ios.isObject() && !t.errorCode.empty())
                ios = Json::parse("{\"result\":\"error\"}");
            iosLines.assign(t.log.begin(), t.log.end());
            iosBuilt = iosBuilt || iosAppBuilt();
            const std::string code = t.errorCode, message = t.errorMessage;
            task.reset();
            if (!code.empty() && code != "python_failed")
                say(message);
            runTool("ios_devices", tr("Looking for iPhones and iPads"), {toolPath(root, "ios.py"), "devices", "--progress", "json"});
            return;
        }
        if (t.kind == "ios_devices")
        {
            iosDevices = t.result["devices"];
            task.reset();
            return;
        }
        if (t.kind == "ios_install" && t.ok())
        {
            task.reset();
            say(tr("Installed. Opening it on the device..."));
            startIosRun();
            return;
        }
        // what the Mobile page's iPhone / iPad steps know from the tasks that went well
        if (t.kind == "ios_build" && t.ok())
        {
            iosBuilt = true;
            iosInstalledRun = false; // what is on the device is not this build
        }
        if (t.kind == "ios_run" && t.ok())
            iosInstalledRun = true;
        if (t.kind == "ios_disc" && t.ok())
            iosDiscPushed = true;
        if (t.kind == "phone_status")
        {
            if (t.ok())
                phone = t.result;
            task.reset(); // shows on the Mobile page
            if (!mobileDoctorAsked && !mobileFixture)
                startAndroidDoctor(); // then the doctor (quiet): what else the guided flow needs to know
            return;
        }
        if (t.kind.rfind("home_", 0) == 0 || t.kind.rfind("phone_", 0) == 0 || t.kind == "bugreport" || t.kind == "android_sdk")
        {
            homeResult = t.result;
            if (t.kind == "bugreport" && t.ok())
                for (auto it = t.log.rbegin(); it != t.log.rend(); ++it)
                    if (it->rfind("[bugreport] ", 0) == 0)
                    {
                        bugReportPath = it->substr(12, it->find(" (") == std::string::npos ? std::string::npos : it->find(" (") - 12);
                        say(trf("Report zip made: {0}", {bugReportPath}));
                        break;
                    }
            if ((t.kind == "home_migrate" || t.kind == "home_set") && t.ok())
            {
                // the data home changed: everything is read again from there
                paths = sa_home::resolve(bundledSource.empty() ? root : fs::path());
                build = paths.build;
                say(t.kind == "home_migrate" ? trf("Your data was copied to {0}. Nothing was deleted.", {pathText(paths.home)})
                                             : trf("The data folder is {0}", {pathText(paths.home)}));
                task.reset();
                loadSettings();
                loadGame();
                return;
            }
            if (t.kind == "home_disc" && t.ok() && t.result.has("path"))
                chooseDisc(pathFrom(t.result["path"].str()));
            if (t.kind == "phone_install" && t.ok())
                phoneInstalledRun = true;
            if (t.kind == "phone_install" || t.kind == "phone_copy")
                say(t.ok() ? (t.kind == "phone_install" ? tr("Installed on the phone. Open the app there.") : tr("Copied"))
                           : t.errorMessage);
            if (t.ok() || t.cancelled)
            {
                const bool phoneKind = t.kind.rfind("phone_", 0) == 0 || t.kind == "android_sdk";
                task.reset(); // t is gone from here
                if (phoneKind)
                    startPhoneStatus();
                return;
            }
        }
        if (t.kind == "report" && t.ok())
        {
            reportResult = t.result;
            reportReady = true;
            reportPath = t.result["path"].str();
            say(trf("Report made: {0}", {reportPath}));
        }
        if ((t.kind == "backup_list" || t.kind == "rip_list" || t.kind == "backup" || t.kind == "restore" ||
             t.kind == "report") && t.ok())
        {
            const bool relist = t.kind == "backup" || t.kind == "restore";
            task.reset(); // their results show elsewhere
            if (relist)
                startBackupList();
            return;
        }
        refresh();
    }

    fs::path App::modsFolder() const
    {
        if (const std::string listed = mods["root"].str(); !listed.empty())
            return pathFrom(listed);
        // the folder the game reads: SA_MODS_DIR, mods_dir= in sa.ini, else <data>/mods (what tools/mods.py says too)
        return modsnative::root(gameBuild() / "sa.ini", savesFolder() / "mods");
    }

    void App::runModsNative(const std::string &kind, const std::string &title, const std::vector<std::string> &args)
    {
        std::string command = "(in the launcher, no tool)";
        for (const std::string &a : args)
            command += " " + a;
        const fs::path folder = modsFolder();
        runNativeJob(kind, title, command, [folder, args] { return modsnative::run(folder, args); });
    }

    void App::runNativeJob(const std::string &kind, const std::string &title, const std::string &command, std::function<modsnative::Outcome()> work)
    {
        if (busy())
            return;
        task = std::make_unique<Task>();
        task->kind = kind;
        task->title = title;
        task->startTime = m_now;
        openTaskLog(*task, tasklog::homeAsTilde(command), {});
        m_modsJob = std::make_unique<ModsJob>();
        ModsJob *job = m_modsJob.get();
        job->thread = std::thread([job, work = std::move(work)] {
            job->outcome = work();
            job->done = true;
            Process::wakeUi();
        });
    }

    // The Mods page's two entry points, on every build. Native (model/mods_native.h) on a phone and with --native-mods;
    // else tools/mods.py, which a build without tasks_tools.cpp (SA_NO_TOOLS: the phone set) does not have.
    void App::startModsList()
    {
        if (nativeMods())
            return runModsNative("mods_list", tr("Reading the mods"), {"list"});
#ifndef SA_NO_TOOLS
        runTool("mods_list", tr("Reading the mods"), {toolPath(root, "mods.py"), "list"});
#endif
    }

    void App::startModsCommand(const std::vector<std::string> &args, const std::string &title)
    {
        if (!busy())
        {
            modsNote.clear();
            modsError.clear();
            modsAsk.clear();
            modsAskArgs = args;
            modsAskArgs.insert(modsAskArgs.begin() + (args.empty() ? 0 : 1), "--big"); // used when the answer is a question
            modsAskTitle = title;
        }
        if (nativeMods())
            return runModsNative("mods", title, args);
#ifndef SA_NO_TOOLS
        std::vector<std::string> argv = {toolPath(root, "mods.py")};
        argv.insert(argv.end(), args.begin(), args.end());
        runTool("mods", title, argv);
#endif
    }

    fs::path App::androidPack() const { return paths.android / "out" / "GTASARecompiled-pack.sapack"; }

    bool App::buildCustom() const
    {
        std::error_code ec;
        return !fs::equivalent(build, root / "build", ec);
    }

    void App::cancelTask()
    {
        if (busy() && m_updateJob && m_updateJob->mode == UpdateJob::Mode::Apply)
        { // the self-update's thread: it stops what it runs (curl, tar, git) and puts everything back
            task->cancelled = true;
            m_updateJob->cancel = true;
            if (task->logFile)
                task->logFile->event("the person asked to stop: the update's work is stopped");
            return;
        }
        if (!busy() || !task->process)
            return;
        task->cancelled = true;
        if (task->logFile)
            task->logFile->event("the person asked to stop: the process tree is killed");
        task->process->kill();
    }

    // --mobile-fixture FILE: the Mobile page's answers from a file (tests, screenshots, docs): {"status": phone.py status --json,
    // "doctor": android.py doctor --json, "key": android.py key-status --json, "ios_devices": ios.py devices --json, "disc": bool,
    // "installed": bool, "chosen": serial, "ios_chosen": id, "open": words}. Nothing is asked of the tools. The real answers
    // of the tools are in tests/mobile_flow/ (tools/launcher_mobile_page_check.py runs the page on them).
    bool App::loadMobileFixture(const fs::path &file)
    {
        std::ifstream in(file, std::ios::binary);
        if (!in)
            return false;
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        bool ok = false;
        const Json j = Json::parse(text, &ok);
        if (!ok || !j.isObject())
            return false;
        phone = j["status"];
        mobileDoctor = j["doctor"];
        mobileKey = j["key"];
        iosDevices = j["ios_devices"];
        iosChosen = j["ios_chosen"].str();
        if (iosDevices.type() == Json::Type::Array)
        {
            // the device list is the tool's real answer; setup's answer (Xcode, signing) is not part of the fixtures: canned "ready"
            ios = j["ios_setup"].isObject() ? j["ios_setup"] : Json::parse("{\"result\": \"ok\", \"team\": \"TEAMID0000\"}");
            iosAsked = true;
        }
        // the iPhone / iPad steps' other facts: what setup printed, and what was done from the page
        iosLines.clear();
        for (size_t i = 0; i < j["ios_lines"].size(); ++i)
            iosLines.push_back(j["ios_lines"][i].str());
        iosBuilt = j["ios_built"].boolean();
        iosInstalledRun = j["ios_installed"].boolean();
        iosDiscPushed = j["ios_disc_done"].boolean();
        iosOpt = j["ios_opt"].str();
        disc.ok = j["disc"].boolean();
        phoneInstalledRun = j["installed"].boolean();
        phoneChosen = j["chosen"].str();
        mobileOpen = j["open"].str();
        phoneAsked = mobileDoctorAsked = mobileFixture = true;
        return true;
    }

    void App::chooseDisc(const fs::path &path, bool byScan)
    {
        DiscResult result = checkDisc(path);
        if (byScan && !result.ok)
        {
            // an image found by the scan that is cut off is still told to the player (nothing better was chosen): it is
            // what "error reading disk" in the game would come from
            if (result.code == "truncated" && !(discChecked && disc.ok))
            {
                iso = path;
                disc = result;
                discChecked = discFound = true;
            }
            return;
        }
        iso = path;
        disc = result;
        discChecked = true;
        discFound = byScan;
        if (disc.ok && !writeIsoToIni(path))
            say(trf("Couldn't write {0}. Is the folder read-only?", {pathText(gameBuild() / "sa.ini")}));
        if (!byScan)
        {
            // a check already out didn't know this disc yet: again, with it
            m_doctor.reset();
            doctorRunning = false;
            refresh();
        }
    }

    std::vector<fs::path> App::appOwnedFolders() const
    {
        std::vector<fs::path> out;
        if (!caps().spawnsGame) // a phone: Documents and the private storage are the app's own
        {
            out.push_back(knownFolder(Folder::Documents));
            out.push_back(knownFolder(Folder::LocalAppData));
            out.push_back(paths.home); // the app's game folder (SA_APP_DIR; Documents on iOS)
            out.push_back(paths.build);
        }
        else if (paths.homeMode())
            out.push_back(paths.home);
        return out;
    }

    bool App::discDeletable() const
    {
        std::error_code ec;
        return !iso.empty() && !documents::isUri(iso) && fs::is_regular_file(iso, ec) && insideFolders(iso, appOwnedFolders());
    }

    bool App::deleteChosenDisc()
    {
        std::string error;
        const std::string name = pathText(iso.filename());
        if (!deleteDiscFile(iso, appOwnedFolders(), error))
        {
            say(error);
            return false;
        }
        iso.clear();
        disc = DiscResult();
        discChecked = discFound = false;
        say(trf("Deleted {0}", {name}));
        refresh();
        scanForDisc(); // another image of the app's may be there
        return true;
    }

    void App::scanForDisc()
    {
        for (const fs::path &candidate : discCandidates(root))
        {
            chooseDisc(candidate, true);
            if (disc.ok)
                return;
        }
    }

    bool App::writeIsoToIni(const fs::path &path)
    {
        if (keepSettings)
            return true; // the self-test and screenshots never write into the build folder
        // the game keeps every line of sa.ini it doesn't own (src/settings), iso= among them
        const fs::path folder = gameBuild();
        const fs::path ini = folder / "sa.ini";
        std::vector<std::string> lines;
        {
            std::ifstream in(ini);
            std::string line;
            while (std::getline(in, line))
                if (line.rfind("iso=", 0) != 0)
                    lines.push_back(line);
        }
        lines.push_back("iso=" + pathText(path));
        std::error_code ec;
        fs::create_directories(folder, ec);
        std::ofstream out(ini, std::ios::trunc | std::ios::binary);
        for (const auto &l : lines)
            out << (l.empty() || l.back() != '\r' ? l : l.substr(0, l.size() - 1)) << "\n";
        return bool(out);
    }

    void App::stopGame()
    {
        if (!game || !gameRunning || gameStopAsked > 0)
            return;
        gameStopAsked = m_now > 0 ? m_now : 1e-3;
        gameKilled = false;
        game->requestClose();
    }

    bool App::play(std::string &error)
    {
        if (gameRunning)
            return true;
        if (!disc.ok)
        {
            error = tr("Choose your disc image first");
            return false;
        }
        // how the game starts: a process of its own (the desktop), or a handover to the platform (a phone)
        std::unique_ptr<GameLauncher> starter = makeGameLauncher(caps());
        const bool spawns = std::string_view(starter->name()) == "spawn";
        const fs::path exe = gameBuild() / gameExe();
        if (spawns && !fs::is_regular_file(exe))
        {
            error = trf("{0} isn't there. Build the game first.", {pathText(exe)});
            return false;
        }
        if (!spawns) // a phone: what is certain to fail is said here, not met as a black screen (model/readiness.h)
        {
            readiness::Inputs ready;
            const DiscResult now = checkDisc(iso); // the file may be gone or cut short since it was chosen
            ready.discOk = now.ok;
            ready.discProblem = now.message;
            ready.needsPack = caps().hasPackImport;
            if (ready.needsPack)
            {
                refreshPack(); // the folder as it is now
                ready.packReady = packStatus.ready();
                ready.packProblem = pack::line(packStatus);
            }
            if (const readiness::Verdict verdict = readiness::check(ready); verdict.blocksPlay)
            {
                if (!now.ok)
                    disc = now;
                error = verdict.line;
                return false;
            }
        }
        gameLog = gameBuild() / "run" / "launcher_game.log";
        {
            std::error_code ec;
            fs::create_directories(gameLog.parent_path(), ec);
        }
        GameLaunch launch;
        launch.exe = exe;
        launch.args = {pathText(iso)};
        launch.cwd = gameBuild();
        launch.disc = iso;
        if (caps().hasPackImport)
            launch.packDir = packFolder();
        // the native drawing paths are always on in the game itself (docs/SETTINGS.md); nothing is exported for them
        auto flag = [&](const char *name, bool on) {
            if (sa_env::isNonEmpty(name))
                return;
            launch.env.push_back({name, on ? "1" : "0"});
        };
        flag("SA_SKIP_MOVIES", settings.skipIntro); // the start-up movies (the game's own "Skip splash videos" row is overridden)
        for (const auto &kv : homeEnv()) // the data home: the game's sa.ini, saves, mods, logs (src/util/sa_home.h)
            launch.env.push_back(kv);
        if (os::kAndroid) // Lossless Scaling frame generation: the DLL the player chose here, and the switch when it is on. The
        {                 // app's own sa.ini is not this launcher's, so the choice travels as the game's own switches
            const sa_lsfg_store::Info dll = lsfgDll();
            if (dll.present && dll.looksLikeDll && !sa_env::isNonEmpty("SA_LSFG_DLL"))
            {
                launch.env.push_back({"SA_LSFG_DLL", pathText(sa_lsfg_store::dllPath(profileRoots().settings))});
                const LsfgChoice c = lsfgChoice();
                if (c.on && !sa_env::isNonEmpty("SA_LSFG"))
                {
                    launch.env.push_back({"SA_LSFG", "1"});
                    launch.env.push_back({"SA_LSFG_MULT", std::to_string(c.mult)});
                    launch.env.push_back({"SA_LSFG_FLOW", std::to_string(c.flow)});
                }
            }
        }
        if (spawns) // the game's "Exit to launcher" (src/platform/exit_game.cpp): who started it, to bring it back if it quit
        {
            launch.env.push_back({"SA_LAUNCHER_EXE", pathText(exePath())});
#ifdef _WIN32
            launch.env.push_back({"SA_LAUNCHER_PID", std::to_string(GetCurrentProcessId())});
#else
            launch.env.push_back({"SA_LAUNCHER_PID", std::to_string(getpid())});
#endif
        }
        launch.outputFile = gameLog;
        game = std::move(starter);
        if (!game->start(launch, error))
        {
            game.reset();
            return false;
        }
        // the header says what the game was told to load: the mods' on / off state and load order. Not read yet (the
        // player went straight to Play): read them now, the header is written when the list arrives
        m_bootCommand = pathText(exe) + " <disc image>";
        m_bootPending = false;
        bootLog.clear();
        if (!mods.isObject() && nativeMods()) // no tool to wait for: the list is read here (a folder's worth of stat calls)
        {
            const modsnative::Outcome list = modsnative::run(modsFolder(), {"list"});
            if (list.ok)
                mods = Json::parse(list.json);
        }
        if (mods.isObject() || !caps().runsTools)
            writeBootLog();
        else
        {
            m_bootPending = true;
            startModsList();
            if (!modsBusy()) // another task holds the slot: the header goes without the list
                writeBootLog();
        }
        gameRunning = true;
        gameEnded = false;
        gameStopAsked = 0;
        gameKilled = false;
        gameStart = m_now;
        gameStartWall = double(std::time(nullptr));
        abnormalAsk = false;
        abnormalReason.clear();
        return true;
    }

    void App::writeBootLog()
    {
        m_bootPending = false;
        bootLog = modlog::begin(modLogsFolder(), installedVersionText(), sourceVersion, mods, modsFolder(), m_bootCommand);
    }

    void App::checkGameEnd(bool stoppedByLauncher)
    {
        if (m_bootPending) // the game ended before the list came back: the header from what is known
            writeBootLog();
        std::error_code ec;
        std::string why, whyEnglish; // the second goes to the boot log, a bug-report file that stays English
        // a crash or freeze bundle written during this run (the game's crashes/ next to its sa.ini)
        for (const auto &e : fs::directory_iterator(gameBuild() / "crashes", ec))
        {
            const auto t = fs::last_write_time(e.path(), ec);
            const double secs = double(std::chrono::duration_cast<std::chrono::seconds>(
                                           t - fs::file_time_type::clock::now()).count()) + double(std::time(nullptr));
            if (!ec && e.is_directory(ec) && secs >= gameStartWall - 2)
            {
                const char *pattern = e.path().filename().string().rfind("freeze", 0) == 0 ? TR_NOOP("The game froze (report {0})")
                                                                                           : TR_NOOP("The game crashed (report {0})");
                why = textIn(true, pattern, {e.path().filename().string()});
                whyEnglish = textIn(false, pattern, {e.path().filename().string()});
            }
        }
        // a quit the player asked for whose shutdown outlasted the game's 3-second guard (platform::quitWatchdog: "[quit]
        // shutdown (...) had not finished") leaves the marker too, with exit code 0: that is no crash
        bool quitGuard = false;
        if (gameExit == 0)
        {
            const std::string out = readFile(gameLog);
            quitGuard = out.find("[quit] shutdown (", out.size() > 65536 ? out.size() - 65536 : 0) != std::string::npos;
        }
        if (why.empty() && fs::exists(gameBuild() / "logs" / ".running", ec) && !stoppedByLauncher && !quitGuard)
        {
            const char *pattern = TR_NOOP("The game didn't close normally. It may have hung or been killed.");
            why = textIn(true, pattern, {});
            whyEnglish = textIn(false, pattern, {});
        }
        if (why.empty() && gameExit != 0 && !stoppedByLauncher)
        {
            why = exitText(true, gameExit);
            whyEnglish = exitText(false, gameExit);
        }
        if (!why.empty())
        {
            abnormalReason = why;
            abnormalAsk = true;
        }
        modlog::finish(bootLog, gameLog, gameExit, whyEnglish, stoppedByLauncher, gameEnd - gameStart);
    }

    fs::path App::exportReport(const fs::path &folder, std::string &error) const
    {
        const fs::path src = pathFrom(reportResult["path"].str().empty() ? reportPath : reportResult["path"].str());
        std::error_code ec;
        if (src.empty() || !fs::is_regular_file(src, ec))
        {
            error = tr("The report is gone. Make it again.");
            return {};
        }
        fs::path dest = folder / src.filename();
        for (int n = 2; fs::exists(dest, ec); ++n)
            dest = folder / (src.stem().string() + "-" + std::to_string(n) + src.extension().string());
        fs::copy_file(src, dest, ec);
        if (ec)
        {
            error = ec.message();
            return {};
        }
        return dest;
    }

    std::string App::gameExitText() const { return exitText(true, gameExit); }

    bool App::shortcut(std::string &error)
    {
        const fs::path desktop = knownFolder(Folder::Desktop);
        if (desktop.empty())
        {
            error = tr("There's no Desktop folder.");
            return false;
        }
        return createShortcut(desktop / os::kShortcutName, exePath(), root, "GTA San Andreas Recompiled - launcher", error);
    }

    fs::path App::savesFolder() const
    {
        if (const char *dir = std::getenv("SA_DATA_DIR"); dir && *dir)
            return pathFrom(dir);
        if (homeMode()) // the data home's data/ (src/util/sa_home.h)
            return paths.data;
        // the game's own folder from before the data home (src/main.cpp dataDirectory): GTASARecomp/SA
        return knownFolder(Folder::LocalAppData) / "GTASARecomp" / "SA";
    }

    std::string App::next() const
    {
        if (!disc.ok)
            return "disc";
        if (!caps().runsTools) // nothing to build or check here: the game is there, or it comes as a pack
            return caps().hasPackImport && !packStatus.ready() ? "pack" : "play";
        if (doctorFailed())
            return "recheck";
        const std::string n = doctor["next"].str();
        if (n == "disc") // the doctor ran before the disc was chosen
            return doctorDone ? "build" : "";
        return n;
    }

    void App::loadSettings()
    {
        std::ifstream in(build / "launcher.ini");
        std::string line;
        while (std::getline(in, line))
        {
            line = trim(line);
            const size_t eq = line.find('=');
            if (eq == std::string::npos || line[0] == '#')
                continue;
            const std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
            if (key == "after_launch" && (value == "minimize" || value == "close" || value == "stay"))
                settings.afterLaunch = value;
            else if (key == "theme" && (value == "system" || value == "light" || value == "dark"))
                settings.theme = value;
            else if (key == "ui_size")
                settings.uiSize = std::clamp(std::atoi(value.c_str()), 70, 150);
            else if (key == "language")
                settings.language = value.empty() ? "system" : value;
            else if (key == "reduce_motion")
                settings.reduceMotion = value == "1";
            else if (key == "skip_intro")
                settings.skipIntro = value != "0";
            else if (key == "check_updates")
                settings.checkUpdates = value != "0";
            else if (key == "update_prerelease")
                settings.updatePrerelease = value == "1";
            else if (key == "update_channel")
                settings.updateChannel = value == "main" ? "main" : "releases";
            else if (key == "apk")
                apkPath = value;
        }
        applyLanguage();
    }

    // the language of the texts: SA_LANG (translators, screenshots), else the setting, else the OS's (core/i18n.h)
    void App::applyLanguage()
    {
        static bool started = false;
        const char *env = std::getenv("SA_LANG");
        const std::string want = env && *env ? env : settings.language;
        if (!started)
        {
            started = true;
            i18n::init(want, pathText(build / "lang"), systemLanguage());
        }
        else
            i18n::select(want, systemLanguage());
    }

    void App::saveSettings()
    {
        if (keepSettings)
            return;
        std::error_code ec;
        fs::create_directories(build, ec);
        // launcher.ini keeps every line it does not know (a newer launcher's keys, the player's comments): only ours change
        const std::vector<std::pair<std::string, std::string>> mine = {
            {"after_launch", settings.afterLaunch},
            {"language", settings.language},
            {"theme", settings.theme},
            {"ui_size", std::to_string(settings.uiSize)},
            {"reduce_motion", settings.reduceMotion ? "1" : "0"},
            {"skip_intro", settings.skipIntro ? "1" : "0"},
            {"check_updates", settings.checkUpdates ? "1" : "0"},
            {"update_prerelease", settings.updatePrerelease ? "1" : "0"},
            {"update_channel", settings.updateChannel},
            {"apk", apkPath}};
        std::string text = readFile(build / "launcher.ini");
        if (text.empty())
            text = "# the launcher's own settings (the game's are in sa.ini)\n";
        text = settings::profiles::setKeys(text, mine);
        const fs::path tmp = build / "launcher.ini.tmp";
        {
            std::ofstream out(tmp, std::ios::trunc | std::ios::binary);
            out << text;
            if (!out)
                return;
        }
        fs::rename(tmp, build / "launcher.ini", ec);
    }

    settings::profiles::Roots App::profileRoots() const { return {gameBuild(), savesFolder()}; }

    void App::refreshProfiles() { profileList = settings::profiles::list(profileRoots()); }

    // ---- the game's text language (sa.ini game.language) -----------------------------------------------------------------
    int App::gameLanguage()
    {
        if (keepSettings && gameLangRead)
            return gameLangValue;
        const fs::path ini = profileRoots().settings / "sa.ini";
        std::error_code ec;
        const auto stamp = fs::last_write_time(ini, ec); // the game or a profile load may have changed it: look again then
        if (!gameLangRead || (ec ? gameLangStamp != fs::file_time_type{} : stamp != gameLangStamp))
        {
            gameLangRead = true;
            gameLangStamp = ec ? fs::file_time_type{} : stamp;
            gameLangValue = 0;
            for (const auto &[k, v] : settings::profiles::parseIni(readFile(ini)))
                if (k == "game.language")
                    gameLangValue = std::max(0, std::min(5, std::atoi(v.c_str())));
        }
        return gameLangValue;
    }

    fs::path App::languagesFolder() const
    {
        if (const char *dir = std::getenv("SA_LANGUAGES_DIR"); dir && *dir)
            return pathFrom(dir);
        return savesFolder() / "languages";
    }

    unsigned App::gameLanguagesAvailable()
    {
        static const char *const files[] = {"AMERICAN.GXT", "FRENCH.GXT", "GERMAN.GXT", "ITALIAN.GXT", "SPANISH.GXT"};
        auto upper = [](std::string s) {
            for (char &c : s)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            return s;
        };
        if (langDiscFor != iso || langDiscMask == 0)
        {
            langDiscFor = iso;
            langDiscMask = 1; // American: what the game has when nothing says otherwise
            gtasa::IsoImage image;
            if (!iso.empty() && image.open(documents::openable(iso)))
            {
                langDiscMask = 0;
                for (int i = 0; i < 5; ++i)
                {
                    gtasa::IsoEntry e;
                    if (image.find(std::string("TEXT/") + files[i], e) && !e.isDirectory)
                        langDiscMask |= 1u << i;
                }
                if (langDiscMask == 0)
                    langDiscMask = 1;
            }
            langFolderAt = {};
        }
        const auto now = std::chrono::steady_clock::now();
        if (langFolderAt == std::chrono::steady_clock::time_point{} || now - langFolderAt > std::chrono::seconds(3))
        {
            langFolderAt = now;
            langFolderMask = 0;
            const fs::path base = languagesFolder();
            std::error_code ec;
            for (const fs::path &dir : {base, base / "TEXT", base / "text"})
                for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
                {
                    const std::string leaf = upper(pathText(it->path().filename()));
                    for (int i = 1; i < 5; ++i)
                        if (leaf == files[i] && it->is_regular_file(ec))
                            langFolderMask |= 1u << i;
                }
        }
        return langDiscMask | langFolderMask;
    }

    unsigned App::gameLanguagesOnDisc()
    {
        gameLanguagesAvailable();
        return langDiscMask;
    }

    namespace
    {
        const char *const kSlotFile[] = {"", "AMERICAN.GXT", "FRENCH.GXT", "GERMAN.GXT", "ITALIAN.GXT", "SPANISH.GXT"};
        const char *const kSlotKey[] = {"", "AMERICAN", "FRENCH", "GERMAN", "ITALIAN", "SPANISH"};
        constexpr uintmax_t kMaxTableBytes = 16u * 1024 * 1024;

        using sa_util::upper; // src/util/str.h

        // the .gxt in a folder (a mod's text/ folder, or the folder itself), at most three levels down; empty when none;
        // `many` when there is more than one (the player should pick the file)
        fs::path onlyGxt(const fs::path &dir, int depth, bool &many)
        {
            fs::path found;
            std::error_code ec;
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            {
                fs::path hit;
                if (it->is_regular_file(ec))
                {
                    if (upper(pathText(it->path().extension())) == ".GXT")
                        hit = it->path();
                }
                else if (depth > 0 && it->is_directory(ec))
                    hit = onlyGxt(it->path(), depth - 1, many);
                if (hit.empty())
                    continue;
                if (!found.empty())
                    many = true;
                found = hit;
            }
            return found;
        }

        std::vector<std::pair<std::string, std::string>> readNames(const fs::path &file)
        {
            std::vector<std::pair<std::string, std::string>> out;
            std::istringstream in(readFile(file));
            std::string line;
            while (std::getline(in, line))
            {
                const size_t eq = line.find('=');
                if (eq == std::string::npos || eq == 0)
                    continue;
                std::string v = line.substr(eq + 1);
                while (!v.empty() && (v.back() == '\r' || v.back() == ' '))
                    v.pop_back();
                out.push_back({line.substr(0, eq), v});
            }
            return out;
        }

        // names.ini without `value`'s line, plus `name` for it when given (the file goes when it would be empty)
        void writeNames(const fs::path &base, int value, const std::string &name)
        {
            std::string text;
            for (const auto &[k, v] : readNames(base / "names.ini"))
                if (k != kSlotKey[value])
                    text += k + "=" + v + "\n";
            if (!name.empty())
                text += std::string(kSlotKey[value]) + "=" + name + "\n";
            std::error_code ec;
            if (text.empty())
                fs::remove(base / "names.ini", ec);
            else
            {
                std::ofstream out(base / "names.ini", std::ios::binary | std::ios::trunc);
                out << text;
            }
        }

        // the slot's file in the languages folder, under any case, in the folder or its TEXT sub folder: removed; true if one was
        bool removeSlotFiles(const fs::path &base, int value)
        {
            bool any = false;
            std::error_code ec;
            for (const fs::path &dir : {base, base / "TEXT", base / "text"})
                for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
                    if (upper(pathText(it->path().filename())) == kSlotFile[value] && fs::remove(it->path(), ec))
                        any = true;
            return any;
        }
    }

    std::string App::gameLanguageName(int value)
    {
        if (value < 2 || value > 5)
            return {};
        const auto now = std::chrono::steady_clock::now();
        if (langNamesAt == std::chrono::steady_clock::time_point{} || now - langNamesAt > std::chrono::seconds(3))
        {
            langNamesAt = now;
            for (std::string &n : langNames)
                n.clear();
            for (const auto &[k, v] : readNames(languagesFolder() / "names.ini"))
                for (int i = 2; i <= 5; ++i)
                    if (k == kSlotKey[i])
                        langNames[i] = v;
        }
        return langNames[value];
    }

    bool App::installGameLanguage(const fs::path &sourceIn, int value, const std::string &nameIn, std::string &error)
    {
        if (value < 2 || value > 5)
        {
            error = tr("Choose one of the four slots.");
            return false;
        }
        if (gameLanguagesOnDisc() >> (value - 1) & 1u)
        {
            error = tr("Your disc has this language itself: it is never replaced.");
            return false;
        }
        fs::path source = documents::openable(sourceIn);
        std::error_code ec;
        if (fs::is_directory(source, ec))
        {
            bool many = false;
            const fs::path hit = onlyGxt(source, 3, many);
            if (hit.empty() || many)
            {
                error = hit.empty() ? tr("No .gxt text file in that folder.") : tr("More than one .gxt file in that folder: choose the file itself.");
                return false;
            }
            source = hit;
        }
        const uintmax_t size = fs::is_regular_file(source, ec) ? fs::file_size(source, ec) : 0;
        const std::string bytes = size >= 16 && size <= kMaxTableBytes ? readFile(source) : std::string();
        // a GXT v4 table starts with its version word and "TABL" (the game's own check: src/game/sa_mods.cpp)
        if (bytes.size() < 16 || bytes.compare(4, 4, "TABL") != 0)
        {
            error = tr("That isn't a GXT text file.");
            return false;
        }
        const fs::path base = languagesFolder();
        fs::create_directories(base, ec);
        removeSlotFiles(base, value); // a file of that slot under another case, or in TEXT/, would win or confuse
        const fs::path target = base / kSlotFile[value];
        const fs::path tmp = base / (std::string(kSlotFile[value]) + ".tmp");
        bool ok = false;
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            ok = static_cast<bool>(out);
        }
        if (ok)
        {
            fs::rename(tmp, target, ec);
            ok = !ec;
        }
        if (!ok)
        {
            fs::remove(tmp, ec);
            error = tr("Couldn't write the file to the languages folder.");
            return false;
        }
        // the name: one line per slot in names.ini ("FRENCH=Name"); no `=` or line break, no space around it
        std::string name;
        for (char c : nameIn)
            if (c != '=' && c != '\n' && c != '\r')
                name += c;
        const size_t first = name.find_first_not_of(' ');
        name = first == std::string::npos ? std::string() : name.substr(first, name.find_last_not_of(' ') - first + 1);
        writeNames(base, value, name);
        langFolderAt = {}; // the folder is looked at again at once
        langNamesAt = {};
        return true;
    }

    bool App::removeGameLanguage(int value)
    {
        if (value < 2 || value > 5)
            return false;
        const fs::path base = languagesFolder();
        const bool any = removeSlotFiles(base, value);
        writeNames(base, value, {});
        langFolderAt = {};
        langNamesAt = {};
        return any;
    }

    bool App::setGameLanguage(int value)
    {
        value = std::max(0, std::min(5, value));
        if (keepSettings) // screenshots and tests: nothing is written, the choice lasts for this run
        {
            gameLangRead = true;
            gameLangStamp = fs::file_time_type{};
            gameLangValue = value;
            return true;
        }
        const fs::path ini = profileRoots().settings / "sa.ini";
        std::string text = readFile(ini);
        std::vector<std::pair<std::string, std::string>> keys = {{"game.language", std::to_string(value)}};
        // a file without any setting is a new install for the game: it gets its mark too, or the one line below would make
        // it look like an install from before the first-install defaults (settings.cpp)
        if (settings::profiles::parseIni(text).empty())
            keys.push_back({"defaults.version", std::to_string(settings::profiles::kDefaultsVersion)});
        if (!writeGameIni(settings::profiles::setKeys(text, keys)))
            return false;
        gameLangRead = false;
        return true;
    }

    bool App::writeGameIni(const std::string &text)
    {
        const fs::path ini = profileRoots().settings / "sa.ini";
        std::error_code ec;
        fs::create_directories(ini.parent_path(), ec);
        const fs::path tmp = ini.parent_path() / "sa.ini.tmp";
        {
            std::ofstream out(tmp, std::ios::trunc | std::ios::binary);
            out << text;
            if (!out)
                return false;
        }
        fs::rename(tmp, ini, ec);
        return !ec;
    }

    // ---- Lossless Scaling frame generation (Settings > Graphics, Android) -----------------------------------------------------
    App::LsfgChoice App::lsfgChoice()
    {
        LsfgChoice c;
        for (const auto &[k, v] : settings::profiles::parseIni(readFile(profileRoots().settings / "sa.ini")))
        {
            if (k == "display.lsfg")
                c.on = std::atoi(v.c_str()) != 0;
            else if (k == "display.lsfg_mult")
                c.mult = std::max(2, std::min(4, std::atoi(v.c_str())));
            else if (k == "display.lsfg_flow")
                c.flow = std::max(25, std::min(100, std::atoi(v.c_str())));
        }
        return c;
    }

    bool App::setLsfgChoice(const LsfgChoice &c)
    {
        const fs::path ini = profileRoots().settings / "sa.ini";
        std::string text = readFile(ini);
        std::vector<std::pair<std::string, std::string>> keys = {{"display.lsfg", c.on ? "1" : "0"},
                                                                 {"display.lsfg_mult", std::to_string(c.mult)},
                                                                 {"display.lsfg_flow", std::to_string(c.flow)}};
        if (c.on)
            keys.push_back({"display.frame_interp", "0"}); // one in-between mechanism at a time
        if (settings::profiles::parseIni(text).empty())
            keys.push_back({"defaults.version", std::to_string(settings::profiles::kDefaultsVersion)});
        return writeGameIni(settings::profiles::setKeys(text, keys));
    }

    sa_lsfg_store::Info App::lsfgDll() { return sa_lsfg_store::lsfgInfo(profileRoots().settings); }

    bool App::installLsfgDll(const fs::path &sourceIn, std::string &error)
    {
        const fs::path source = documents::openable(sourceIn);
        std::error_code ec;
        const uintmax_t size = fs::is_regular_file(source, ec) ? fs::file_size(source, ec) : 0;
        if (size == 0 || size > (64u << 20))
        {
            error = tr("That file can't be read or is too big to be Lossless.dll.");
            return false;
        }
        const std::string bytes = readFile(source);
        const std::string why = sa_lsfg_store::install(profileRoots().settings, bytes, documents::displayName(sourceIn));
        if (!why.empty())
        {
            error = tr(why.c_str());
            return false;
        }
        return true;
    }

    void App::removeLsfgDll()
    {
        sa_lsfg_store::removeCopy(profileRoots().settings);
        LsfgChoice c = lsfgChoice();
        c.on = false; // nothing to generate with
        setLsfgChoice(c);
    }

    // ---- the Graphics block (model/graphics.h) ---------------------------------------------------------------------------
    const graphics::Probe &App::graphicsProbe()
    {
        const auto now = std::chrono::steady_clock::now();
        if (gfxAt != std::chrono::steady_clock::time_point{} && now - gfxAt < std::chrono::seconds(3))
            return gfxProbe;
        gfxAt = now;
        if (!gfxGpusRead && os::kWindows) // DXGI's list of cards: once per run (a few ms; no NVIDIA DLL is loaded)
        {
            gfxGpus = graphics::adapters();
            gfxGpusRead = true;
        }
        gfxProbe = graphics::readProbe(gameBuild(), gameExe(), root, os::kWindows && caps().spawnsGame, gfxGpus, gfxGpusRead);
        gfxProbe.mac = os::kMac && caps().spawnsGame; // [sa] M1
        if (gfxKept)
            gfxProbe.choices = gfxKeptChoices;
        return gfxProbe;
    }

    bool App::setGraphics(const graphics::Choices &choices)
    {
        gfxAt = {};
        if (keepSettings) // screenshots and tests: nothing is written, the choice lasts for this run
        {
            gfxKept = true;
            gfxKeptChoices = choices;
            return true;
        }
        return writeGameIni(graphics::writeChoices(readFile(profileRoots().settings / "sa.ini"), choices));
    }

    void App::profileAction(const std::string &verb, const std::string &name, const std::string &arg)
    {
        namespace P = settings::profiles;
        const P::Roots r = profileRoots();
        std::string err, used;
        bool ok = false;
        std::string msg;
        if (keepSettings)
        {
            profileMessage = tr("Not available in this mode.");
            return;
        }
        if (verb == "save")
            ok = P::save(r, name, sourceVersion.substr(0, sourceVersion.find(' ')), err), msg = trf("Saved {0}", {name});
        else if (verb == "load")
            ok = P::load(r, name, err), msg = trf("Loaded {0}. Your old settings are backed up.", {name});
        else if (verb == "delete")
            ok = P::remove(r, name, err), msg = trf("Deleted {0}", {name});
        else if (verb == "rename")
            ok = P::rename(r, name, arg, err), msg = trf("Renamed to {0}", {arg});
        else if (verb == "default")
            ok = P::setDefault(r, name, err), msg = name.empty() ? tr("No default profile") : trf("{0} is the default profile", {name});
        else if (verb == "export")
        {
            const fs::path file = P::exportsDir(r) / (P::slugFor(name) + ".json");
            ok = P::exportTo(r, name, file, err), msg = trf("Exported to {0}", {pathText(file)});
            if (ok)
                openFolder(file.parent_path());
        }
        else if (verb == "import")
        {
            std::vector<fs::path> files;
            std::error_code ec;
            fs::create_directories(P::importsDir(r), ec);
            for (const auto &e : fs::directory_iterator(P::importsDir(r), ec))
                if (e.is_regular_file(ec) && e.path().extension() == ".json")
                    files.push_back(e.path());
            std::sort(files.begin(), files.end());
            ok = !files.empty();
            if (!ok)
                err = trf("No .json files in {0}", {pathText(P::importsDir(r))});
            std::string done;
            for (const fs::path &f : files)
            {
                if (!(ok = P::importFrom(r, f, used, err)))
                    break;
                done += (done.empty() ? "" : ", ") + used;
            }
            msg = trf("Imported {0}", {done});
        }
        else if (verb == "restore")
        {
            const auto all = P::listBackups(r);
            ok = !all.empty() && P::restoreBackup(r, all.front(), err);
            if (all.empty())
                err = tr("No backups yet");
            msg = trf("Restored {0}", {all.empty() ? std::string() : all.front()});
            if (ok)
                loadSettings();
        }
        profileMessage = ok ? msg : trf("Couldn't do that: {0}", {err});
        refreshProfiles();
    }

    std::string App::installedVersionText() const
    {
        if (root.empty())
            return sourceVersion;
        const std::string v = trim(readFile(root / "VERSION"));
        return v.substr(0, v.find('\n'));
    }

    bool App::updateBanner() const { return update::shouldShowBanner(updateResult, updateState); }

    void App::dismissUpdate()
    {
        updateState.dismissedTag = updateResult.release.tag;
        if (!keepSettings)
            update::saveState(gameBuild() / "update_check.json", updateState);
    }

    void App::openUpdatePage() const
    {
        if (update::pageUrlAllowed(updateResult.release.pageUrl))
            openUrl(updateResult.release.pageUrl);
    }

    void App::setUpdateChannel(const std::string &channel)
    {
        const std::string value = channel == "main" ? "main" : "releases";
        if (settings.updateChannel == value)
            return;
        settings.updateChannel = value;
        saveSettings();
        updateResult = update::Result();
        updateStatus.clear();
        updatePanelOpen = false;
        updateFactsReady = false;
        if (!updateChecking)
            startUpdateCheck(true); // the other channel has another answer: ask now
    }

    bool App::updateAvailable() const
    {
        return caps().runsTools && caps().hasUpdateCheck && updateResult.outcome == update::Outcome::Available;
    }

    App::UpdateHash App::updateHashState() const
    {
        if (!update::hashFromNotes(updateResult.release.rawNotes).empty())
            return UpdateHash::Listed;
        if (!updateResult.release.fromMain && update::sidecarAsset(updateResult.release))
            return UpdateHash::InAsset;
        return UpdateHash::Unlisted;
    }

    bool App::updateToolchainOk() const
    {
        if (!doctor.isObject())
            return true;
        const Json &c = doctor["compiler"];
        return !c.isObject() || c["ok"].boolean(true);
    }

    std::string App::updateToolchainMessage() const { return doctor["compiler"]["message"].str(); }

    void App::startUpdateCheck(bool manual)
    {
        // SA_UPDATE_CHECK=0: never (tests, CI, offline machines)
        if (!caps().hasUpdateCheck || sa_env::off("SA_UPDATE_CHECK") || updateChecking || (keepSettings && !manual))
            return;
        updateState = update::loadState(gameBuild() / "update_check.json");
        const int64_t now = int64_t(std::time(nullptr));
        // another channel than the last answer was for (launcher.ini edited, or the setting changed): ask now
        const std::string want = update::channelText(updateChannelValue());
        const bool channelChanged = updateState.lastChannel != want && !(updateState.lastChannel.empty() && want == std::string("releases"));
        if (!manual && !channelChanged && !update::shouldCheck(settings.checkUpdates, now, updateState))
            return;
        m_updateBody = gameBuild() / "update_check.body";
        m_updateAsked = updateChannelValue();
        std::error_code ec;
        fs::remove(m_updateBody, ec);
        // one plain GET, no cookies, no account, a generic User-Agent; a short limit so a dead network costs seconds
        const bool main = m_updateAsked == update::Channel::Main;
        std::vector<std::string> argv = {"curl", "-sS", "-L", "--proto", update::testApiActive() ? "=https,http" : "=https", "--proto-redir",
                                         update::testApiActive() ? "=https,http" : "=https", "--max-time", std::to_string(update::kTimeoutSeconds),
                                         "--connect-timeout", std::to_string(update::kTimeoutSeconds - 1), "-A", update::kUserAgent, "-H",
                                         main ? "Accept: application/vnd.github.sha" : "Accept: application/vnd.github+json", "-o",
                                         pathText(m_updateBody), "-w", "%{http_code}",
                                         main ? update::mainShaUrl() : update::url(settings.updatePrerelease)};
        m_update = std::make_unique<Process>();
        Process::Options options;
        std::string error;
        if (!m_update->start(argv, options, error))
        { // no curl: the same as no network
            m_update.reset();
            updateResult = update::evaluate(0, "", update::installedVersion(readFile(root / "VERSION")), settings.updatePrerelease);
            updateState = update::afterCheck(updateState, now, updateResult);
            updateState.lastChannel = update::channelText(m_updateAsked);
            updateChecked = true;
            updateStatus = tr("Couldn't check for updates");
            if (!keepSettings)
                update::saveState(gameBuild() / "update_check.json", updateState);
            return;
        }
        updateChecking = true;
        updateStatus.clear();
    }
}