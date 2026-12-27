// The launcher's state, platform-neutral: the Task a tool run fills in (stages, progress, errors, the result), what a
// finished task changes, the disc, the settings and profiles, the update check, starting and ending the game, and the
// readings of the mods folder. It never builds a command line: that is tasks_tools.cpp (the Python tools), which the
// phones' launcher does not have.
#include "tasks.h"
#include "compat.h" // [stories] the single compatibility switches

#include "game_part.h"
#include "library_preferences.h"
#include "util/playtime.h"
#include "util/env.h"
#include "util/launcher_link.h"
#include "util/file_io.h"
#include "util/u8path.h"
#include "util/str.h" // environment switches: the one parser (docs/HELPERS.md)
#include "tasks_internal.h"

#include "core/i18n.h"
#include "core/library.h"
#include "build_clean.h"
#include "core/text.h"
#include "disc_shrink.h"
#include "documents.h"
#include "os.h"
#include "phone_home.h"
#include "phone_hooks.h"
#include "recomp_play.h"
#include "system.h"
#include "modlog.h"
#include "mod_packs.h"
#include "offline.h"
#include "readiness.h"
#include "disc/iso_image.h"
#include "core/text/gxt.h" // a text table of the PC version
#include "core/input/tool_keys_core.h"
#include "core/mods/mod_limits.h" // freeBytesAt
#include "net/protocol.h"
#include "platform/key_name.h"
#include "platform/touch/touch_json.h" // a JSON file read and written
#include "settings/profiles.h"

#ifdef _WIN32
#include <utility>
#include <windows.h>
#endif

#ifndef _WIN32
#include <unistd.h>
#endif

#ifdef __ANDROID__
#include "../../src/android/https_android.h"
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
        constexpr const char *kEventPrefix = core::kGame.eventPrefix; // the tools' toolchain.py EVENT_PREFIX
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
                 TR_NOOP("Only {0} PS2 USA {1} works.")}},
            {"download_failed", {TR_NOOP("A download failed"),
                 TR_NOOP("The first build downloads some libraries. Check your connection and try again.")}},
            {"network", {TR_NOOP("No connection"),
                 TR_NOOP("Check your internet connection, then try again.")}},
            {"missing_dll", {TR_NOOP("A program is missing a library"),
                 TR_NOOP("Build again. If it comes back, make a report to get help.")}},
            {"vcvars_failed", {TR_NOOP("Visual Studio couldn't be used"),
                 TR_NOOP("Open the Visual Studio Installer and choose More > Repair.")}},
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
            {"path_sign", {TR_NOOP("A sign in a folder's name stops the build"),
                 TR_NOOP("Use a folder without the signs & ^ and ; in its path.")}},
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
            {"no_game", {TR_NOOP("The game's code isn't ready yet"), // tools/ios.py: nothing known about how to make this game's app
                 TR_NOOP("Open the log to see why, or make a report to get help.")}},
            {"no_generated_code", {TR_NOOP("The game's code isn't ready yet"),
                 TR_NOOP("Choose your disc, then build again.")}},
            {"cpu_unsupported", {TR_NOOP("This processor is too old for the game"),
                 TR_NOOP("The game needs a newer processor (SSE4.2 or Apple Silicon).")}},
#ifdef __ANDROID__
            // the phone's own build (the recompiler and the compiler run on the phone): issues #13 and #15, a Cortex-A53 / A73 phone
            {"illegal_instruction", {TR_NOOP("A program used an instruction this phone's processor doesn't have"),
                 TR_NOOP("Update the app to the newest version and try again: older versions were built for newer phones only. If it stops the same way, make a report from the Logs page.")}},
#else
            {"illegal_instruction", {TR_NOOP("A program used an instruction this processor doesn't have"),
                 TR_NOOP("Build again so it matches this computer's processor.")}},
#endif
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
            // the compiled game's backup (tools/game_backup.py)
            {"backup_damaged", {TR_NOOP("This isn't a whole backup of the compiled game"),
                 TR_NOOP("Choose the file that \"Back up\" made. Nothing was changed.")}},
            {"backup_other_game", {TR_NOOP("This backup is of another game"),
                 TR_NOOP("Choose this game's own backup. Nothing was changed.")}},
            {"backup_other_system", {TR_NOOP("This backup is for another kind of computer"),
                 TR_NOOP("It only works on the same system and processor. Build the game here instead. Nothing was changed.")}},
            {"backup_version", {TR_NOOP("This backup is from another version"),
                 TR_NOOP("This version needs a new build: build the game in Setup. Nothing was changed.")}},
            {"backup_not_built", {TR_NOOP("The game isn't built for this version yet"),
                 TR_NOOP("Build it in Setup first, then back it up.")}},
            {"backup_folder", {TR_NOOP("The backup can't be saved there"),
                 TR_NOOP("Choose another folder.")}},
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
            {"table_layout", {TR_NOOP("The game's code is out of date"), // the game's tables elsewhere than the app has them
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
            {"no_app_file", {TR_NOOP("Choose the iPhone app first"),
                 TR_NOOP("It is the .ipa on the release page.")}},
            {"app_file", {TR_NOOP("The iPhone app and your game don't fit together"),
                 TR_NOOP("Take the .ipa and this program from the same release, then try again.")}},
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
            case 4: return textIn(translated, TR_NOOP("Only {0} PS2 USA {1} works."), {core::openTitle().discName, core::openTitle().version});
            case 5: return textIn(translated, TR_NOOP("The game couldn't start graphics or sound."), {});
            default: break;
            }
#ifndef _WIN32
            // a death by signal N is 128 + N (model/process_posix.cpp)
            if (gameExit > 128 && gameExit < 128 + 32)
            {
                const int sig = gameExit - 128;
#ifdef __ANDROID__
                // the game on a phone: its code (the app, or a pack made for newer phones) uses an instruction this processor lacks
                if (sig == 4)
                    return textIn(translated, TR_NOOP("The game stopped on an instruction this phone's processor doesn't have. Update the app and try again. If it stops the same way, make a report from the Logs page."), {});
#endif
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
        static std::map<const ErrorHelp *, std::string> fixes;
        ErrorHelp &e = shown[raw];
        e.title = tr(raw->title).c_str();
        fixes[raw] = trf(raw->fix, {core::openTitle().discName, core::openTitle().version}); // only the wrong disc's text has the two
        e.fix = fixes[raw].c_str();
        return e;
    }

    std::vector<std::pair<std::string, std::string>> App::homeEnv() const
    {
        std::vector<std::pair<std::string, std::string>> env = {{"RECOMP_GAME", core::kGame.id}}; // which game a shared tool works for (tools/games.py)
        if (homeMode() && !std::getenv("SA_HOME"))
            env.push_back({"SA_HOME", pathText(paths.home)});
        if (!bundledSource.empty())
            env.push_back({"PYTHONDONTWRITEBYTECODE", "1"});
        return env;
    }

    bool App::init(std::string &error)
    {
        // The standalone library has no game source, disc or game-specific setup tasks.
        if (phone::libraryHost() || (caps().runsTools && sa_env::isNonEmpty("DT_BOOTSTRAP")))
        {
            paths.home = paths.build = build = phone::libraryHost() ? pathFrom(sa_env::strOr("DT_SHARED_ROOT"))
                                                                   : pathFrom(sa_env::strOr("DT_STORE")).parent_path();
            if (!build.is_absolute())
            {
                error = tr("Setup needed");
                return false;
            }
            loadSettings();
            // [sa] Import the first Android preview's sync opt-out before the
            // first bulletin request. An existing shared preference wins.
            if (phone::libraryHost() && !keepSettings)
            {
                const auto file = library::preferencesFile();
                std::error_code ec;
                if (!file.empty() && !fs::exists(file, ec) && !ec && phone::appHooks()->libraryCommand("old-sync") == "0")
                {
                    settings.checkLauncherUpdates = settings.autoCatalogue = false;
                    saveSettings();
                }
            }
            doctorDone = true;
            return true;
        }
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
        // Documents, the Android app's private files/, where sa.ini lives) and no tools, so no source is not an error there
        core::modkinds::use(core::kGame.modKinds); // the installer and the list count what the game counts
        const bool standalone = root.empty() && bundledSource.empty() && !caps().runsTools;
        if (root.empty() && bundledSource.empty() && !standalone)
        {
            error = trf("{0} can't find the game's source. Keep it in the project folder, or use the packaged app. Started from {1}.",
                        {os::launcherExe(), pathText(exePath().parent_path())});
            return false;
        }
        // A managed version is immutable. Updating this project in place would
        // also replace the previous installation selected for rollback.
        if (!root.empty() && caps().runsTools && fs::is_regular_file(root / ".disctailor-package"))
        {
            Caps c = caps();
            c.hasUpdateCheck = false;
            setCaps(c);
        }
        // [sa] [shared] a folder RecompLauncher installed, opened by hand: its data folder and build (recomp_link.h)
        if (!root.empty() && caps().runsTools)
            if (const auto vars = recomp_link::linkedVars(root, *core::kTitles[0].dataFolder, core::kGame.buildEnv, core::kGame.dataEnv); !vars.empty())
            {
                recomp_link::apply(vars);
                Caps c = caps();
                c.hasUpdateCheck = false;
                setCaps(c);
            }
        // where everything of the player's lives (src/util/sa_home.h; tools/sa_paths.py the same in Python)
        if (core::kGame.buildFolder && !standalone) // built in the source folder, its data where its program puts it
        {
            paths = sa_home::Paths();
            paths.mode = "legacy"; // no data home of San Andreas
            const std::string chosen = sa_env::strOr(core::kGame.buildEnv);
            const std::string pointed = trim(readFile(root / core::kGame.buildPointer));
            paths.android = root / core::kGame.phoneBuild;
            paths.build = !chosen.empty() ? pathFrom(chosen) : !pointed.empty() ? pathFrom(pointed) : root / core::kGame.buildFolder;
            paths.home = titleData(core::openTitle());
            if (chosen.empty() && pointed.empty())
                bringSettings(paths.build);
        }
        else if (core::kGame.dataFolder && !(standalone && os::kAndroid)) // a game with a folder of its own, the one its program uses
        {
            paths = sa_home::Paths();
            paths.mode = "legacy"; // no data home of San Andreas
            const std::string chosen = sa_env::strOr(core::kGame.dataEnv);
            paths.build = paths.home = chosen.empty() ? knownFolder(Folder::LocalAppData) / core::kGame.dataFolder : pathFrom(chosen); // (a phone's app)
        }
        else if (standalone)
        {
            const char *appDir = std::getenv("SA_APP_DIR");
            paths = sa_home::Paths();
            paths.mode = "legacy"; // the settings next to the game, the saves where the game puts them (no data home)
            const fs::path own = os::kAndroid ? knownFolder(Folder::LocalAppData) : knownFolder(Folder::Documents); // the game's folder (SAActivity: SA_APP_DIR)
            paths.build = paths.home = appDir && *appDir ? pathFrom(appDir) : own;
            if (os::kAndroid)
                phonehome::bringOver(knownFolder(Folder::Documents), paths.build);
        }
        else
            paths = sa_home::resolve(root);
        // a launcher built in the data home's copy of the source (an AppImage after an update) keeps that copy's one path,
        // which may be a link around a space in the real one
        if (std::error_code same; !root.empty() && fs::equivalent(root, paths.source, same))
            root = paths.source;
        build = paths.build;

        if (caps().runsTools && (!findPython(error) || !syncBundledSource(error)))
            return false;
        loadFolder();
        if (caps().hasPackImport)
            refreshPack();
        return true;
    }

    // The first start with a build folder of the game's own (build/<game>): the settings its releases kept right in build/ come along,
    // once, by copying. Only when a title's settings file is there: another game's build/ says nothing about this one.
    void App::bringSettings(const fs::path &to) const
    {
        std::error_code ec;
        const fs::path from = root / "build";
        bool was = false;
        auto bring = [&](const fs::path &rel) {
            if (!fs::is_regular_file(from / rel, ec) || fs::exists(to / rel, ec))
                return;
            fs::create_directories((to / rel).parent_path(), ec);
            fs::copy_file(from / rel, to / rel, ec);
        };
        for (const core::Title &t : core::kTitles)
        {
            const fs::path file = fs::path(t.buildFolder) / core::kGame.settingsFile;
            was = was || fs::is_regular_file(from / file, ec);
            bring(file);
        }
        if (was)
            bring("launcher.ini");
        if (const fs::path own = paths.home / "launcher.ini", now = to / "launcher.ini"; // Bully's first launchers kept theirs with the saves
            core::kGame.playsInData && fs::is_regular_file(own, ec) && !fs::exists(now, ec))
        {
            fs::create_directories(to, ec);
            fs::copy_file(own, now, ec);
        }
    }

    // ---- the titles (core/game.h kTitles) ----------------------------------------------------------------------------------
    fs::path App::titleBuild(const core::Title &t) const
    {
        if (!caps().runsTools) // a phone: one folder, one settings file
            return build;
        // (the variable names the shown title's own folder, as the tools read it)
        if (!core::kGame.buildFolder || !*t.buildFolder || sa_env::isNonEmpty(core::kGame.buildEnv))
            return build;
        return build / t.buildFolder;
    }

    fs::path App::titleData(const core::Title &t) const
    {
        if (const std::string dir = sa_env::strOr(core::kGame.dataEnv); !dir.empty())
            return pathFrom(dir);
        if (os::kAndroid && !caps().runsTools) // the app's private folder
            return build / t.phoneData;
        // RecompLauncher's own folder for this game's data holds each title's
        const std::string managed = *t.dataFolder ? sa_env::strOr("RECOMPLAUNCHER_DATA") : std::string();
        const fs::path usual = knownFolder(Folder::LocalAppData) / core::kGame.dataFolder;
        const fs::path base = !managed.empty() ? pathFrom(managed) : sa_home::userDataFolder(core::kGame.dataFolder, nullptr, usual); // (or the folder the player chose)
        return *t.dataFolder ? base / t.dataFolder : base;
    }

    App::DataPlace App::dataPlace() const
    {
        if (sa_env::isNonEmpty(core::kGame.dataEnv) || (*core::openTitle().dataFolder && sa_env::isNonEmpty("RECOMPLAUNCHER_DATA")))
            return DataPlace::Fixed;
        const fs::path usual = knownFolder(Folder::LocalAppData) / core::kGame.dataFolder;
        return sa_home::readTrimmed(usual / sa_home::kLocation).empty() ? DataPlace::Usual : DataPlace::Chosen;
    }

    bool App::hasTabs() const { return core::kTitleCount > 1 || gamePart().tab(); }

    bool App::canSwitch(std::string *why) const
    {
        if (why && gameRunning)
            *why = tr("Close the game first.");
        else if (why && busy())
            *why = trf("Wait for \"{0}\" to finish.", {task->title});
        return !busy() && !gameRunning;
    }

    bool App::selectTitle(std::string_view id)
    {
        const core::Title *t = core::titleById(id);
        if (!t || (id == gameId && !partTab))
            return t != nullptr;
        if (!canSwitch())
            return false;
        partTab = false;
        m_titleChosen = true;
        if (id == gameId)
        {
            saveSettings();
            return true;
        }
        core::g_titleShown = int(t - core::kTitles);
        gameId = t->id;
        playedRead = {}; // a data-folder override can point two titles at the same folder
        m_doctor.reset(); // a check still out was the other title's
        doctorRunning = false;
        m_knownDiscs.clear();
        mods = modsResult = Json(); // each title has its own: read again by the Mods page
        modsError.clear();
        modsNote.clear();
        gameEnded = false;
        phoneAsked = phoneInstalledRun = false; // each title has its own game pack
        if (caps().hasPackImport)
            refreshPack();
        dismissTask();
        saveSettings();
        loadGame();
        refreshProfiles();
        return true;
    }

    bool App::selectPartTab()
    {
        if (partTab || !gamePart().tab())
            return partTab;
        if (!canSwitch() || !selectTitle(core::kTitles[0].id)) // the first title is the one in front
            return false;
        partTab = true;
        saveSettings();
        return true;
    }

    fs::path App::knownDisc(const core::Title &t)
    {
        if (gameId == t.id)
            return disc.ok ? iso : fs::path();
        if (const auto it = m_knownDiscs.find(t.id); it != m_knownDiscs.end())
            return it->second;
        auto good = [&](const fs::path &p) {
            if (p.empty())
                return false;
            const DiscResult r = checkDisc(p);
            return r.ok && r.game == t.id;
        };
        fs::path found = savedIso(titleBuild(t), t);
        if (!good(found))
            found = pathFrom(sa_env::strOr(t.isoEnv));
        if (!good(found))
        {
            found.clear();
            for (const fs::path &candidate : discCandidates(root, t))
                if (good(candidate))
                {
                    found = candidate;
                    break;
                }
        }
        m_knownDiscs[t.id] = found;
        return found;
    }

    bool App::titleSetUp(const core::Title &t) { return titleBuilt(t) && m_setUp[t.id].ready; }

    bool App::titleBuilt(const core::Title &t)
    {
        SetUp &s = m_setUp[t.id];
        if (packDemo)
            return s.built = s.ready = &t == &core::openTitle() && packStatus.ready();
        const auto now = std::chrono::steady_clock::now();
        if (now < s.next)
            return s.built;
        s.next = now + std::chrono::seconds(3);
        std::error_code ec;
        if (!caps().hasPackImport)
            s.built = fs::is_regular_file(titleBuild(t) / os::exeName(t.program), ec);
        else if (&t == &core::openTitle())
            s.built = packStatus.ready();
        else
        {
            const TitlePack p = titlePack(t);
            s.built = pack::inspect(p.folder, p.expect, false).ready();
        }
        s.ready = s.built && !knownDisc(t).empty();
        return s.built;
    }

    App::TitlePack App::titlePack(const core::Title &t) const
    {
        const int shown = std::exchange(core::g_titleShown, int(&t - core::kTitles)); // the pack code asks for the shown title's
        TitlePack out{packFolder(), pack::expected(), core::packFileName()};
        core::g_titleShown = shown;
        pack::expected();
        return out;
    }

    bool App::importPackOf(const core::Title &t, const pack::PackSource &source, std::string &message)
    {
        const int shown = std::exchange(core::g_titleShown, int(&t - core::kTitles));
        const bool ok = importPack(source, message);
        core::g_titleShown = shown;
        m_setUp.clear();
        if (&t != &core::openTitle())
        {
            packRefused = pack::Status(); // the other title's: the message has said it
            refreshPack();
        }
        return ok;
    }

    // "iso=" in the settings file; where the titles share one file (a phone), each has a line of its own
    std::string App::isoKey(const core::Title &t) const
    {
        return core::kSeveralTitles && !caps().runsTools ? std::string("iso.") + t.id + "=" : "iso=";
    }

    // iso= in the settings file of a build folder
    fs::path App::savedIso(const fs::path &folder, const core::Title &title) const
    {
        const std::string key = isoKey(title);
        std::string value;
        {
            std::ifstream in(folder / core::kGame.isoFile);
            std::string line;
            while (std::getline(in, line))
                if (line.rfind(key, 0) == 0)
                    value = trim(line.substr(key.size()));
        }
        if (value.size() >= 2 && value.front() == '"')
            value = value.substr(1, value.size() - 2);
        if (value.empty())
            return {};
        fs::path path = pathFrom(value);
        // a relative iso= (written by hand) is the build folder's, or the source folder's, not the launcher's cwd
        std::error_code ec;
        if (path.is_relative())
            for (const fs::path &base : {folder, build, root})
                if (fs::is_regular_file(base / path, ec))
                    return base / path;
        return path;
    }

    // ---- the game pack (model/pack_status.h) ---------------------------------------------------------------------------
    fs::path App::packFolder() const
    {
        return pack::installedIn(build);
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
        packRefused = r.ok ? pack::Status() : r.status;
        if (r.ok)
        {
            packDemo = false;
            refreshPack(true);
            message = tr("Game pack imported");
            if (std::string &offer = discOffer(core::openTitle()); caps().hasDiscShrink && offer.empty()) // a phone's first setup is done: the smaller disc image is offered once
            {
                offer = "due";
                saveSettings();
            }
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
        sourceVersion = root.empty() ? std::string() : trim(readFile(root / core::kGame.versionFile));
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
        if (!keepSettings && caps().hasGamePages) // versioned settings: a newer launcher backs them up and migrates (src/settings/profiles.h)
        {
            const settings::profiles::Report rep = settings::profiles::startup(profileRoots(), sourceVersion.substr(0, sourceVersion.find(' ')));
            if (rep.appliedDefault)
                say(tr("Your default profile was applied to this install."));
        }
        loadSettings();
        readUpdateNote();
        loadGame();
        // no title chosen yet and no disc of the shown one: a disc of another title decides
        if (core::kTitleCount > 1 && !m_titleChosen && !disc.ok)
            for (const core::Title &t : core::kTitles)
                if (gameId != t.id && !knownDisc(t).empty())
                {
                    selectTitle(t.id);
                    break;
                }
        refreshProfiles();
    }

    std::string App::gameExe() const { return os::exeName(core::openTitle().program); }

    fs::path App::gameProgram() const
    {
        return gameBuild() / gameExe();
    }

    const char *App::title() const { return gameTitle(); }

    void App::loadGame()
    {
        iso.clear();
        disc = DiscResult();
        discChecked = discFound = false;
        doctor = backups = saves = Json();
        doctorDone = doctorCached = false;
        doctorError.clear();
        // the disc the game would use: iso= in build/sa.ini (core::kGame.isoFile)
        if (const fs::path isoPath = savedIso(gameBuild(), core::openTitle()); !isoPath.empty())
            if (const DiscResult r = checkDisc(isoPath); !r.ok || r.game == gameId) // (another title's disc named here is left out)
            {
                iso = isoPath;
                disc = r;
                discChecked = true;
            }
        if (!disc.ok)
        {
            // SA_ISO, as the tools read it (toolchain.find_iso), then the places players keep discs
            if (const char *env = std::getenv(core::openTitle().isoEnv); env && *env)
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

    // [sa] Existing installs keep using their usual updater until a separate
    // DiscTailor download exists. A fork or a test endpoint stays independent.
    static bool transitionFeed()
    {
        return core::kGame.transitionToLibrary && !sa_env::isNonEmpty("SA_UPDATE_REPO") && !update::testApiActive() &&
               !phone::libraryHost() && !sa_env::isNonEmpty("DT_BOOTSTRAP");
    }

    // [sa] On an offline first run the old link still works on either side of
    // the rename. After the first verified response use the new link directly.
    const char *App::feedbackRepository() const
    {
        if (core::kGame.transitionToLibrary && !phone::libraryHost() && !sa_env::isNonEmpty("DT_BOOTSTRAP") && !updateState.repoRenamed)
            return update::kOriginalProject;
        return core::library::launcherRepository;
    }

    void App::openDiscord() const
    {
        // [sa] Keep the invitation on the website. Project Pages move with the
        // repository name, so follow the same verified rename as the issue editor.
        if (core::kGame.discord)
        {
            const bool renamed = core::kGame.transitionToLibrary && updateState.repoRenamed;
            const bool central = *core::library::launcherVersion && (phone::libraryHost() || sa_env::isNonEmpty("DT_BOOTSTRAP"));
            openUrl(renamed || central ? "https://batinium.github.io/DiscTailor/discord.html" : core::kGame.discord);
        }
    }

    void App::finishUpdateCheck(int status, const std::string &body)
    {
        const auto installed = update::parseVersion(installedVersionText());
        if (m_updateAsked == update::Channel::Main)
            updateResult = update::evaluateMain(status, body, sourceCommit);
        else if (transitionFeed())
            updateResult = update::transitionResult(status, body, installed, settings.updatePrerelease,
                                                    caps().apkUpdates ? "android" : os::desktopPackage(), &updateState.repoRenamed);
        else
            updateResult = update::evaluate(status, body, installed, settings.updatePrerelease);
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

    namespace
    {
        constexpr size_t kCatalogueMaxBytes = 1u << 20;
    }

    void App::refreshCatalogue()
    {
        if (m_catalogueGet || !core::kGame.catalogueUrl) // a game that publishes none: its list is built in
            return;
        sa_https::Request request;
        const char *test = sa_env::nonEmpty("SA_CATALOGUE_URL"); // tests: another address, http only on this computer
        const char *source = sa_env::strOr("SA_DISCTAILOR_CATALOGUE") == "1" ? modpacks::sharedCatalogueUrl : core::kGame.catalogueUrl;
        request.url = test ? test : source;
        request.allowHosts = {modpacks::linkHost(source)};
        if (test)
        {
            request.allowHosts.insert(request.allowHosts.end(), {"127.0.0.1", "localhost"});
            request.allowLoopbackHttp = true;
        }
        request.userAgent = core::kGame.catalogueAgent;
        request.accept = "application/json";
        request.maxBytes = kCatalogueMaxBytes;
#ifdef __ANDROID__
        sa_android_https::installBackends(); // the app's own HTTPS (false: perform() answers "no network")
#endif
        m_catalogueGet = std::make_unique<CatalogueGet>();
        CatalogueGet *job = m_catalogueGet.get();
        job->thread = std::thread([job, request] {
            job->answer = sa_https::perform(request, &job->cancel);
            job->done = true;
        });
        catalogueStatus = tr("Checking...");
    }

    void App::pollCatalogue()
    {
        const fs::path kept = build / "catalogue.json"; // one for all titles, as the list is
        if (!m_catalogueLoaded)
        {
            m_catalogueLoaded = true;
            modpacks::useFetchedCatalogue(readFile(kept));
        }
        if (!m_catalogueGet || !m_catalogueGet->done)
            return;
        const sa_https::Response answer = std::move(m_catalogueGet->answer);
        m_catalogueGet.reset();
        const size_t before = modpacks::recipes().size();
        std::string why;
        // nothing for the open game: no fault, the list has only just begun (GTA Stories)
        const auto nothing = [&] {
            return std::none_of(modpacks::recipes().begin(), modpacks::recipes().end(), [&](const modpacks::Recipe &r) { return modpacks::forTitle(r.titles, gameId); }) &&
                   std::none_of(modpacks::newerEntries().begin(), modpacks::newerEntries().end(), [&](const modpacks::Waiting &w) { return modpacks::forTitle(w.titles, gameId); });
        };
        const auto say = [&](const std::string &text) { catalogueStatus = nothing() ? tr("Nothing here yet. Look again later.") : text; };
        if (answer.status == 200 && modpacks::useFetchedCatalogue(answer.body, &why))
        {
            if (!keepSettings) // as the update check: a screenshot run keeps nothing
            {
                std::error_code ec;
                fs::create_directories(build, ec); // nothing was built yet
                std::ofstream(kept, std::ios::binary | std::ios::trunc) << answer.body;
            }
            const size_t now = modpacks::recipes().size();
            say(now > before ? trf("Catalogue updated: {0} new", {std::to_string(now - before)}) : tr("Catalogue updated"));
        }
        else if (answer.status == 200 && why.empty())
            say(tr("The catalogue is up to date"));
        else if (answer.status == 404) // not published yet (or its repository is not public): the list in use stays
            say(tr("There is no newer list online. This one stays."));
        else
            catalogueStatus = tr("Couldn't refresh the catalogue");
    }

    void App::update(double now)
    {
        m_now = now;
        if (m_announcementGet && m_announcementGet->done)
        {
            auto job = std::move(m_announcementGet);
            update::Announcement notice;
            if (job->answer.status == 200 && update::readAnnouncement(job->answer.body, notice))
            {
                announcement = std::move(notice);
                sa_util::writeFileAtomic(build / "announcement.json", job->answer.body);
            }
        }
        pollCatalogue();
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
                finishUpdateCheck(status, body);
            }
        }
        if (m_phoneGet && m_phoneGet->done)
        {
            const int status = m_phoneGet->status;
            const std::string body = std::move(m_phoneGet->body);
            m_phoneGet.reset();
            finishUpdateCheck(status, body);
        }
        if (m_doctor)
        {
            for (auto &line : m_doctor->takeLines())
                m_doctorOut.push_back(std::move(line));
            // It takes a second or two. One that hangs (a dead network drive) would leave "Checking..." and no Play for good.
            static const double limit = sa_env::doubleOr("SA_LAUNCHER_CHECK_SECONDS", 120);
            const bool late = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_doctorSince).count() > limit;
            if (late || !m_doctor->running())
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
                    if (late)
                        doctorError += "\n" + tr("It took too long and was stopped.");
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
        if (m_buildMeasure.valid() && m_buildMeasure.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            buildFilesBytes = m_buildMeasure.get();

        const bool modsJobDone = m_modsJob && m_modsJob->done; // read first: its last lines are in the queue by then
        if (task && m_modsJob)
        { // the install's numbers, as a tool's `@sa` lines (the thread only queues them)
            std::vector<std::string> lines;
            {
                std::lock_guard<std::mutex> g(m_modsJob->lock);
                lines.swap(m_modsJob->lines);
            }
            for (const std::string &l : lines)
                handleLine(*task, std::string(kEventPrefix) + l);
        }
        if (task && m_modsJob && modsJobDone)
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
        if (m_afterReading && !busy())
            std::exchange(m_afterReading, nullptr)();

        if (game && gameRunning && !game->running())
        {
            gameExit = game->exitCode();
            gameRunning = false;
            gameEnded = true;
            gameEnd = now;
            if (gamePart().endsWhole(*this))
                game->kill();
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

    namespace
    {
        // a typed password: overwritten before it is let go
        void wipeSecret(std::string &text)
        {
            std::fill(text.begin(), text.end(), '\0');
            text.clear();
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
                t.progress = e;
            }
            if (e.has("item"))
            { // a mods install of several files: the next one starts (its stages and numbers start again)
                t.item = int(e["item"].num());
                t.items = int(e["items"].num());
                t.itemName = e["name"].str();
                t.progress = Json();
            }
            if (e.has("error") && t.errorCode.empty())
            {
                t.errorCode = e["error"].str();
                t.errorMessage = e["message"].str();
                t.errorLog = e["log"].str();
                t.passwordHint = e["password_hint"].str();
                t.passwordName = e["password_name"].str();
                t.passwordWrong = e["password_wrong"].boolean();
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
        // Cancel came when every mod was in place already: the installer finished its work and said so (tools/mods.py hold_cancel)
        if (t.kind == "mods" && t.cancelled && t.exitCode == 0 && t.errorCode.empty() && t.result["result"].str() == "ok")
            t.cancelled = false;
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
        if (gamePart().taskEnded(*this, t)) // a task of the game part's own: done with
        {
            task.reset();
            return refresh();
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
            if (change && t.ok() && t.result["command"].str() == "cleanup")
            { // after a Cancel: the note says what happened; nothing else changes
                task.reset();
                return startModsList();
            }
            if (change)
            {
                modsResult = t.ok() ? t.result : Json();
                modsErrorCode = t.errorCode;
                modsCancelled = t.cancelled;
            }
            if (t.cancelled && change)
            { // Cancel: what the install had half done is undone (mods.py cleanup; the tool does it on SIGTERM, Windows cannot)
                modsError.clear();
                modsNote = tr("Stopped. What was half installed is removed; your other mods are as they were.");
                task.reset();
                if (!nativeMods())
                    return startModsCommand({"cleanup"}, tr("Cleaning up"));
                return startModsList();
            }
            if (t.ok())
            {
                if (change || modsErrorOfList) // the list read after a failed install must not wipe its reason
                    modsError.clear();
                if (!change)
                    mods = t.result;
                else
                    modsNote = t.result["message"].str().empty() ? tr("Done. It applies at the next start.") : t.result["message"].str();
            }
            else if (change && t.errorCode == "mod_password" && canAskModsPassword() && !m_modsPassArgs.empty() && m_modsPassArgs[0] == "install")
            { // a copy with a password: the box asks for it (the hint is what its comment offers); a phone shows the refusal below
                wipeSecret(modsPass.text);
                modsPass.active = true;
                modsPass.wrong = t.passwordWrong;
                modsPass.name = t.passwordName;
                modsPass.hint = t.passwordHint;
                modsPass.text = t.passwordWrong ? std::string() : t.passwordHint;
                modsPass.args = m_modsPassArgs;
                modsPass.title = m_modsPassTitle;
                modsError.clear();
            }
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
            readQuickSaves();
        }
        if (t.kind == "rip_list" && t.ok())
            drives = t.result["drives"];
        // the first build on this computer went well (the checks from before it saw no game): the smaller disc image is offered once
        // (with several titles the build is not always the open one's: startBuildOf looked whether its program was there)
        if (std::string &offer = discOffer(core::kSeveralTitles && m_lastBuild ? *m_lastBuild : core::openTitle());
            t.kind == "build" && t.ok() && offer.empty() && (core::kSeveralTitles ? m_firstBuild : doctor.isObject() && !doctor["build"]["built"].boolean()))
        {
            offer = "due";
            saveSettings();
        }
        if (t.kind == "game_backup" || t.kind == "game_restore")
        {
            const bool ok = t.ok(), back = t.kind == "game_restore";
            const ErrorHelp help = errorHelp(t.errorCode);
            gameCopyError = ok ? std::string() : std::string(help.title) + ". " + help.fix;
            gameCopyNote = !ok ? std::string() : back ? tr("The game is back in its place. You can play.") : trf("Saved: {0}", {t.result["path"].str()});
            gameRestored = ok && back;
            say(ok ? gameCopyNote : gameCopyError);
            m_setUp.clear();
            task.reset();
            if (back && ok)
                refresh();
            return;
        }
        if (t.kind == "disc_shrink" && t.ok())
        {
            const fs::path was = iso;
            chooseDisc(pathFrom(t.result["path"].str()));
            std::error_code ec;
            shrunkIso.clear();
            if (disc.ok && !documents::isUri(was) && fs::is_regular_file(was, ec) && insideFolders(was, appOwnedFolders()))
                shrunkIso = was; // the app's own copy: Settings asks whether to delete it
        }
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
            runTool("ios_devices", tr("Looking for iPhones and iPads"), iosTool({"devices", "--progress", "json"}));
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
        if (t.kind == "ios_file" && t.ok())
        {
            iosOwnFile = pathFrom(t.result["path"].str());
            saveSettings();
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
                if (caps().hasDataChoice)
                    paths.home = titleData(core::openTitle());
                else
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
        if (t.kind == "clean_build")
        {
            if (t.ok())
                say(trf("Deleted build files: {0} freed.", {core::sizeText(t.result["freed"].num())}));
            else if (t.errorCode == "clean_in_use")
                say(trf("Another program is using a file in {0}. Close it and try again. No build files were deleted.", {pathText(gameBuild())}));
            else
                say(trf("Couldn't delete the build files: {0}", {t.errorMessage}));
            task.reset();
            buildFilesBytes = -1; // looked at again when the page shows
            refresh();
            return;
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
        if (buildFilesBytes != -2)
            buildFilesBytes = -1; // a build fills its folders again: measured anew when the page shows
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
        if (const auto own = gamePart().modsTool(*this))
            return runNativeJob(kind, title, command, [own, args](const modsnative::Sink *) { return own(args); });
        const fs::path folder = modsFolder();
        runNativeJob(kind, title, command, [folder, args](const modsnative::Sink *sink) { return modsnative::run(folder, args, sink); });
    }

    // true: a list is being read and `work` starts after it
    bool App::afterReading(std::function<void()> work)
    {
        if (!reading())
            return false;
        if (!m_afterReading) // one press; the buttons are off then (takes())
            m_afterReading = std::move(work);
        return true;
    }

    void App::runNativeJob(const std::string &kind, const std::string &title, const std::string &command, std::function<modsnative::Outcome(const modsnative::Sink *)> work)
    {
        if (kind != "mods_list" && kind != "backup_list" && afterReading([=, this] { runNativeJob(kind, title, command, work); }))
            return;
        if (busy())
            return;
        task = std::make_unique<Task>();
        task->kind = kind;
        task->title = title;
        task->startTime = m_now;
        openTaskLog(*task, tasklog::homeAsTilde(command), {});
        m_modsJob = std::make_unique<ModsJob>();
        ModsJob *job = m_modsJob.get();
        job->sink.cancelled = &job->cancel;
        job->sink.event = [job](const std::string &json) {
            std::lock_guard<std::mutex> g(job->lock);
            job->lines.push_back(json);
        };
        job->thread = std::thread([job, work = std::move(work)] {
            job->outcome = work(&job->sink);
            job->done = true;
            Process::wakeUi();
        });
    }

    namespace
    {
        // an install that has a .7z / .rar or an installer (.exe) in it: only the C++ installer has readers of its own for those
        // (src/util/unarc.h, src/core/mods/mod_clickteam.h)
        bool needsArchiveReader(const std::vector<std::string> &args, const fs::path &mods)
        {
            const auto packed = [](const fs::path &p) {
                const std::string e = sa_util::lowerAscii(pathText(p.extension()));
                return e == ".7z" || e == ".rar" || e == ".exe";
            };
            if (args.empty() || (args[0] != "install" && args[0] != "install-inbox"))
                return false;
            if (args[0] == "install")
                return std::any_of(args.begin() + 1, args.end(), [&](const std::string &a) { return packed(pathFrom(a)); });
            std::error_code ec;
            for (const fs::path &folder : {mods, mods / "_install"})
                for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
                    if (packed(it->path()))
                        return true;
            return false;
        }
    }

    // The Mods page's two entry points, on every build. Native (model/mods_native.h) on a phone, with --native-mods and for a .7z / .rar / .exe;
    // else tools/mods.py, which a build without tasks_tools.cpp (SA_NO_TOOLS: the phone set) does not have.
    void App::startModsList()
    {
        // the first read of a run: an install that was cut short (Cancel on Windows ends the process, a crash or the power can too, a
        // phone closes an app in the background) is undone from its journal before the list is read (tools/mods.py recover,
        // modinstall::recover; the same `cleanup` that follows a Cancel)
        static bool looked = false;
        if (!looked && !busy())
        {
            looked = true;
            std::error_code ec;
            const fs::path mods = modsFolder();
            if (fs::exists(mods / ".install-journal.json", ec) || fs::exists(mods / ".staging", ec))
                return startModsCommand({"cleanup"}, tr("Cleaning up"));
        }
        if (nativeMods())
            return runModsNative("mods_list", tr("Reading the mods"), {"list"});
#ifndef SA_NO_TOOLS
        runTool("mods_list", tr("Reading the mods"), titleTool("mods.py", {"list"}));
#endif
    }

    namespace
    {
        // One file or folder installed any way (Install files..., a drop) that is surely a catalogue mod gets that entry's
        // steps, as from its card. A name alone is not enough: only recognise.inside or the entry's own "sure" rules.
        std::vector<std::string> withCatalogue(std::vector<std::string> args, std::string &recognised, const std::string &title)
        {
            namespace mp = launcher::modpacks;
            recognised.clear();
            if (args.empty() || args[0] != "install" || !core::kGame.modCatalogue)
                return args;
            std::vector<std::string> sources;
            for (size_t i = 1; i < args.size(); ++i)
            {
                if (args[i] == "--pack-id" && i + 1 < args.size())
                { // from a card
                    if (const mp::Recipe *r = mp::recipeById(args[i + 1]); r && r->mod)
                        recognised = r->id;
                    return args;
                }
                if (args[i].rfind("--", 0) != 0)
                    sources.push_back(args[i]);
            }
            std::vector<std::string> names;
            int64_t size = 0;
            if (sources.size() != 1 || !mp::packFileNames(sa_util::pathOf(sources[0]), names, size))
                return args;
            for (const mp::Recipe &r : mp::recipes())
                if (r.mod && mp::forTitle(r.titles, title) && mp::match(r, names, size, sources[0]) == mp::Match::Sure)
                {
                    recognised = r.id;
                    const std::vector<std::string> extra = mp::recipeInstallArgs(r);
                    args.insert(args.end(), extra.begin(), extra.end());
                    break;
                }
            return args;
        }
    }

    void App::startModsCommand(const std::vector<std::string> &given, const std::string &title)
    {
        if (afterReading([=, this] { startModsCommand(given, title); }))
            return;
        std::string recognised;
        const std::vector<std::string> args = busy() ? given : withCatalogue(given, recognised, gameId);
        if (!busy())
            modsRecognised = recognised;
        if (!busy())
        {
            modsNote.clear();
            modsError.clear();
            m_modsPassArgs = args;
            modsArgs = args;
            ++modsRun;
            modsPass.active = false;
            wipeSecret(modsPass.text);
            m_modsPassTitle = title;
        }
        // a password is given (m_toolEnv): only tools/mods.py takes it, in its environment; the native reader has none
        // [bully] the game's own content waiting in the inbox (modsnative::setInboxTaker): only the native installer knows it
        const bool ownContent = !args.empty() && args[0] == "install-inbox" && modsnative::inboxClaimed(modsFolder());
        if (m_toolEnv.empty() && (nativeMods() || ownContent || (!gamePart().ownModsTool() && needsArchiveReader(args, modsFolder()))))
        {
            runModsNative("mods", title, args);
            if (busy() && !args.empty() && args[0].rfind("install", 0) == 0)
                keepAwake(true); // gigabytes take minutes: a phone must not go to sleep over them (finishTask ends it)
            return;
        }
#ifndef SA_NO_TOOLS
        runTool("mods", title, titleTool("mods.py", args));
#endif
        for (auto &kv : m_toolEnv)
            wipeSecret(kv.second); // runTool took its copy (or a task was running: nothing is kept)
        m_toolEnv.clear();
    }

    bool App::canAskModsPassword() const
    {
#ifdef SA_NO_TOOLS
        return false;
#else
        return caps().runsTools && !caps().nativeMods;
#endif
    }

    // the box's OK: the same install again, the password in tools/mods.py's environment only (it is on no command line, in no log)
    void App::modsPasswordGiven()
    {
        if (!modsPass.active || modsPass.text.empty() || busy())
            return;
        const std::vector<std::string> args = modsPass.args;
        const std::string title = modsPass.title;
        m_toolEnv = {{"SA_MOD_PASSWORD", modsPass.text}};
        wipeSecret(modsPass.text);
        modsPass.active = false;
        startModsCommand(args, title);
    }

    void App::modsPasswordClose()
    {
        wipeSecret(modsPass.text);
        modsPass = ModsPassword();
    }

    fs::path App::androidPack() const { return paths.android / "out" / core::packFileName(); }

    bool App::buildCustom() const
    {
        std::error_code ec;
        return !fs::equivalent(build, root / (core::kGame.buildFolder ? core::kGame.buildFolder : "build"), ec);
    }

    void App::cancelTask()
    {
        if (m_afterReading) // not started yet
        {
            m_afterReading = nullptr;
            modsCancelled = true;
            return;
        }
        if (busy() && m_updateJob && m_updateJob->mode == UpdateJob::Mode::Apply)
        { // the self-update's thread: it stops what it runs (curl, tar, git) and puts everything back
            task->cancelled = true;
            m_updateJob->cancel = true;
            if (task->logFile)
                task->logFile->event("the person asked to stop: the update's work is stopped");
            return;
        }
        if (busy() && !task->process && m_modsJob)
        { // a phone's install: stops at its next step and undoes what it moved
            task->cancelled = true;
            m_modsJob->cancel = true;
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
        iosShellFile = pathFrom(j["ios_shell"].str());
        iosOwnFile = pathFrom(j["ios_file"].str());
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
        if (result.ok && result.game != gameId) // the disc of another title of this launcher
        {
            if (byScan || gamePart().takeDisc(*this, path, result))
                return;
            const core::Title &other = *core::titleById(result.game);
            if (std::string why; !canSwitch(&why))
                return say(trf("This is the {0} disc. {1}", {other.title, why}));
            selectTitle(result.game);
            say(trf("This is the {0} disc, so {0} is open now.", {other.title}));
        }
        if (partTab && !result.ok) // the open title keeps its disc: the page shows both
            return say(result.message);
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
        const bool changedIosDisc = !byScan && !iosUsePacks && iso != path && !iosOwnFile.empty();
        iso = path;
        disc = result;
        if (changedIosDisc)
        {
            iosOwnFile.clear();
            saveSettings();
        }
        discChecked = true;
        discFound = byScan;
        if (disc.ok)
            writeIsoToIni(path, core::openTitle());
        if (!busy() && discShrinkable()) // a copy that was cut off (the app closed, the power went) leaves no half file
        {
            std::error_code ec;
            fs::path part = shrinkTarget();
            part += ".part";
            fs::remove(part, ec);
        }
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

    void App::measureBuildFiles()
    {
        if (m_buildMeasure.valid() || buildFilesBytes == -2)
            return;
        buildFilesBytes = -2;
        m_buildMeasure = std::async(std::launch::async, [build = gameBuild()] {
            return static_cast<long long>(buildclean::findBuildFiles(build).bytes);
        });
    }

    bool App::canCleanBuild() const
    {
        return !busy() && !gameRunning && !m_updateJob && !m_buildMeasure.valid() && buildFilesBytes > 0;
    }

    void App::startCleanBuild()
    {
        if (!canCleanBuild())
            return;
        const fs::path build = gameBuild();
        buildFilesBytes = -1;
        runNativeJob("clean_build", tr("Deleting build files"), "delete the build folders in " + pathText(build),
                     [build](const modsnative::Sink *) {
                         modsnative::Outcome out;
                         uint64_t freed = 0;
                         std::string error;
                         bool inUse = false;
                         out.ok = buildclean::run(build, freed, error, inUse);
                         if (out.ok)
                             out.json = "{\"freed\": " + std::to_string(freed) + "}";
                         else
                         {
                             out.errorCode = inUse ? "clean_in_use" : "clean_failed";
                             out.errorMessage = error;
                         }
                         return out;
                     });
    }

    bool App::discShrinkable() const
    {
        if (!caps().hasDiscShrink || !disc.ok || iso.empty())
            return false;
        const std::string name = documents::isUri(iso) ? documents::displayName(iso) : pathText(iso.filename());
        return sa_util::lowerAscii(pathText(pathFrom(name).extension())) == ".iso";
    }

    fs::path App::shrinkTarget() const
    {
        if (caps().spawnsGame && !documents::isUri(iso)) // a computer: beside the .iso, where the player keeps it
        {
            fs::path out = iso;
            return out.replace_extension(".chd");
        }
        // a phone: the app's own storage (a picked document's folder is the provider's, read only)
        fs::path name = pathFrom(documents::isUri(iso) ? documents::displayName(iso) : pathText(iso.filename()));
        if (name.empty() || name.filename().empty())
            name = "disc.iso";
        return paths.disc / name.filename().replace_extension(".chd");
    }

    uint64_t App::chosenDiscBytes() const
    {
        std::error_code ec;
        const uint64_t size = fs::file_size(documents::isUri(iso) ? documents::openable(iso) : iso, ec);
        return ec ? 0 : size;
    }

    std::string App::shrinkSpaceProblem() const
    {
        const fs::path out = shrinkTarget();
        std::error_code ec;
        fs::path folder = out.parent_path();
        while (!folder.empty() && !fs::exists(folder, ec) && folder != folder.parent_path())
            folder = folder.parent_path(); // the disc folder is made when the copy starts
        const uint64_t size = chosenDiscBytes();
        return size ? launcher::shrinkSpaceProblem(size, core::modinstall::freeBytesAt(folder)) : std::string();
    }

    bool App::deleteShrunkIso()
    {
        std::string error;
        const fs::path file = shrunkIso;
        shrunkIso.clear();
        if (file.empty() || file == iso || !deleteDiscFile(file, appOwnedFolders(), error))
        {
            if (!error.empty())
                say(error);
            return false;
        }
        say(trf("Deleted {0}", {pathText(file.filename())}));
        return true;
    }

    // launcher.ini: one title keeps the key it always had, several have one each (the common one from before said nothing about which disc)
    std::string App::discOfferKey(const core::Title &t) { return core::kSeveralTitles ? std::string("disc_offer.") + t.id : "disc_offer"; }
    const core::Title *App::discOfferTitle(std::string_view key)
    {
        for (const core::Title &t : core::kTitles)
            if (key == discOfferKey(t))
                return &t;
        return nullptr;
    }

    bool App::shrinkOfferDue() const
    {
        if (!shrinkOfferWaits() || keepSettings || !discShrinkable())
            return false;
        std::error_code ec;
        // tools/recomplauncher.py READY: the file it leaves in a data folder it set up
        if (sa_env::is1("RECOMPLAUNCHER") || fs::exists(build / "recomplauncher-ready.txt", ec) || fs::exists(paths.home / "recomplauncher-ready.txt", ec))
            return false;
        return chosenDiscBytes() && !fs::exists(shrinkTarget(), ec) && shrinkSpaceProblem().empty();
    }

    void App::shrinkOfferShown()
    {
        discOffer(core::openTitle()) = "done";
        saveSettings();
    }

    void App::startShrinkDisc()
    {
        if (discOffer(core::openTitle()) != "done")
            shrinkOfferShown(); // found in Settings: no need to ask
        const fs::path out = shrinkTarget();
        shrunkIso.clear();
        // a picked document (a phone) is read through its descriptor: opened here, on the UI thread, and kept open for the run
        const fs::path from = documents::isUri(iso) ? documents::openable(iso) : iso;
        const phone::DeviceHooks *device = phone::deviceHooks();
        const std::function<bool()> background = device ? device->background : std::function<bool()>();
        runNativeJob("disc_shrink", tr("Making the disc image smaller"), "compress-disc " + pathText(out.filename()),
                     [from, out, background, writing = tr("Writing the smaller copy"), checking = tr("Comparing it with your disc image"),
                      waiting = tr("Paused while the app is in the background. It goes on when you come back.")](const modsnative::Sink *sink) {
                         ShrinkProgress progress;
                         modsnative::Outcome result;
                         std::atomic<bool> over{false};
                         std::thread work([&] {
                             result.ok = shrinkDisc(from, out, progress, result.errorMessage);
                             over = true;
                         });
                         auto stage = [&](const char *id, const std::string &title) {
                             sink->event(std::string("{\"stage\": \"") + id + "\", \"title\": " + jsonQuote(title) + "}");
                         };
                         stage("write", writing);
                         bool check = false, paused = false;
                         while (!over)
                         {
                             std::this_thread::sleep_for(std::chrono::milliseconds(200));
                             progress.stop = sink->cancelled->load();
                             // a phone's app out of sight may be stopped by the system at any time, and its screen is off: the work
                             // waits (no CPU, no heat) and goes on when the app is back. Closed meanwhile: the .part is removed next time.
                             const bool away = background && background();
                             if (away != paused)
                                 stage(away ? "pause" : check ? "check" : "write", away ? waiting : check ? checking : writing);
                             paused = away;
                             progress.paused = away;
                             if (progress.checking && !check && !paused)
                                 stage("check", checking);
                             check = progress.checking;
                             const uint64_t half = std::max<uint64_t>(progress.total / 2, 1), done = progress.done;
                             sink->event("{\"progress\": " + std::to_string(std::min<uint64_t>(100, (check ? done - std::min(done, half) : done) * 100 / half)) +
                                         ", \"total\": 100}");
                             Process::wakeUi();
                         }
                         work.join();
                         result.errorCode = result.ok ? "" : "disc_shrink";
                         result.json = "{\"result\": \"ok\", \"path\": " + jsonQuote(pathText(out)) + "}";
                         return result;
                     });
        if (m_modsJob)
        {
            m_modsJob->stopOnClose = true;
            keepAwake(true);
        }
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

    bool App::rememberDisc(const core::Title &title, const fs::path &path)
    {
        if (!writeIsoToIni(path, title))
            return false;
        m_knownDiscs[title.id] = path;
        return true;
    }

    bool App::writeIsoToIni(const fs::path &path, const core::Title &title)
    {
        if (keepSettings)
            return true; // the self-test and screenshots never write into the build folder
        // the game keeps every line of sa.ini it doesn't own (src/settings), iso= among them
        const fs::path folder = titleBuild(title);
        const fs::path ini = folder / core::kGame.isoFile;
        const std::string key = isoKey(title);
        const std::string text = readFile(ini);
        std::vector<std::pair<std::string, std::string>> keys = {{key.substr(0, key.size() - 1), pathText(path)}};
        // An unmarked title-qualified disc line also identifies an older phone install. Write the mark with a new one.
        if (key != "iso=" && settings::profiles::needsDefaultsMark(text))
            keys.push_back({settings::profiles::kDefaultsVersionKey, std::to_string(settings::profiles::kDefaultsVersion)});
        const bool ok = sa_util::writeFileAtomic(ini, settings::profiles::setKeys(text, keys));
        if (!ok)
            say(trf("Couldn't write {0}. Is the folder read-only?", {pathText(ini)}));
        return ok;
    }

    void App::stopGame()
    {
        if (!game || !gameRunning || gameStopAsked > 0)
            return;
        gameStopAsked = m_now > 0 ? m_now : 1e-3;
        gameKilled = false;
        game->requestClose();
    }

    bool App::canShowGame() const { return gameRunning && game && game->canShow(); }

    void App::showGame()
    {
        if (canShowGame())
            game->show();
    }

    bool App::play(std::string &error, const netplay::Start *net, int slot)
    {
        if (gameRunning)
            return true;
        if (partTab && net) // both cities at once are no game to host or join
        {
            error = trf("There is no multiplayer in {0}. Open one of the other tabs.", {gamePart().tab()});
            return false;
        }
        if (partTab)
        {
            if (!gamePart().canStart(*this, error))
                return false;
        }
        else if (!disc.ok)
        {
            error = tr("Choose your disc image first");
            return false;
        }
        // how the game starts: a process of its own (the desktop), or a handover to the platform (a phone)
        std::unique_ptr<GameLauncher> starter = makeGameLauncher(caps());
        const bool spawns = std::string_view(starter->name()) == "spawn";
        const fs::path exe = gameProgram();
        if (spawns && !partTab && !fs::is_regular_file(exe))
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
        flag(core::kGame.skipMoviesEnv, settings.skipIntro); // the start-up movies (the game's own "Skip splash videos" row is overridden)
        if (core::kGame.compatSwitches && caps().touchFirst)
            for (const compat::Switch &s : compat::switches())
                for (const auto &[name, value] : s.env)
                    if (compat::compatOn(settings.compat, s.key) && !sa_env::isNonEmpty(name))
                        launch.env.push_back({name, value});
        for (const auto &kv : homeEnv()) // the data home: the game's sa.ini, saves, mods, logs (src/util/sa_home.h)
            launch.env.push_back(kv);
        if (!spawns && core::kSeveralTitles) // one app: which of its games, and that one's folder and pack
        {
            const std::string data = pathText(savesFolder());
            launch.env.push_back({"SA_TITLE", gameId});
            launch.env.push_back({"SA_DATA_DIR", data});
            if (core::kGame.dataEnv)
                launch.env.push_back({core::kGame.dataEnv, data});
            launch.env.push_back({"SA_PACK_PATH", pathText(packFolder() / pack::expected().library)});
        }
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
        launch.inOurGroup = recomp_play::active;
        if (spawns && !recomp_play::windowless) // the game's "Exit to launcher" (src/platform/exit_game.cpp): who started it, to bring it back if it quit
        {
            launch.env.push_back({"SA_LAUNCHER_EXE", pathText(exePath())});
#ifdef _WIN32
            launch.env.push_back({"SA_LAUNCHER_PID", std::to_string(GetCurrentProcessId())});
#else
            launch.env.push_back({"SA_LAUNCHER_PID", std::to_string(getpid())});
#endif
        }
        if (spawns && !windowLink.empty())
            launch.env.push_back({launcher_link::kEnv, windowLink});
        if (net) // the Multiplayer page's start: this one only (model/netplay.h)
            for (const auto &kv : netplay::startEnv(*net))
                launch.env.push_back(kv);
        if (slot >= 1 && slot <= 8 && core::kGame.slotEnv) // straight into that save
            launch.env.push_back({core::kGame.slotEnv, std::to_string(slot)});
        launch.outputFile = gameLog;
        gamePart().changeLaunch(*this, launch);
        gameLog = launch.outputFile;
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
        const bool withMods = caps().hasModsPage;
        if (withMods && !mods.isObject() && nativeMods()) // no tool to wait for: the list is read here (a folder's worth of stat calls)
        {
            const modsnative::Outcome list = modsnative::run(modsFolder(), {"list"});
            if (list.ok)
                mods = Json::parse(list.json);
        }
        if (withMods && (mods.isObject() || !caps().runsTools))
            writeBootLog();
        else if (withMods)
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
        for (const auto &e : fs::directory_iterator(crashesFolder(), ec))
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
            abnormalAsk = caps().hasReportPanel; // else Home alone says it
        }
        if (!bootLog.empty())
            modlog::finish(bootLog, gameLog, gameExit, whyEnglish, stoppedByLauncher, gameEnd - gameStart);
    }

    void App::keepGameEnd() const
    {
        std::ofstream out(gameBuild() / "run" / "launcher_last_end.txt", std::ios::binary | std::ios::trunc);
        out << gameExit << '\n' << pathText(gameLog) << '\n' << abnormalReason << '\n';
    }

    void App::takeGameEnd()
    {
        const fs::path file = gameBuild() / "run" / "launcher_last_end.txt";
        std::error_code ec;
        {
            std::ifstream in(file, std::ios::binary);
            std::string code, log, why;
            if (!std::getline(in, code) || !std::getline(in, log) || !std::getline(in, why))
                return;
            gameExit = int(sa_util::wholeNumberOr(code, 1));
            gameLog = pathFrom(log);
            abnormalReason = why;
        }
        fs::remove(file, ec);
        gameEnded = true;
        abnormalAsk = !abnormalReason.empty() && caps().hasReportPanel;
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
        const fs::path link = desktop / os::shortcutName();
        std::error_code ec;
        const auto status = fs::symlink_status(link, ec);
        if ((!ec && status.type() != fs::file_type::not_found) || (ec && ec != std::errc::no_such_file_or_directory))
        {
            error = trf("{0} is already there. Nothing was changed.", {pathText(link)});
            return false;
        }
        fs::path target = exePath();
        if (os::kMac && target.parent_path().parent_path().parent_path().extension() == ".app")
            target = target.parent_path().parent_path().parent_path();
        return createShortcut(link, target, root, std::string(core::kGame.name) + " - launcher", error);
    }

    fs::path App::savesFolder() const
    {
        if (core::kGame.dataFolder)
            return titleData(core::openTitle());
        if (const char *dir = std::getenv("SA_DATA_DIR"); dir && *dir)
            return pathFrom(dir);
        if (homeMode()) // the data home's data/ (src/util/sa_home.h)
            return paths.data;
        // the game's own folder from before the data home (src/main.cpp dataDirectory): GTASARecomp/SA
        return knownFolder(Folder::LocalAppData) / "GTASARecomp" / "SA";
    }

    std::pair<int, int> App::missingFix() const
    {
        if (caps().hasPackImport)
            return {packStatus.revision, packStatus.ready() ? packStatus.fixWanted : 0};
        const Json &b = doctor["build"];
        const int have = int(b["revision"].num(0)), want = int(b["revision_wanted"].num(0));
        return {have, caps().runsTools && doctorDone && b["built"].boolean() && have < want ? want : 0};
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

    namespace
    {
        // The only settings that can travel between games. A shared file cannot select
        // a title, enable auto-start, set an APK path or change a game's update channel.
        library::Preferences libraryValues(const Settings &s)
        {
            return {
                {"language", s.language},
                {"theme", s.theme},
                {"ui_size", std::to_string(s.uiSize)},
                {"library_palette", s.libraryPalette},
                {"library_motion", s.libraryMotion},
                {"reduce_motion", s.reduceMotion ? "1" : "0"},
                {"report_card_interest", s.reportCardInterest ? "1" : "0"},
                {"auto_catalogue", s.autoCatalogue ? "1" : "0"},
                {"check_launcher_updates", s.checkLauncherUpdates ? "1" : "0"},
            };
        }
    }

    void App::loadSettings()
    {
        iosShellFile.clear();
        iosOwnFile.clear();
        iosPackFiles.clear();
        iosUsePacks = false;
        settings.libraryPalette = "ocean";
        settings.libraryMotion = "symbols";
        settings.reportCardInterest = false;
        settings.autoCatalogue = true;
        bool launcherPreferenceRead = false;
        bool autoStartRead[core::kTitleCount] = {};
        for (bool &enabled : settings.autoStart)
            enabled = false;
        const auto sharedFile = keepSettings ? fs::path() : library::preferencesFile();
        std::istringstream in(library::launcherSettings(build, sharedFile, libraryValues(Settings{})));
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
            else if (key == "setup_both")
                settings.setupBoth = value == "1";
            else if (key == "library_palette" && (value == "ocean" || value == "violet" || value == "emerald" ||
                     value == "rose" || value == "amber" || value == "slate" || value == "midnight"))
                settings.libraryPalette = value;
            else if (key == "library_motion" && (value == "symbols" || value == "waves" || value == "still"))
                settings.libraryMotion = value;
            else if (key == "ui_size")
                settings.uiSize = std::clamp(std::atoi(value.c_str()), 70, 150);
            else if (key == "language")
                settings.language = value.empty() ? "system" : value;
            else if (key == "mp_own_save")
                settings.mpOwnSave = value == "1";
            else if (key == "mp_without_mods")
                settings.mpWithoutMods = value == "1";
            else if (key == "played_without_fix")
                settings.playedWithoutFix = std::atoi(value.c_str());
            else if (key == "chip_warning")
                settings.chipWarning = value != "0";
            else if (key == "asked_firewall")
                settings.askedFirewall = value;
            else if (const core::Title *t = discOfferTitle(key))
                discOffer(*t) = value;
            else if (key == "reduce_motion")
                settings.reduceMotion = value == "1";
            else if (key == "skip_intro")
                settings.skipIntro = value != "0";
            else if (key == "compat")
                settings.compat = value;
            else if (key == "report_card_interest")
                settings.reportCardInterest = value == "1";
            else if (key == "auto_catalogue")
                settings.autoCatalogue = value == "1";
            else if (key == "check_launcher_updates")
            {
                settings.checkLauncherUpdates = value != "0";
                launcherPreferenceRead = true;
            }
            else if (key == "check_updates")
                settings.checkUpdates = value != "0";
            else if (key == "update_prerelease")
                settings.updatePrerelease = value == "1";
            else if (key == "update_channel")
                settings.updateChannel = value == "main" ? "main" : "releases";
            else if (key.rfind("auto_start_", 0) == 0)
            {
                if (const core::Title *t = core::titleById(key.substr(11)))
                    {
                        settings.autoStart[t - core::kTitles] = value == "1";
                        autoStartRead[t - core::kTitles] = true;
                    }
            }
            else if (key == "apk")
                apkPath = value;
            else if (key == "ios_shell")
                iosShellFile = pathFrom(value);
            else if (key == "ios_file")
                iosOwnFile = pathFrom(value);
            else if (key == "ios_source")
                iosUsePacks = value == "packs";
            else if (key == "ios_packs")
            {
                const Json list = Json::parse(value);
                iosPackFiles.clear();
                if (list.type() == Json::Type::Array)
                    for (size_t i = 0; i < list.size(); ++i)
                        if (const std::string file = list[i].str(); !file.empty())
                            iosPackFiles.push_back(pathFrom(file));
            }
            else if (key == "game" && hasTabs()) // the tab that was open: a title, or the game part's own (its value is the game's id)
            {
                partTab = gamePart().tab() && value == core::kGame.id;
                if (const core::Title *t = core::titleById(value))
                    core::g_titleShown = int(t - core::kTitles);
                m_titleChosen = partTab || core::titleById(value);
            }
            else if (gamePart().readSetting(*this, key, value))
                ;
            else if (key == "open_packs")
            {
                settings.openPacks.clear();
                std::istringstream packs(value);
                for (std::string one; std::getline(packs, one, '|');)
                    if (!one.empty())
                        settings.openPacks.push_back(one);
            }
            else if (key == "folded_categories")
                settings.foldedCategories = sa_util::splitWords(value);
        }
        // Respect a previous opt-out until the player sets the two checks independently.
        if (!launcherPreferenceRead)
            settings.checkLauncherUpdates = settings.checkUpdates;
        m_librarySnapshot = libraryValues(settings);
        // Older RecompLauncher installs stored an explicit choice separately. A title's
        // own setting wins as soon as it has been saved.
        if (recomp_play::gameAtOnce(recomp_play::choiceFile(root)))
            for (int i = 0; i < core::kTitleCount; ++i)
                if (!autoStartRead[i])
                    settings.autoStart[i] = true;
        if (gamePart().tab() && partTab)
            core::g_titleShown = 0;
        gameId = core::openTitle().id;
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
        std::string packs;
        for (const std::string &p : settings.openPacks)
            packs += (packs.empty() ? "" : "|") + p;
        std::vector<std::string> iosPacks;
        for (const fs::path &p : iosPackFiles)
            iosPacks.push_back(pathText(p));
        std::vector<std::pair<std::string, std::string>> mine = {
            {"ios_shell", pathText(iosShellFile)},
            {"ios_file", pathText(iosOwnFile)},
            {"ios_source", iosUsePacks ? "packs" : "disc"},
            {"ios_packs", jsonList(iosPacks)},
            {"open_packs", packs},
            {"folded_categories", sa_util::join(settings.foldedCategories, " ")},
            {"after_launch", settings.afterLaunch},
            {"setup_both", settings.setupBoth ? "1" : ""},
            {"mp_own_save", settings.mpOwnSave ? "1" : "0"},
            {"mp_without_mods", settings.mpWithoutMods ? "1" : "0"},
            {"played_without_fix", std::to_string(settings.playedWithoutFix)},
            {"chip_warning", settings.chipWarning ? "1" : "0"},
            {"asked_firewall", settings.askedFirewall},
            {"skip_intro", settings.skipIntro ? "1" : "0"},
            {"compat", settings.compat},
            {"check_updates", settings.checkUpdates ? "1" : "0"},
            {"update_prerelease", settings.updatePrerelease ? "1" : "0"},
            {"update_channel", settings.updateChannel},
            {"apk", apkPath}};
        const auto shared = libraryValues(settings);
        library::saveLibraryValues(library::preferencesFile(), shared, m_librarySnapshot, libraryValues(Settings{}));
        // Retain the local keys for older launchers and standalone mobile installs.
        mine.insert(mine.end(), shared.begin(), shared.end());
        for (const core::Title &t : core::kTitles)
        {
            mine.push_back({discOfferKey(t), discOffer(t)});
            mine.push_back({"auto_start_" + std::string(t.id), settings.autoStart[&t - core::kTitles] ? "1" : "0"});
        }
        if (hasTabs() && m_titleChosen)
            mine.push_back({"game", partTab ? core::kGame.id : gameId});
        gamePart().writeSettings(*this, mine);
        std::string text = readFile(build / "launcher.ini");
        if (text.empty())
            text = std::string("# the launcher's own settings (the game's are in ") + core::kGame.settingsFile + ")\n";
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

    // ---- the game's tool keys (sa.ini controls.tool_keys ...) ---------------------------------------------------------------
    bool App::hasTool(int tool) const
    {
        using namespace core::toolkeys;
        const std::vector<std::string> own = core::kGame.toolKeys ? sa_util::splitWords(core::kGame.toolKeys) : std::vector<std::string>{};
        return !core::kGame.toolKeys || std::find(own.begin(), own.end(), toolInfo(static_cast<Tool>(tool)).id) != own.end();
    }

    void App::readToolKeys()
    {
        const fs::path ini = playFolder() / core::kGame.settingsFile;
        std::error_code ec;
        const auto stamp = fs::last_write_time(ini, ec);
        if (toolKeysRead && (keepSettings || (ec ? toolKeysStamp == fs::file_time_type{} : stamp == toolKeysStamp)))
            return;
        toolKeysRead = true;
        toolKeysStamp = ec ? fs::file_time_type{} : stamp;
        auto &pairs = gameIniPairs;
        pairs = ini.extension() == ".json" ? std::vector<std::pair<std::string, std::string>>{} : settings::profiles::parseIni(readFile(ini));
        if (core::kGame.toolKeys && pairs.empty()) // settings.json: the registry's values under "settings"
        {
            const Json own = Json::parse(readFile(ini))["settings"];
            for (int i = 0; i < core::toolkeys::kToolCount; ++i)
                if (const char *key = core::toolkeys::toolInfo(static_cast<core::toolkeys::Tool>(i)).setting; own.has(key))
                    pairs.emplace_back(key, std::to_string(int(own[key].num())));
        }
        const bool legacy = settings::profiles::classifyDefaults(pairs).legacyVersion() >= 0;
        gameIniLegacy = legacy;
        core::toolkeys::Setup setup = core::toolkeys::setupFromIni(pairs, legacy);
        if (core::kGame.toolKeys)
            setup.mode = core::toolkeys::Mode::Plain;
        char buf[16];
        for (int i = 0; i < core::toolkeys::kToolCount; ++i)
            toolKeyTexts[i] = !hasTool(i) ? std::string() : core::toolkeys::setupLabel(setup, static_cast<core::toolkeys::Tool>(i), platform::keyNameOf(setup.key[i], buf));
        auto keyOf = [&](const char *name, int def) {
            int v = def;
            for (const auto &[k, val] : pairs)
                if (k == name && std::atoi(val.c_str()) > 0 && std::atoi(val.c_str()) < platform::KEY_COUNT)
                    v = std::atoi(val.c_str());
            return std::string(platform::keyNameOf(v, buf));
        };
        trainerKeyText = keyOf("controls.trainer_key", platform::KEY_F5);
        menuKeyText = keyOf("controls.menu_key", platform::KEY_F2);
    }

    const std::vector<std::pair<std::string, std::string>> &App::gameIni(bool *legacy)
    {
        readToolKeys();
        if (legacy)
            *legacy = gameIniLegacy;
        return gameIniPairs;
    }

    std::string App::toolKey(int tool)
    {
        readToolKeys();
        return tool >= 0 && tool < core::toolkeys::kToolCount ? toolKeyTexts[tool] : std::string();
    }

    std::string App::toolKeyTrainer()
    {
        readToolKeys();
        return trainerKeyText + " > Tools"; // the tab's name in the game
    }

    std::string App::toolKeyOrTrainer(int tool)
    {
        if (caps().touchFirst) // a phone has no such keys: the star at the top of the game's screen, its Tools tab
            return "Trainer > Tools";
        const std::string k = toolKey(tool);
        return k.empty() ? toolKeyTrainer() : k;
    }

    uint64_t App::playedSeconds()
    {
        const auto now = std::chrono::steady_clock::now();
        const fs::path folder = savesFolder();
        if (folder != playedFolder || playedRead.time_since_epoch().count() == 0 || now - playedRead > std::chrono::seconds(5))
        {
            playedFolder = folder;
            playedRead = now;
            played = sa_util::playtime::totalSeconds(folder, core::openTitle().id);
        }
        return played;
    }

    std::string App::trainerKeyName()
    {
        readToolKeys();
        return trainerKeyText;
    }

    std::string App::settingsKeyName()
    {
        readToolKeys();
        return menuKeyText;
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

    App::LanguageFile App::inspectGameLanguage(const fs::path &sourceIn) const
    {
        LanguageFile info;
        std::string leaf = upper(documents::displayName(sourceIn));
        fs::path source = documents::openable(sourceIn);
        std::error_code ec;
        if (fs::is_directory(source, ec))
        {
            bool many = false;
            source = onlyGxt(source, 3, many);
            if (source.empty() || many)
                return info;
            leaf = upper(pathText(source.filename()));
        }
        for (int v = 2; v <= 5; ++v)
            if (leaf == kSlotFile[v])
                info.slot = v;
        const uintmax_t size = fs::is_regular_file(source, ec) ? fs::file_size(source, ec) : 0;
        const std::string bytes = size >= 16 && size <= kMaxTableBytes ? readFile(source) : std::string();
        info.table = bytes.size() >= 16 && bytes.compare(4, 4, "TABL") == 0;
        info.pc = info.table && core::gxt::fromPc(bytes);
        return info;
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
        if (!writeGameKeys({{"game.language", std::to_string(value)}}))
            return false;
        gameLangRead = false;
        return true;
    }

    // ---- the game's multiplayer settings (sa.ini net.*) ------------------------------------------------------------------------
    App::NetChoice App::netChoice() const
    {
        NetChoice c;
        for (const auto &[k, v] : settings::profiles::parseIni(readFile(keysFile())))
        {
            if (k == "net.code")
                c.code = v;
            else if (k == "net.codetime")
                c.codeMade = std::strtoll(v.c_str(), nullptr, 10);
            else if (k == "net.players")
                c.players = std::clamp(std::atoi(v.c_str()), 2, int(sa_net::kMaxPlayers));
            else if (k == "net.address")
                c.address = v;
            else if (k == "net.joincode")
                c.joinCode = v;
            else if (k == "net.who")
                c.online = v == "code" && !sa_net::meetAddress().empty(), c.chosen = true;
            else if (k == "net.online")
                c.explained = v == "1";
        }
        return c;
    }

    bool App::setGameKeys(const std::vector<std::pair<std::string, std::string>> &keys)
    {
        if (gameRunning)
            return false;
        return keepSettings || writeGameKeys(keys); // (screenshots and tests write nothing)
    }

    // the game's settings with key=value lines (a game with a .json has none: Bully's page keeps its choices in an sa.ini beside it)
    fs::path App::keysFile() const
    {
        const char *name = core::kGame.settingsFile;
        return profileRoots().settings / (fs::path(name).extension() == ".ini" ? name : "sa.ini");
    }

    bool App::writeGameKeys(std::vector<std::pair<std::string, std::string>> keys)
    {
        const std::string text = readFile(keysFile());
        // a file without any setting is a new install for the game: it gets its mark too, or the lines below would make
        // it look like an install from before the first-install defaults (settings.cpp)
        if (settings::profiles::needsDefaultsMark(text))
            keys.push_back({settings::profiles::kDefaultsVersionKey, std::to_string(settings::profiles::kDefaultsVersion)});
        return writeGameIni(settings::profiles::setKeys(text, keys));
    }

    bool App::writeGameIni(const std::string &text)
    {
        const fs::path ini = keysFile();
        std::error_code ec;
        fs::create_directories(ini.parent_path(), ec);
        fs::path tmp = ini;
        tmp += ".tmp";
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
        if (settings::profiles::needsDefaultsMark(text))
            keys.push_back({settings::profiles::kDefaultsVersionKey, std::to_string(settings::profiles::kDefaultsVersion)});
        return writeGameIni(settings::profiles::setKeys(text, keys));
    }

    // a .json settings file has the game's values under "settings" (games/bully/settings_file.h), an .ini has key=value lines
    static bool jsonSettings() { return fs::path(core::kGame.settingsFile).extension() == ".json"; }

    // what a game that was never turned plays in: Landscape, every game's default (core::display::orientation::registerOrientation
    // in src/main.cpp, games/bully, games/stories; SAActivity reads the same)
    static constexpr int kOrientationDefault = 2;

    int App::gameOrientation()
    {
        if (jsonSettings())
        {
            const Json values = Json::parse(readFile(playFolder() / core::kGame.settingsFile))["settings"];
            return values.has("display.orientation") ? std::clamp(int(values["display.orientation"].num()), 0, 2) : kOrientationDefault;
        }
        for (const auto &[k, v] : settings::profiles::parseIni(readFile(profileRoots().settings / core::kGame.settingsFile)))
            if (k == "display.orientation")
                return std::max(0, std::min(2, std::atoi(v.c_str())));
        return kOrientationDefault;
    }

    bool App::setGameOrientation(int value)
    {
        if (jsonSettings()) // everything else in the file stays; one that cannot be read is the game's to mend
        {
            namespace json = touch::json;
            const fs::path file = playFolder() / core::kGame.settingsFile;
            const std::string before = readFile(file);
            json::Value all = json::Value::makeObject();
            std::string why;
            if (!before.empty() && (!json::parse(before, all, why) || !all.isObject()))
                return false;
            const json::Value *old = all.find("settings");
            json::Value values = old && old->isObject() ? *old : json::Value::makeObject();
            values.set("display.orientation", json::Value::makeNumber(value));
            all.set("settings", values);
            std::error_code ec;
            fs::create_directories(file.parent_path(), ec);
            return sa_util::writeFileAtomic(file, json::write(all) + "\n");
        }
        const std::string text = readFile(profileRoots().settings / core::kGame.settingsFile);
        std::vector<std::pair<std::string, std::string>> keys = {{"display.orientation", std::to_string(value)}};
        if (settings::profiles::needsDefaultsMark(text))
            keys.push_back({settings::profiles::kDefaultsVersionKey, std::to_string(settings::profiles::kDefaultsVersion)});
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
        const bool windowsUi = os::kWindows || graphics::windowsPreview(); // the preview: screenshots of the Windows pages elsewhere
        if (!gfxGpusRead && windowsUi) // DXGI's list of cards: once per run (a few ms; no NVIDIA DLL is loaded)
        {
            gfxGpus = graphics::adapters();
            gfxGpusRead = true;
        }
        static const int vulkanDriver = windowsUi ? graphics::vulkanLoaderPresent() : -1; // a file test, once per run
        gfxProbe = graphics::readProbe(gameBuild(), gameExe(), root, windowsUi && caps().spawnsGame, gfxGpus, gfxGpusRead,
                                       vulkanDriver);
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

    settings::look::IniState App::lookState()
    {
        const std::string text = lookKept.empty() ? readFile(profileRoots().settings / "sa.ini") : lookKept;
        return settings::look::fromIni(text, false, settings::look::envLocked());
    }

    bool App::setLook(settings::look::Look look)
    {
        const fs::path ini = profileRoots().settings / "sa.ini";
        const std::string text = lookKept.empty() ? readFile(ini) : lookKept;
        // the card: Windows lists them; elsewhere what the game found when a look was last chosen there
        graphicsProbe();
        const bool card = gfxGpus.empty() ? lookState().machine.card
                                          : std::any_of(gfxGpus.begin(), gfxGpus.end(),
                                                        [](const graphics::Adapter &a) { return settings::look::separateCard(a.name); });
        const std::string out = settings::look::writeIni(text, look, card, settings::look::envLocked());
        if (keepSettings) // screenshots and tests: nothing is written, the choice lasts for this run
        {
            lookKept = out;
            return true;
        }
        return writeGameIni(out);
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
        const std::string v = trim(readFile(root / core::kGame.versionFile));
        return v.substr(0, v.find('\n'));
    }

    update::Banner App::updateBannerInfo() const
    {
        if (!caps().hasUpdateCheck || !settings.checkUpdates)
            return {};
        return update::bannerFor(updateResult, updateState, update::parseVersion(installedVersionText()), caps().apkUpdates);
    }

    update::PackAdvice App::updatePackAdvice(const update::Release &release) const
    {
        if (!caps().hasPackImport || (packStatus.state != pack::State::Ready && packStatus.state != pack::State::Old))
            return update::PackAdvice::Unknown;
        return update::packAdvice(release, packStatus.abi, packStatus.revision);
    }

    void App::openUpdatePage() const
    {
        const update::Banner banner = updateBannerInfo();
        const std::string &page = banner.show ? banner.release.pageUrl : updateResult.release.pageUrl;
        if (update::pageUrlAllowed(page))
            openUrl(page);
    }

    std::string App::newsSentenceText() const
    {
        std::string text = root.empty() ? std::string() : readFile(root / "NEWS");
#ifdef SA_LAUNCHER_NEWS
        if (text.empty())
            text = SA_LAUNCHER_NEWS; // an app without source: the sentence it was built with
#endif
        return update::newsSentence(text, update::parseVersion(installedVersionText()));
    }

    static bool standaloneTransition()
    {
        const auto *apps = phone::appHooks();
        return transitionFeed() && (!apps || !apps->returnToLibrary);
    }

    // One small public text file. No downloaded links, commands, artwork or install actions.
    void App::checkAnnouncements(bool manual)
    {
        const bool shared = phone::libraryHost() || sa_env::isNonEmpty("DT_BOOTSTRAP");
        const bool external = !shared && !caps().hasUpdateCheck;
        if (m_announcementGet || keepSettings || build.empty() || sa_env::off("SA_UPDATE_CHECK") ||
            update::testApiActive() || sa_env::isNonEmpty("SA_UPDATE_REPO") || (external && !standaloneTransition()))
            return;
        if (!manual && !(shared ? settings.checkLauncherUpdates : settings.checkUpdates))
            return;
        m_dismissedAnnouncement = readFile(build / "announcement.dismissed");
        update::readAnnouncement(readFile(build / "announcement.json"), announcement);
        // [sa] Ship the migration notice in NEWS. A valid bulletin (even an explicit
        // clear) overrides it. External installers may use the local files only.
        if (standaloneTransition() && settings.checkUpdates && announcement.id.empty())
            announcement = {"news-" + installedVersionText(), newsSentenceText(), 4102444800LL};
        if (external)
            return;
        const auto stamp = build / "announcement.checked";
        const auto now = std::time(nullptr);
        const auto last = std::strtoll(readFile(stamp).c_str(), nullptr, 10);
        if (!manual && last > 0 && last <= now && now - last < update::kIntervalSeconds)
            return;
#ifdef __ANDROID__
        if (phone::libraryHost() && !sa_android_https::installBackends())
            return;
#endif
        sa_util::writeFileAtomic(stamp, std::to_string(now));
        m_announcementGet = std::make_unique<CatalogueGet>();
        auto *job = m_announcementGet.get();
        const auto *hooks = phone::announcementHooks();
        job->thread = std::thread([job, hooks] {
            sa_https::Request request;
            request.url = update::kAnnouncements;
            request.allowHosts = {"api.github.com"};
            request.userAgent = update::kUserAgent;
            request.accept = update::kAnnouncementAccept;
            request.maxBytes = 4096;
            request.timeoutSeconds = update::kTimeoutSeconds;
            request.maxRedirects = 0;
            if (hooks && hooks->get)
            {
                if (!hooks->get(request.url, request.userAgent, request.accept, job->answer.status, job->answer.body))
                    job->answer.status = 0;
            }
            else
                job->answer = sa_https::perform(request, &job->cancel);
            job->done = true;
        });
    }

    const std::string &App::announcementText() const
    {
        static const std::string empty;
        if (announcement.message.empty() || announcement.id == m_dismissedAnnouncement || announcement.expires <= std::time(nullptr) ||
            (!settings.checkUpdates && standaloneTransition()))
            return empty;
        return announcement.message;
    }

    void App::dismissAnnouncement()
    {
        m_dismissedAnnouncement = announcement.id;
        if (!keepSettings)
            sa_util::writeFileAtomic(build / "announcement.dismissed", m_dismissedAnnouncement);
    }

    void App::checkNews()
    {
        if (keepSettings)
            return;
        updateState = update::loadState(gameBuild() / "update_check.json", "", transitionFeed());
        const std::string installed = installedVersionText();
        // The standalone transition already uses the dismissible slot, including on first install.
        if (!standaloneTransition() && update::newsDue(updateState, installed, caps().hasPackImport && packStatus.state != pack::State::None))
        {
            newsText = newsSentenceText();
            newsOpen = !newsText.empty();
        }
        if (updateState.lastRun != installed)
            update::saveState(gameBuild() / "update_check.json", update::afterNews(updateState, installed)); // once: not at the next start
        updateState.lastRun = installed;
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
        return !updateResult.release.manualMove && caps().runsTools && caps().hasUpdateCheck && updateResult.outcome == update::Outcome::Available;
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
        if (manual)
            checkAnnouncements(true);
        // SA_UPDATE_CHECK=0: never (tests, CI, offline machines)
        if (!caps().hasUpdateCheck || sa_env::off("SA_UPDATE_CHECK") || updateChecking || (keepSettings && !manual))
            return;
        updateState = update::loadState(gameBuild() / "update_check.json", "", transitionFeed());
        const int64_t now = int64_t(std::time(nullptr));
        const phone::UpdateHooks *phoneGet = phone::updateHooks(); // a phone: the platform's HTTPS, on a thread
        // another channel than the last answer was for (launcher.ini edited, or the setting changed): ask now
        const std::string want = update::channelText(updateChannelValue());
        const bool channelChanged = updateState.lastChannel != want && !(updateState.lastChannel.empty() && want == std::string("releases"));
        if (!manual && !channelChanged && !update::shouldCheck(settings.checkUpdates, now, updateState))
            return;
        m_updateBody = gameBuild() / "update_check.body";
        m_updateAsked = phoneGet ? update::Channel::Releases : updateChannelValue(); // a phone offers published releases only
        std::error_code ec;
        fs::remove(m_updateBody, ec);
        const std::string feed = transitionFeed() ? update::kTransitionFeed : update::url();
        if (phoneGet)
        {
            m_phoneGet = std::make_unique<PhoneGet>();
            PhoneGet *job = m_phoneGet.get();
            const std::string url = feed;
            job->thread = std::thread([job, phoneGet, url] {
                int status = 0;
                std::string body;
                if (!phoneGet->get || !phoneGet->get(url, update::kUserAgent, "application/vnd.github+json", status, body))
                    status = 0, body.clear();
                job->status = status;
                job->body = std::move(body);
                job->done = true;
            });
            updateChecking = true;
            updateStatus.clear();
            return;
        }
        // one plain GET, no cookies, no account, a generic User-Agent; a short limit so a dead network costs seconds
        const bool main = m_updateAsked == update::Channel::Main;
        std::vector<std::string> argv = {"curl", "-sS", "-L", "--proto", update::testApiActive() ? "=https,http" : "=https", "--proto-redir",
                                         update::testApiActive() ? "=https,http" : "=https", "--max-time", std::to_string(update::kTimeoutSeconds),
                                         "--connect-timeout", std::to_string(update::kTimeoutSeconds - 1), "-A", update::kUserAgent, "-H",
                                         main ? "Accept: application/vnd.github.sha" : "Accept: application/vnd.github+json", "-o",
                                         pathText(m_updateBody), "-w", "%{http_code}",
                                         main ? update::mainShaUrl() : feed};
        m_update = std::make_unique<Process>();
        Process::Options options;
        std::string error;
        if (!m_update->start(argv, options, error))
        { // no curl: the same as no network
            m_update.reset();
            updateResult = update::evaluate(0, "", update::parseVersion(installedVersionText()), settings.updatePrerelease);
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
