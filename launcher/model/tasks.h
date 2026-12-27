// The launcher's state and what it runs. Everything long is a Python tool from tools/ (the same scripts people run by
// hand): doctor.py for the checks, build.py for the pipeline (disc check, extract, recompile, VU1 microcode, build),
// backup.py for the saves, mods.py for the mods folder, report.py, build_dir.py and rip_disc.py. They print
// `@sa {...}` events (tools/toolchain.py) that become a Task's stages, progress, error and result.
#pragma once

#include "util/quicksave_file.h"
#include "util/lsfg_store.h"

#include <chrono>

#include "caps.h"
#include "core/game.h"
#include "disc_check.h"
#include "game_launcher.h"
#include "graphics.h"
#include "json.h"
#include "mods_native.h"
#include "netplay.h"
#include "pack_status.h"
#include "process.h"
#include "tasklog.h"

#include "../../src/settings/look.h" // the Look choice (shared with the game)
#include "../../src/settings/profiles.h" // profiles, backups, versioned settings (shared with the game)
#include "../../src/util/https.h" // the one HTTPS request (the catalogue's list)
#include "../../src/util/sa_home.h" // the data home: the one resolver the game and tools/sa_paths.py share
#include "../../src/util/update_apply.h" // what "Update" does: the hash, the swap, the way (shared)
#include "../../src/util/update_check.h" // the update check's logic (shared)
#include "tasks_update_job.h"

#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <filesystem>
#include <map>
#include <atomic>
#include <memory>
#include <thread>
#include <string>
#include <vector>

namespace launcher
{
    struct Task
    {
        std::string kind; // build, tools, backup, backup_list, restore, report, mods, mods_list, rip_list, rip, build_dir_*,
                          // android_pack
        std::string title;
        std::unique_ptr<Process> process;
        struct Stage
        {
            std::string id, title;
            double start = 0, end = 0;
        };
        std::vector<Stage> stages;
        int done = 0, total = 0, eta = -1;
        double lastStep = 0; // when the step count last moved (a stage starting counts): tells a slow file from a stuck build
        std::string note;
        Json progress; // the last progress event as it came: tools/mods.py adds bytes_done, bytes_total, mods_done, mods_total, mod
        int item = 0, items = 0; // several files in one mods install: the one going (from 1) of how many; 0 when just one
        std::string itemName;
        std::deque<std::string> log;
        std::string errorCode, errorMessage, errorLog;
        // mod_password (tools/mods.py): what the archive's comment offers as its password, and whether the one given did not fit
        std::string passwordHint, passwordName;
        bool passwordWrong = false;
        // a failed download that reads like a blocked one (a certificate, TLS, proxy or connection error: model/offline.h): the
        // task's card offers "Blocked? Install manually"; manualEntry is the Manual setup entry it is about ("": the page's top)
        bool manualBlocked = false;
        std::string manualEntry;
        Json result;
        std::shared_ptr<tasklog::Log> logFile; // this task's file in <logs>/launcher (model/tasklog.h); null when it can't be made
        bool finished = false, cancelled = false;
        int exitCode = 0;
        double startTime = 0, endTime = 0;

        bool ok() const { return finished && !cancelled && exitCode == 0 && errorCode.empty(); }
    };

    // What a failure code from the tools means and what the player can do (shown under the error).
    struct ErrorHelp
    {
        const char *title;
        const char *fix;
    };
    const ErrorHelp &errorHelp(const std::string &code);

    struct Settings
    {
        std::string afterLaunch = "minimize"; // minimize (the game takes our place: screens/game_window.cpp), close, stay
        bool reduceMotion = false;            // the launcher's animations off; this alone decides (off until set)
        std::string language = "system";      // system (the OS's), or a code from launcher/lang (core/i18n.h)
        std::string theme = "system";         // system (the OS's appearance), light, dark
        bool setupBoth = false;               // Setup was asked for every title: the next one is offered when this one is ready (a phone)
        int uiSize = 100;                     // "Interface size", percent (theme::kUiSizes)
        bool mpOwnSave = false;               // the Multiplayer page: the player's story save instead of free roam
        bool mpWithoutMods = false;           // the Multiplayer page's "Start without mods": its own starts only, never Play
        std::string askedFirewall;            // the game's program whose start as a host has brought up Windows' firewall question: once for each
        int playedWithoutFix = 0;             // "Play anyway" was pressed for a build or pack without this fix (model/fixes.h): not asked again
        bool chipWarning = true;              // Play asks first on a phone whose chip nobody here has tested (phone::DeviceState::untested)
        std::string discOffer[core::kTitleCount]; // for each title's disc, the one question "Make the disc image smaller?": "" never due, "due" after the first build, "done" asked
        bool autoStart[core::kTitleCount] = {}; // explicitly chosen per title; off until enabled
        std::string libraryPalette = "ocean", libraryMotion = "symbols";
        bool skipIntro = true;                // Play sets SA_SKIP_MOVIES: the Rockstar logos and the intro movie are skipped
        std::string compat;                   // [stories] the compatibility switches that are on (model/compat.h)
        bool reportCardInterest = false;
        bool autoCatalogue = true;
        bool checkLauncherUpdates = true;    // the independent DiscTailor feed
        bool checkUpdates = true;             // once a day, a plain GET of the latest release (docs/LAUNCHER.md, Update check)
        bool updatePrerelease = false;        // also offer pre-releases
        std::string updateChannel = "releases"; // "releases" (published releases) or "main" (the newest commit; for testers)
        std::vector<std::string> openPacks;     // the Mods page's packs that are open (their keys)
        std::vector<std::string> foldedCategories; // the Catalogue's sections that are folded (core::modmeta::categoryKey)
    };

    class App
    {
    public:
        bool init(std::string &error);
        void update(double now); // polls the processes; call every frame

        // Mods > "Refresh catalogue": fetches the published list (core::Game::catalogueUrl) on a thread, only on that press. A newer
        // list is kept in <build>/catalogue.json and read again at the next start (model/mod_packs.h useFetchedCatalogue).
        void refreshCatalogue();
        bool catalogueRefreshing() const { return m_catalogueGet != nullptr; }
        std::string catalogueStatus; // "" or one line about the last press

        // the source (where tools/build.py is: a clone the launcher sits in, or the copy of the source the launcher's
        // app carries, kept in <data home>/source) and the build folder (launcher.ini, the game, sa.ini): the data
        // home, or build/ in a clone set up before it (src/util/sa_home.h)
        std::filesystem::path root, build;
        sa_home::Paths paths;
        std::filesystem::path bundledSource; // the source inside the launcher's app (empty in a clone)
        bool homeMode() const { return paths.homeMode(); }
        // the environment every tool and the game get: SA_HOME when the data home is used
        std::vector<std::pair<std::string, std::string>> homeEnv() const;
        // the title that is open (core/game.h kTitles): most launchers have one, and nothing to choose
        std::string gameId = core::openTitle().id;
        bool partTab = false; // the game part's own tab is open (model/game_part.h), over the title chosen before
        bool hasTabs() const;
        bool canSwitch(std::string *why = nullptr) const; // not while the game runs or a task works
        bool selectTitle(std::string_view id);            // its disc, its build, its saves and mods; remembered in launcher.ini
        bool selectPartTab();
        // the disc of a title as its settings file names it (launcher.ini's neighbour), checked once per path; empty: none chosen
        std::filesystem::path knownDisc(const core::Title &title);
        // a launcher with several titles: that one can be played (its disc is known and its program or game pack is there). Looked
        // up again every few seconds. A title that is not set up is a choice, never a fault: one disc is enough
        bool titleSetUp(const core::Title &title);
        bool titleBuilt(const core::Title &title); // ... its program or game pack alone
        // [Compiled game] the program that was built, of these titles, into one file in `folder`, and back (tools/game_backup.py). The answer is
        // gameCopyNote / gameCopyError. gameRestored: a restore went well (Setup goes on to its last step and clears it)
        void startGameCopy(bool back, const std::filesystem::path &where, const std::vector<const core::Title *> &titles); // where: the folder, the file
        std::string gameCopyNote, gameCopyError;
        bool gameRestored = false;
        // a phone: a title's game pack, also of one that is not shown
        struct TitlePack
        {
            std::filesystem::path folder;
            pack::Expect expect;
            std::string file; // its name as a file of its own
        };
        TitlePack titlePack(const core::Title &title) const;
        bool importPackOf(const core::Title &title, const pack::PackSource &source, std::string &message);
        bool rememberDisc(const core::Title &title, const std::filesystem::path &path); // a good disc of a title that is not open; false: said why
        std::filesystem::path savedIso(const std::filesystem::path &folder, const core::Title &title) const;
        std::filesystem::path titleBuild(const core::Title &title) const;
        std::filesystem::path titleData(const core::Title &title) const;
        std::filesystem::path gameBuild() const { return titleBuild(core::openTitle()); } // the game, its settings file and logs
        std::string gameExe() const;      // sa (sa.exe on Windows)
        std::filesystem::path gameProgram() const; // where it is
        const char *title() const;        // "San Andreas"
        std::vector<std::string> python;  // the interpreter (+ args): python3 (Windows: python / py -3)
        std::string pythonText;
        std::string sourceVersion;        // VERSION, and the clone's commit
        std::string sourceCommit;         // the commit this source is: git's HEAD, or what an update wrote to .sa-source-commit ("" unknown)

        // tools/doctor.py --json
        Json doctor;
        bool doctorRunning = false, doctorDone = false;
        // shown from build/launcher_state.json (the last answer) until this run's check answers: the first frame
        // already has the right layout; nothing in it may act on what the cache says (the UI shows it as checking)
        bool doctorCached = false;
        std::string doctorError;
        std::string toolsProblem; // the scripts the launcher runs aren't all in tools/ (set by init)
        // the check ran and gave no answer: the steps it decides are unknown, never "missing" (a launcher that runs no
        // tools has no check: it never fails)
        bool doctorFailed() const { return caps().runsTools && doctorDone && !doctorRunning && !doctor.isObject(); }
        void refresh();

        // the disc: checked here (instantly), remembered as iso= in build/sa.ini (where build.py and the game look)
        std::filesystem::path iso;
        DiscResult disc;
        bool discChecked = false, discFound = false; // found = picked by the scan, not the player
        void chooseDisc(const std::filesystem::path &path, bool byScan = false);
        void scanForDisc();
        // a disc image the app owns (its data home; on a phone its Documents): a cut-off one can be deleted from the app
        std::vector<std::filesystem::path> appOwnedFolders() const;
        bool discDeletable() const;       // the chosen disc is a file inside those folders
        bool deleteChosenDisc();          // removes it and forgets it; says why when it can't
        // "Make the disc image smaller (CHD)" (model/disc_shrink.h): a .chd, checked, then used. A computer writes it next to the .iso; a
        // phone into the app's own storage (paths.disc: the .iso may be a picked document). The .iso is deleted only on a yes (shrunkIso).
        bool discShrinkable() const; // caps().hasDiscShrink, and the chosen disc is an .iso
        std::filesystem::path shrinkTarget() const; // where the .chd goes
        uint64_t chosenDiscBytes() const;           // the chosen disc's size (a picked document's too); 0 unknown
        std::string shrinkSpaceProblem() const;     // "" or how much space is missing where the .chd goes
        void startShrinkDisc();
        // after a copy was made: the .iso it came from, when the app may delete it (inside appOwnedFolders); the UI asks, then
        // deleteShrunkIso() or clears it. Empty otherwise (a picked document or the player's own folder: they delete it themselves).
        std::filesystem::path shrunkIso;
        bool deleteShrunkIso();
        // The same, offered once after the first setup (screens/overlays.cpp): due, and it would work here and now (an .iso, room for the
        // copy, none there yet). Never in a folder RecompLauncher set up: it only takes the .iso. Looks at the disk: not for every frame.
        bool shrinkOfferDue() const;
        bool shrinkOfferWaits() const { return settings.discOffer[&core::openTitle() - core::kTitles] == "due"; } // the open title's disc has not been asked about
        void shrinkOfferShown(); // kept in launcher.ini: never asked again, whatever the answer

        std::unique_ptr<Task> task; // the one long thing running (or finished, until dismissed)
        bool busy() const { return task && !task->finished; }
        // The launcher reads the mods and the card again by itself (after its checks, when the folder changed). What the person presses in that
        // moment waits for the list (afterReading) and is not lost: a button of these pages is on while takes(), not only while !busy().
        bool reading() const { return busy() && (task->kind == "mods_list" || task->kind == "backup_list"); }
        bool takes() const { return !busy() || (reading() && !m_afterReading); }
        bool nativeJobRuns() const { return m_modsJob != nullptr; } // the running task is work in this process, not a tool
        void startBuild();
        void startBuildOf(const core::Title &title); // that title's, from the disc it is known to have
        void startBuildAgain() { startBuildOf(m_lastBuild ? *m_lastBuild : core::openTitle()); } // "Try again" after a build
        void startInstallTools();
        void startBackup();
        void startRestore(const std::string &backup);
        void startBackupList();
        // Saves in and out (model/saves_native.h, no Python): `source` is a raw PS2 save, a save folder, a .zip of either or a
        // PS2 memory card image; what is on the card is backed up first and never overwritten. The answer is savesNote /
        // savesError (the Saves sheet shows it). Export: a computer asks where to put the zip, a phone shows its share sheet.
        // On a phone (no tools to run) the list, backup and restore above are the same native code.
        // `source` also takes a .psu file (and, once save_convert exists, a PC save). One save: `format` is "zip" or "psu"; the
        // whole card can go out as a PS2 memory card image (.ps2). An empty destination is a phone's share folder.
        void startSavesImport(const std::filesystem::path &source);
        void startSavesExport(const std::filesystem::path &zip = {});
        void startSavesExportOne(const std::string &save, const std::string &format, const std::filesystem::path &dest = {});
        void startSavesExportQuick(const std::string &file, const std::filesystem::path &dest = {}); // a quick save or autosave
        void deleteQuickSave(const std::string &file);
        void startSavesExportCard(const std::filesystem::path &dest = {});
        // every title's saves in one file, and back (savesnative::exportTitles); only a launcher with several titles
        void startSavesExportAll(const std::filesystem::path &dest = {});
        void startSavesRestoreAll(const std::filesystem::path &file);
        std::string savesNote, savesError;
        bool nativeSaves() const;
        void startSavesExportJob(const std::string &title, std::vector<std::string> args, const std::filesystem::path &chosen);
        void finishSavesTask(const std::string &kind, bool ok, const std::string &message, const std::string &path);
        bool savesBusy() const { return task && !task->finished && task->kind.rfind("saves_", 0) == 0; }
        // the problem report (tools/report.py): the game's run logs, the newest crash / freeze / F9 capture, the
        // build's logs, scrubbed; the memory card only when withSaves. When it is made the Report dialog shows what is in
        // it and how to export it (reportReady: the screens open it once)
        // choices: what the "Report a problem" panel ticked, as report.py's arguments (model/report_plan.h pythonArgs)
        void startReport(bool withSaves = false, const std::vector<std::string> &choices = {});
        void startTaskTest(const std::string &script, const std::string &kind = "task_test"); // --task-test: any script as a task (tools/launcher_tasklog_check.py; --fake-task gives it a kind the screens know)
        bool reportWithSaves = false;
        Json reportResult;
        bool reportReady = false;
        // the game ended in a way that is worth a report: an exit code, a crash / freeze bundle written during the run,
        // or the run's marker (logs/.running) left behind (src/game/sa_diag.cpp). abnormalAsk: the screens ask once
        std::string abnormalReason;
        bool abnormalAsk = false;
        double gameStartWall = 0;
        void checkGameEnd(bool stoppedByLauncher);
        // the launcher that ends together with a game that failed (model/recomp_play.h) leaves the reason for its next start
        void keepGameEnd() const;
        void takeGameEnd();
        // copy the last report to a folder (Desktop, or one chosen): the copy's path, or "" (error in `error`)
        std::filesystem::path exportReport(const std::filesystem::path &folder, std::string &error) const;
        void startRipList();
        // the build folder (tools/build_dir.py): check what a chosen folder means, then use it
        void startBuildDirCheck(const std::filesystem::path &path);
        // one tool as the task (args: its path, then its arguments); nothing while another runs
        void runTool(const std::string &kind, const std::string &title, const std::vector<std::string> &args);
        // [bully] public: one native job on a thread as the task (the mods' and the saves' commands, a game part's own work, where no tool runs too):
        // `work` reports through the sink as a tool's `@sa` lines do; `command` is what the task's log says it ran
        void runNativeJob(const std::string &kind, const std::string &title, const std::string &command,
                          std::function<modsnative::Outcome(const modsnative::Sink *)> work);
        // a tool of the open title: "--game <id>" goes along when the launcher has several titles
        std::vector<std::string> titleTool(const char *name, const std::vector<std::string> &args = {}) const;
        std::vector<std::string> iosTool(const std::vector<std::string> &args) const;
        void startBuildDirSet(const std::filesystem::path &path);
        Json buildDirCheck; // the last check's answer, for the confirmation
        bool buildCustom() const;
        void startRip(const std::string &drive, const std::filesystem::path &out);
        void cancelTask();
        void dismissTask() { if (task && task->finished) task.reset(); }
        Json backups, drives;
        std::vector<sa_util::quicksave::Info> quickSaves; // the quick saves and autosaves, newest first
        Json saves; // the game's files on the card (backup.py list: saves)
        std::string reportPath; // the last report (report.py): its zip

        // the game pack a phone runs (model/pack_status.h): what is imported in the app's pack folder, and importing another.
        // Only a launcher with caps().hasPackImport reads it; Play waits for a pack that is ready.
        pack::Status packStatus;
        bool packDemo = false;                           // --demo pack:...: packStatus is the demo's, never read from disk
        pack::Status packRefused;                        // the last pick that was not taken, for the pack step (code "none": nothing)
        std::filesystem::path packFolder() const;        // SA_PACK_DIR, else <build>/pack (a phone: the app's files/pack)
        void refreshPack(bool deep = false);             // read the folder again
        bool importPack(const pack::PackSource &source, std::string &message); // message: what to tell the player

        // the Android game pack (tools/android.py pack): the recompiled code built for the phone from the chosen disc
        void startAndroidPack();
        // the Mobile page (tools/phone.py): SDK / NDK / JDK / glslang, the APK and the pack and their interface ids,
        // the phones connected (model, Android version, GPU)
        Json phone;
        bool phoneAsked = false;
        void startPhoneStatus();
        void startApkBuild();                         // tools/android.py build (the app; no disc)
        void startSdkSetup(bool acceptLicences);      // tools/phone.py setup-sdk (sdkmanager: NDK, CMake, platform)
        void startPhoneInstall(bool dryRun = false);  // tools/phone.py install: adb install -r + push of the pack
        void startPhoneCopy(const std::filesystem::path &folder);
        void startPhoneLog();                         // adb logcat into the task's log (Stop ends it)
        // the guided flow (model/mobile_flow.h): tools/android.py doctor, licences, setup, build, the signing key; tools/phone.py open / select
        std::string iosChosen;                        // the iPhone / iPad remembered by phone.py select (its id)
        Json mobileKey;                               // key-status --json (the signing key; null: not asked)
        Json mobileDoctor;                            // doctor --json (null when the tools folder has no such command)
        bool mobileDoctorAsked = false;
        bool phoneInstalledRun = false;               // the install ran from the page since the app or the pack last changed
        std::string phoneChosen;                      // the serial picked when several phones are connected
        std::string mobileNote;                       // the last answer of a quiet step (key made, backed up), shown on the page
        std::string mobileOpen;                       // a fixture's "open": words (details, maintainer, licence, install, key) the page opens at first
        bool mobileFixture = false;                   // --mobile-fixture: the answers are canned (tests, screenshots), no tool is asked
        bool loadMobileFixture(const std::filesystem::path &file); // {status, doctor, key, ios_devices, disc, ...} -> the members above
        void startAndroidDoctor();
        void startAndroidLicences();                  // the person accepted Google's licences: android.py setup --accept-licences
        void startAndroidSetup(bool acceptLicences = false); // android.py setup: installs what is missing locally
        void startIosSelect(const std::string &id, const std::string &name); // phone.py select --platform ios
        void startAndroidBuild(bool release);         // android.py build [--release]
        void startPhoneOpen();                        // phone.py open: starts the app on the phone
        void startPhoneSelect(const std::string &serial);
        void startKeyCreate();                        // android.py keygen --auto (the tool makes and keeps the passwords)
        void startKeyBackup(const std::filesystem::path &folder);
        std::string apkPath; // a prebuilt APK the player chose (launcher.ini apk=): the app has no game code, so a
                             // release's APK is used and only the pack is made here

        // iPhone / iPad (tools/ios.py, macOS only): a personal build with the player's own game code inside, signed
        // with their Apple ID. ios: setup's answer (problems, or team / device); iosDevices: devices' answer;
        // iosLines: what setup printed (Xcode, identity, profile, the 7-day note)
        Json ios, iosDevices;
        std::vector<std::string> iosLines;
        bool iosAsked = false;
        // the Mobile page's iPhone / iPad steps (screens/mobile.cpp): what is done from the page, and the build's optimisation
        std::string iosOpt;                 // "", "lto" or "quick": build and install must agree (the app is built into different folders)
        bool iosBuilt = false;              // the app is there (found at the status check, or built from the page)
        bool iosInstalledRun = false;       // installed and started from the page since the app was last built
        bool iosDiscPushed = false;         // the disc was copied over the cable from the page
        bool iosAppBuilt() const;           // build/ios/out[-nolto]/GTASARecompiled.app is there
        // without Xcode, on any computer (kGame.iosShell): the release's app without a game + a pack made here = the player's own .ipa
        std::filesystem::path iosShellFile, iosOwnFile;
        std::vector<std::filesystem::path> iosPackFiles;
        bool iosUsePacks = false;  // choose prebuilt code packs instead of compiling from the disc
        bool iosSourceReady() const
        {
            std::error_code ec;
            if (!iosUsePacks)
                return disc.ok && std::filesystem::is_regular_file(iso, ec);
            if (iosPackFiles.empty())
                return false;
            for (const auto &p : iosPackFiles)
                if (!std::filesystem::is_regular_file(p, ec))
                    return false;
            return true;
        }
        void startIosFile();        // ios.py insert --shell, with a disc or one or more code packs
        void startIosStatus();
        void startIosProvision();   // setup --provision: registers the app id (and device) with the player's team
        void startIosBuild();       // iosOpt: "" (the tool's default, ThinLTO), "lto" or "quick" (--opt)
        void startIosInstall();     // install, then run (open) it
        void startIosRun();         // start the installed app on the device
        void startIosPushDisc();    // the disc into the app's Documents (4.5 GB, once)
        void startIosLog();

        // the data home (tools/sa_paths.py): move (copy) the data of a clone set up before it, choose another place,
        // copy the disc into it
        Json homeResult;
        void startMigrate(bool dryRun);
        void startHomeSet(const std::filesystem::path &path);
        void startHomeReset();
        std::string dataTool() const;
        // where a game with a data folder of its own keeps it: the usual place, one the player chose, or one another program names (fixed)
        enum class DataPlace
        {
            Usual,
            Chosen,
            Fixed,
        };
        DataPlace dataPlace() const;
        void startCopyDisc();
        // everything from the disc to the game in one go (tools/prepare.py): data home, disc, tools, recompile, build
        void startPrepare(bool android = false);
        void startBugReport();       // tools/bugreport.py: the newest crash / capture, run log, sa.ini (docs/REPORTING.md)
        std::string bugReportPath;
        // where the game puts its settings, pictures and bug captures: next to its program, or in its data folder
        std::filesystem::path playFolder() const { return core::kGame.playsInData ? savesFolder() : gameBuild(); }
        std::filesystem::path logsFolder() const { return gameBuild() / "logs"; }
        std::filesystem::path crashesFolder() const { return playFolder() / "crashes"; }
        std::filesystem::path capturesFolder() const { return playFolder() / "captures"; }
        std::filesystem::path screenshotsFolder() const { return playFolder() / "screenshots"; }
        std::filesystem::path photosFolder() const { return core::kGame.photos ? playFolder() / "photos" : std::filesystem::path(); } // the in-game camera's (SA_PHOTO_DIR moves it); empty: the game keeps none
        std::filesystem::path recordingsFolder() const { return savesFolder() / "recordings"; }
        std::filesystem::path androidPack() const; // where android.py writes it (build/android/out/...)
        std::string androidPackPath;               // the last one made in this run (the task's result)

        // the mods folder (tools/mods.py: the folder the game reads). `mods` is the last `list` answer; a change runs
        // the command, then the list again. Mod tasks never take the window: a failure is modsError (the sheet shows it).
        Json mods;
        std::string modsError, modsNote;
        bool modsErrorOfList = false; // the error came from reading the list: the next good list clears it (a failed install's stays)
        Json modsResult;           // the last mods command's answer (the Mod packs page's result card); null after a failure
        std::string modsErrorCode; // the failure's code (no_space, mod_unsafe, ...) of the last mods command
        bool modsCancelled = false; // the last mods command was stopped by the person
        std::vector<std::string> modsArgs; // the last mods command started, as it runs (an install: the Mods page's progress card)
        int modsRun = 0;                   // counts the mods commands started: a new one is told from the one before
        // a copy with a password (mod_password): the box under the Mods page's title. `text` is what is typed (a secret: wiped when the
        // box closes); the install is run again with it in the environment of tools/mods.py (SA_MOD_PASSWORD), never as an argument
        struct ModsPassword
        {
            bool active = false, wrong = false;
            std::string name, hint, text;
            std::vector<std::string> args;
            std::string title;
        };
        ModsPassword modsPass;
        bool canAskModsPassword() const; // a computer: tools/mods.py can take it (a phone keeps the plain refusal)
        void modsPasswordGiven();        // the box's OK: runs the install again with what was typed
        void modsPasswordClose();        // the box's Cancel
        std::string modsRecognised; // the catalogue entry the last install was (model/mod_packs.h), "" none
        // the same commands without Python (model/mods_native.h): on a phone (no tools to run), or with --native-mods
        
#ifdef SA_NO_TOOLS
        bool nativeMods() const { return true; } // the phone set has no mods.py to run
#else
        bool nativeMods() const { return caps().nativeMods || !caps().runsTools; }
#endif
        bool modsBusy() const { return task && !task->finished && task->kind.rfind("mods", 0) == 0; }
        void startModsList();
        void startModsCommand(const std::vector<std::string> &args, const std::string &title);
        std::filesystem::path modsFolder() const; // the list's answer, else where the game looks by default

        // the game
        std::unique_ptr<GameLauncher> game; // how Play started it (model/game_launcher.h): a process, or a handover
        bool gameRunning = false, gameEnded = false;
        std::string windowLink; // the next game's SA_LAUNCHER_LINK (screens/game_window.cpp); empty: none
        int gameExit = 0;
        double gameStart = 0, gameEnd = 0;
        // Stop game: asks the game to close like a player's Cmd+Q / Alt+F4, then ends it if it is still there
        // kGameStopGrace seconds later. gameStopAsked: when (0 = not asked)
        static constexpr double kGameStopGrace = 6;
        double gameStopAsked = 0;
        bool gameKilled = false;
        bool gameStopping() const { return gameRunning && gameStopAsked > 0; }
        void stopGame();
        bool canShowGame() const; // a way back to the running game (Android)
        void showGame();
        std::filesystem::path gameLog;
        std::filesystem::path bootLog;  // this start's mods boot log (model/modlog.h), written when the game starts and ends
                                        // (when the mods were not read yet: when the list arrives, or the game ends first)
        std::filesystem::path modLogsFolder() const { return logsFolder() / "mods"; }
        std::filesystem::path taskLogsFolder() const { return logsFolder() / "launcher"; } // every task's output (model/tasklog.h)
        // the last lines of a task's log for the clipboard: from its file, else what the screen holds; scrubbed
        std::string taskLogForCopy(const Task &t) const;
        // `net`: the Multiplayer page's start (model/netplay.h); Play has none, and its game never hosts or joins by itself
        // `slot`: straight into the save of that slot (1..8, core/game.h slotEnv); 0: the title screen
        bool play(std::string &error, const netplay::Start *net = nullptr, int slot = 0);
        std::string gameExitText() const;

        Settings settings;
        void saveSettings();
        void applyLanguage(); // after the setting changed
        // Settings that survive a reinstall or an update (src/settings/profiles.h): the files, the profiles of the data home
        settings::profiles::Roots profileRoots() const;
        std::string profileMessage; // the last profile action's result, shown on the Settings sheet
        std::vector<settings::profiles::Info> profileList;
        void refreshProfiles();
        // The game's text language: `game.language` in the game's sa.ini (0 Auto, 1 American, 2 French, 3 German, 4 Italian,
        // 5 Spanish; the game's own F2 setting, src/game/sa_language.h). Read from the file again when it changed.
        int gameLanguage();
        bool setGameLanguage(int value); // false: the file could not be written
        // The game's own multiplayer settings in sa.ini (src/game/sa_multiplayer_page.cpp has the same ones): the host's join code ("off": none
        // is asked for), how many play, and the last address and code joined with.
        struct NetChoice
        {
            std::string code, address, joinCode;
            int64_t codeMade = 0; // sa_net::codeSecondsLeft()
            int players = 4;
            bool online = false;    // "Friends with my code" is chosen, here or on the game's page, and there is a meeting point (src/net/meet_address.h)
            bool explained = false; // what that means has been read once
            bool chosen = false;    // the player has said who can find the game: the launcher does not ask again
        };
        NetChoice netChoice() const;
        bool setGameKeys(const std::vector<std::pair<std::string, std::string>> &keys); // false: not written (also while the game runs: it would overwrite them)
        // The keys of the game's tools as the player presses them, read from the game's sa.ini by the game's own rules
        // (src/core/input/tool_keys_core.h setupFromIni: controls.tool_keys, tool_chord, the per-tool keys; a new install = Chord
        // Ctrl+Shift, an sa.ini from before defaults.version 5 = plain F-keys). `tool` is a core::toolkeys::Tool as int
        // (0 screenshot, 1 bug capture, 2 record, 3 report page, 4 debug overlay, 5 performance log). "" = no direct key (mode Off, or
        // none bound): the tool is then in the trainer menu's Tools tab. Looked at again when sa.ini changed.
        std::string toolKey(int tool);
        bool hasTool(int tool) const; // the game has this tool (core::kGame.toolKeys)
        std::string toolKeyOrTrainer(int tool); // toolKey(), or toolKeyTrainer() when it has no key
        // sa.ini as the game reads it (the same copy toolKey() uses); `legacy`: from before defaults.version 5 (plain tool keys)
        const std::vector<std::pair<std::string, std::string>> &gameIni(bool *legacy = nullptr);
        uint64_t playedSeconds(); // the time played in all runs together (util/playtime.h); 0: none yet
        std::string toolKeyTrainer();           // "F5 > Tools" (the trainer menu's key, controls.trainer_key)
        std::string settingsKeyName();          // the settings menu's key (controls.menu_key), "F2"
        std::string trainerKeyName();           // the trainer menu's key (controls.trainer_key), "F5"
        // Which game languages can be applied (bit v-1 for value v, 1..5): the disc's TEXT/<LANG>.GXT, or a file of that name in
        // the languages folder (a table of the player's own European disc; the game reads the same place, src/game/sa_mods.h).
        // The disc is read once per image; the folder again every few seconds. Bit 0 (American) is set for an unreadable disc.
        unsigned gameLanguagesAvailable();
        std::filesystem::path languagesFolder() const; // SA_LANGUAGES_DIR, else <data>/languages
        // Which of those the disc itself has (bit v-1): a table of the disc is never replaced by the folder's file
        unsigned gameLanguagesOnDisc();
        // A text file the player supplies for one of the four spare slots (value 2 French .. 5 Spanish): a GXT text table
        // (a file, or a folder holding one) is checked and copied into the languages folder as that slot's file, and `name`
        // (may be empty: the slot's own name) is what the launcher shows for it (languages/names.ini). false: `error` says why.
        // The game converts a table of the PC version when it loads it (src/core/text/gxt.h), so the copy is byte for byte.
        bool installGameLanguage(const std::filesystem::path &source, int value, const std::string &name, std::string &error);
        // What the panel says about a picked file (or a folder holding one): the slot its name asks for ("french.gxt" = 2; 0 = the
        // name says nothing) and whether it is a GXT table, and of which version of the game
        struct LanguageFile
        {
            int slot = 0;
            bool table = false, pc = false;
        };
        LanguageFile inspectGameLanguage(const std::filesystem::path &source) const;
        // Lossless Scaling frame generation (Settings > Graphics, Android): the game's own display.lsfg* keys in sa.ini, and the
        // player's Lossless.dll kept in the game's private folder (src/util/lsfg_store.h; bring your own, nothing is shipped)
        struct LsfgChoice
        {
            bool on = false;
            int mult = 2;  // 2..4
            int flow = 50; // 25..100 %
        };
        LsfgChoice lsfgChoice();
        bool setLsfgChoice(const LsfgChoice &choice); // false: sa.ini could not be written; "on" turns Frame interpolation off
        // The way up the game is played on a phone or tablet: its own display.orientation (src/core/display/orientation.h)
        int gameOrientation();                 // 0 Auto, 1 Portrait, 2 Landscape
        bool setGameOrientation(int value);    // false: the settings file could not be written
        sa_lsfg_store::Info lsfgDll();
        bool installLsfgDll(const std::filesystem::path &source, std::string &error); // copies the picked file (or document)
        void removeLsfgDll();
        bool removeGameLanguage(int value);        // the folder's file for that slot and its name; the disc's is never touched
        std::string gameLanguageName(int value);   // the name the player gave that slot; "" when none
        std::filesystem::path langDiscFor;
        unsigned langDiscMask = 0, langFolderMask = 0;
        std::chrono::steady_clock::time_point langFolderAt{};
        std::string langNames[6];                         // languages/names.ini by value, read every few seconds
        std::chrono::steady_clock::time_point langNamesAt{};
        int gameLangValue = 0;
        std::filesystem::file_time_type gameLangStamp{};
        bool gameLangRead = false;
        std::string toolKeyTexts[6], trainerKeyText, menuKeyText;
        std::vector<std::pair<std::string, std::string>> gameIniPairs;
        bool gameIniLegacy = false;
        uint64_t played = 0; // playedSeconds(), read again every few seconds
        std::filesystem::path playedFolder;
        std::chrono::steady_clock::time_point playedRead{};
        std::filesystem::file_time_type toolKeysStamp{};
        bool toolKeysRead = false;
        void readToolKeys();
        void profileAction(const std::string &verb, const std::string &name, const std::string &arg = "");
        // The Graphics block (model/graphics.h, Settings and Setup's DLSS row; Windows): the renderer and the upscaler the
        // game starts with (its sa.ini keys) and whether DLSS can run. Files are looked at again every few seconds, the
        // graphics cards once per run.
        const graphics::Probe &graphicsProbe();
        bool setGraphics(const graphics::Choices &choices); // false: sa.ini could not be written
        // Settings > Look (the game's F2 Graphics > Look): settings/look.h on the game's sa.ini
        settings::look::IniState lookState();
        bool setLook(settings::look::Look look); // false: sa.ini could not be written
        void startDlssGet(); // Get DLSS files: tools/deps.py streamline --game-dir <the game's folder>, a task
        graphics::Probe gfxProbe;
        std::chrono::steady_clock::time_point gfxAt{};
        std::vector<graphics::Adapter> gfxGpus;
        bool gfxGpusRead = false;
        std::string lookKept; // keepSettings: the sa.ini text of this run's choice (nothing written)
        bool gfxKept = false; // keepSettings: the choice of this run (nothing written)
        graphics::Choices gfxKeptChoices;
        std::filesystem::path keysFile() const; // the file they are in
        bool writeGameKeys(std::vector<std::pair<std::string, std::string>> keys); // ... with these lines changed
        bool writeGameIni(const std::string &text); // the game's sa.ini replaced (a temporary file, then a rename)

        // The update check (src/util/update_check.h): at most once a day, never blocks; the banner offers the release page
        update::Result updateResult;
        update::State updateState;
        bool updateChecking = false, updateChecked = false;
        std::string updateStatus; // "" or one line ("Up to date", "Could not check")
        void startUpdateCheck(bool manual);
        // Home's banner (update::bannerFor): stays until the player has updated, from the saved state with no connection; a phone
        // only for a release with a newer APK. "Check for updates" off silences it.
        update::Banner updateBannerInfo() const;
        const char *feedbackRepository() const;
        void openDiscord() const;
        bool updateBanner() const { return updateBannerInfo().show; }
        // the game pack's fate for this release, on a phone with a pack (Unknown: say nothing)
        update::PackAdvice updatePackAdvice(const update::Release &release) const;
        void openUpdatePage() const; // the banner's release page (https://github.com/ only)
        // "New in X.Y.Z: ..." once after an update (docs/LAUNCHER.md): checkNews() at the start decides; newsOpen until the next start
        std::string newsText; // the sentence that ships with the build (NEWS), set only when it is due
        bool newsOpen = false;
        void checkNews();
        void checkAnnouncements(bool manual);
        update::Announcement announcement;
        bool announcementPending() const { return m_announcementGet != nullptr; }
        const std::string &announcementText() const;
        void dismissAnnouncement();
        std::string newsSentenceText() const; // NEWS of the source folder, else the one the app was built with, for the installed version
        update::Channel updateChannelValue() const { return update::channelFromText(settings.updateChannel); }
        void setUpdateChannel(const std::string &channel); // "releases" / "main": forgets the offer, asks again

        // Updating from GitHub (model/tasks_update.cpp, docs/LAUNCHER.md "Updating from GitHub"): the banner's Update button
        // opens a panel (updatePanelOpen) that says what will happen; "Update" runs the work as the task "self_update".
        // Desktop only: updateAvailable() is false without tools or the update check.
        bool updatePanelOpen = false;
        bool updateNoteOpen = false; // the phone's small panel behind Home's update pill
        bool updateUnverifiedOk = false;         // the player ticked "install without a checksum"
        update::InstallFacts updateFacts;        // what the install allows; read when the panel opens
        update::MethodChoice updateMethod;
        bool updateFactsReady = false, updateFactsRunning = false;
        std::string updateNote;                  // what the last hand-off said (a rolled-back update), shown once
        bool updateNoteOk = true;
        bool updateAvailable() const;            // an update can be applied from here (the check found one, tools exist)
        void openUpdatePanel();                  // reads the facts, then the panel can say how
        void closeUpdatePanel() { updatePanelOpen = false; }
        void startUpdateApply();
        enum class UpdateHash { Listed, InAsset, Unlisted };
        UpdateHash updateHashState() const;
        bool updateToolchainOk() const;          // the doctor's compiler check (unknown counts as fine)
        std::string updateToolchainMessage() const;
        // the previous source an update keeps (<install>.prev): roll back to it, or let it go
        bool updatePrevExists() const;
        std::string updatePrevVersion() const;
        void rollbackUpdate();
        void removeUpdatePrev();
        // "Delete build files" (model/build_clean.h): what the compiler's build folders hold, asked on a thread (-1: not asked yet,
        // -2: asking), and the delete as a quiet task (kind "clean_build"); not while a task, the game or an update runs
        long long buildFilesBytes = -1;
        void measureBuildFiles();
        bool canCleanBuild() const;
        void startCleanBuild();
        void readUpdateNote();                   // the hand-off's note file, once, at start
        std::string installedVersionText() const; // VERSION's first line
        bool keepSettings = false; // screenshots and the self-test: launcher.ini is never written

        std::string toast; // a short message under the buttons
        double toastTime = 0;
        void say(const std::string &text, double now = -1);

        bool shortcut(std::string &error);
        std::filesystem::path quickSavesFolder() const;
        void readQuickSaves(); // into quickSaves, as the open title's game writes them
        std::filesystem::path savesFolder() const; // the game's data folder (the memory card, mods, backups)
        std::string next() const; // doctor's "next" with the launcher's own disc check over it; "recheck" when it failed
        // what is built (the pack, on a phone) was converted before a fix every player should have: {its number, the number wanted};
        // second 0 = nothing is missing (model/fixes.h)
        std::pair<int, int> missingFix() const;

    private:
        std::map<std::string, std::string> m_librarySnapshot; // effective preferences at last load/save
        std::unique_ptr<Process> m_doctor;
        std::chrono::steady_clock::time_point m_doctorSince; // when it started: a check that hangs is ended (tasks_core.cpp)
        std::unique_ptr<Process> m_update; // curl, one plain GET
        // a phone's check: the platform's HTTPS hook (phone::UpdateHooks) on a thread
        struct PhoneGet
        {
            std::thread thread;
            std::atomic<bool> done{false};
            int status = 0;
            std::string body;
            ~PhoneGet()
            {
                if (thread.joinable())
                    thread.join();
            }
        };
        std::unique_ptr<PhoneGet> m_phoneGet;
        struct CatalogueGet
        {
            std::thread thread;
            std::atomic<bool> done{false}, cancel{false};
            sa_https::Response answer;
            ~CatalogueGet()
            {
                cancel = true;
                if (thread.joinable())
                    thread.join();
            }
        };
        std::unique_ptr<CatalogueGet> m_catalogueGet, m_announcementGet;
        std::string m_dismissedAnnouncement;
        bool m_catalogueLoaded = false; // the kept list was read
        void pollCatalogue();
        void finishUpdateCheck(int status, const std::string &body); // the answer of either kind of request
        // the self-update's thread (tasks_update.cpp): the install's facts, or the whole update as the task "self_update"
        struct UpdateJob
        {
            enum class Mode { Facts, Apply } mode = Mode::Facts;
            std::thread thread;
            std::atomic<bool> done{false}, cancel{false};
            std::mutex lock;
            std::deque<std::string> lines;
            updatejob::Outcome outcome;
            update::InstallFacts facts;
            ~UpdateJob()
            {
                cancel = true;
                if (thread.joinable())
                    thread.join();
            }
        };
        std::unique_ptr<UpdateJob> m_updateJob;
        std::future<long long> m_buildMeasure;
        void pollUpdateJob();             // update(): the thread's lines and its end
        bool spawnUpdateHandoff(std::string &error); // tools/update_handoff.py, then the launcher closes
        update::Channel m_updateAsked = update::Channel::Releases; // the channel the running check asks about
        bool m_bootPending = false;        // the game started before the mods list was read: the boot log's header waits for it
        std::string m_bootCommand;
        void writeBootLog();
        // a native mods command runs on a thread of its own; update() takes its answer as a tool's
        struct ModsJob
        {
            std::thread thread;
            std::atomic<bool> done{false};
            std::atomic<bool> cancel{false}; // Cancel: the install stops at its next step and undoes what it moved
            std::mutex lock;
            std::vector<std::string> lines;  // the install's progress events (JSON), taken by update()
            modsnative::Sink sink;
            modsnative::Outcome outcome;
            bool stopOnClose = false; // the launcher is closed: give up (a smaller disc copy) instead of finishing first (an install)
            ~ModsJob()
            {
                if (stopOnClose)
                    cancel = true;
                if (thread.joinable())
                    thread.join();
            }
        };
        std::unique_ptr<ModsJob> m_modsJob;
        std::function<void()> m_afterReading; // pressed while a list was read: started as soon as that is done
        bool afterReading(std::function<void()> work);
        void runModsNative(const std::string &kind, const std::string &title, const std::vector<std::string> &args);
        void runSavesNative(const std::string &kind, const std::string &title, const std::vector<std::string> &args);
        std::filesystem::path m_updateBody;
        std::vector<std::string> m_doctorOut;
        struct SetUp
        {
            bool built = false, ready = false;
            std::chrono::steady_clock::time_point next{};
        };
        std::map<std::string, SetUp> m_setUp; // titleSetUp()'s answers
        std::map<std::string, std::filesystem::path> m_knownDiscs; // knownDisc()'s answers by title
        bool m_titleChosen = false; // launcher.ini named the tab, or the player did (else the first disc found decides)
        std::string isoKey(const core::Title &title) const;
        void bringSettings(const std::filesystem::path &to) const;
        double m_now = 0;
        bool findPython(std::string &error);        // tasks_tools.cpp: the interpreter the tools run with
        bool syncBundledSource(std::string &error); // tasks_tools.cpp: the app's source copied into the data home
        void checkToolScripts();                    // tasks_tools.cpp: sets toolsProblem
        void loadGame(); // the disc (sa.ini, else a scan) and the last doctor answer, then a check
        std::vector<std::pair<std::string, std::string>> m_toolEnv; // added to the environment of the next runTool only (then emptied)
        std::string m_modsPassTitle;
        std::vector<std::string> m_modsPassArgs; // the install a password box is about, as it was given
        void handleLine(Task &t, const std::string &line);
        void openTaskLog(Task &t, const std::string &command, const std::vector<std::string> &envKeys);
        void finishTask(Task &t);
        void loadSettings();
        void loadFolder();
        bool writeIsoToIni(const std::filesystem::path &path, const core::Title &title);
        const core::Title *m_lastBuild = nullptr;
        bool m_firstBuild = false; // its program was not there when that build started
        std::string &discOffer(const core::Title &t) { return settings.discOffer[&t - core::kTitles]; }
        static std::string discOfferKey(const core::Title &t);
        static const core::Title *discOfferTitle(std::string_view key);
    };
}
