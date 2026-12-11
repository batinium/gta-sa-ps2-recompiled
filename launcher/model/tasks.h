// The launcher's state and what it runs. Everything long is a Python tool from tools/ (the same scripts people run by
// hand): doctor.py for the checks, build.py for the pipeline (disc check, extract, recompile, VU1 microcode, build),
// backup.py for the saves, mods.py for the mods folder, report.py, build_dir.py and rip_disc.py. They print
// `@sa {...}` events (tools/toolchain.py) that become a Task's stages, progress, error and result.
#pragma once

#include "util/lsfg_store.h"

#include <chrono>

#include "caps.h"
#include "disc_check.h"
#include "game_launcher.h"
#include "graphics.h"
#include "json.h"
#include "mods_native.h"
#include "pack_status.h"
#include "process.h"
#include "tasklog.h"

#include "../../src/settings/profiles.h" // profiles, backups, versioned settings (shared with the game)
#include "../../src/util/sa_home.h" // the data home: the one resolver the game and tools/sa_paths.py share
#include "../../src/util/update_apply.h" // what "Update" does: the hash, the swap, the way (shared)
#include "../../src/util/update_check.h" // the update check's logic (shared)
#include "tasks_update_job.h"

#include <deque>
#include <mutex>
#include <filesystem>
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
        std::deque<std::string> log;
        std::string errorCode, errorMessage, errorLog;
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
        std::string afterLaunch = "minimize"; // minimize, close, stay
        bool reduceMotion = false;            // the launcher's animations off; this alone decides (off until set)
        std::string language = "system";      // system (the OS's), or a code from launcher/lang (core/i18n.h)
        std::string theme = "system";         // system (the OS's appearance), light, dark
        int uiSize = 100;                     // "Interface size", percent (theme::kUiSizes)
        bool skipIntro = true;                // Play sets SA_SKIP_MOVIES: the Rockstar logos and the intro movie are skipped
        bool checkUpdates = true;             // once a day, a plain GET of the latest release (docs/LAUNCHER.md, Update check)
        bool updatePrerelease = false;        // also offer pre-releases
        std::string updateChannel = "releases"; // "releases" (published releases) or "main" (the newest commit; for testers)
    };

    class App
    {
    public:
        bool init(std::string &error);
        void update(double now); // polls the processes; call every frame

        // the source (where tools/build.py is: a clone the launcher sits in, or the copy of the source the launcher's
        // app carries, kept in <data home>/source) and the build folder (launcher.ini, the game, sa.ini): the data
        // home, or build/ in a clone set up before it (src/util/sa_home.h)
        std::filesystem::path root, build;
        sa_home::Paths paths;
        std::filesystem::path bundledSource; // the source inside the launcher's app (empty in a clone)
        bool homeMode() const { return paths.homeMode(); }
        // the environment every tool and the game get: SA_HOME when the data home is used
        std::vector<std::pair<std::string, std::string>> homeEnv() const;
        const std::string gameId = "sa";
        std::filesystem::path gameBuild() const { return build; }
        std::string gameExe() const;      // sa (sa.exe on Windows)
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

        std::unique_ptr<Task> task; // the one long thing running (or finished, until dismissed)
        bool busy() const { return task && !task->finished; }
        void startBuild();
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
        void startSavesExportCard(const std::filesystem::path &dest = {});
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
        // the .rar / .7z names an install just left in the inbox; on a phone the screens warn about them once
        std::string queuedArchives;
        double gameStartWall = 0;
        void checkGameEnd(bool stoppedByLauncher);
        // copy the last report to a folder (Desktop, or one chosen): the copy's path, or "" (error in `error`)
        std::filesystem::path exportReport(const std::filesystem::path &folder, std::string &error) const;
        void startRipList();
        // the build folder (tools/build_dir.py): check what a chosen folder means, then use it
        void startBuildDirCheck(const std::filesystem::path &path);
        void startBuildDirSet(const std::filesystem::path &path);
        Json buildDirCheck; // the last check's answer, for the confirmation
        bool buildCustom() const;
        void startRip(const std::string &drive, const std::filesystem::path &out);
        void cancelTask();
        void dismissTask() { if (task && task->finished) task.reset(); }
        Json backups, drives;
        Json saves; // the game's files on the card (backup.py list: saves)
        std::string reportPath; // the last report (report.py): its zip

        // the game pack a phone runs (model/pack_status.h): what is imported in the app's pack folder, and importing another.
        // Only a launcher with caps().hasPackImport reads it; Play waits for a pack that is ready.
        pack::Status packStatus;
        bool packDemo = false;                           // --demo pack:...: packStatus is the demo's, never read from disk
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
        void startCopyDisc();
        // everything from the disc to the game in one go (tools/prepare.py): data home, disc, tools, recompile, build
        void startPrepare(bool android = false);
        void startBugReport();       // tools/bugreport.py: the newest crash / capture, run log, sa.ini (docs/REPORTING.md)
        std::string bugReportPath;
        std::filesystem::path logsFolder() const { return gameBuild() / "logs"; }
        std::filesystem::path crashesFolder() const { return gameBuild() / "crashes"; }
        std::filesystem::path capturesFolder() const { return gameBuild() / "captures"; }
        std::filesystem::path screenshotsFolder() const { return gameBuild() / "screenshots"; }
        std::filesystem::path photosFolder() const { return gameBuild() / "photos"; } // the in-game camera's (SA_PHOTO_DIR moves it)
        std::filesystem::path recordingsFolder() const { return savesFolder() / "recordings"; }
        std::filesystem::path androidPack() const; // where android.py writes it (build/android/out/...)
        std::string androidPackPath;               // the last one made in this run (the task's result)

        // the mods folder (tools/mods.py: the folder the game reads). `mods` is the last `list` answer; a change runs
        // the command, then the list again. Mod tasks never take the window: a failure is modsError (the sheet shows it).
        Json mods;
        std::string modsError, modsNote;
        bool modsErrorOfList = false; // the error came from reading the list: the next good list clears it (a failed install's stays)
        // a mod over the size limit (mod_ask_big): the question, and the command that is the yes (the same one with --big)
        std::string modsAsk;
        std::vector<std::string> modsAskArgs;
        std::string modsAskTitle;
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
        int gameExit = 0;
        double gameStart = 0, gameEnd = 0;
        // Stop game: asks the game to close like a player's Cmd+Q / Alt+F4, then ends it if it is still there
        // kGameStopGrace seconds later. gameStopAsked: when (0 = not asked)
        static constexpr double kGameStopGrace = 6;
        double gameStopAsked = 0;
        bool gameKilled = false;
        bool gameStopping() const { return gameRunning && gameStopAsked > 0; }
        void stopGame();
        std::filesystem::path gameLog;
        std::filesystem::path bootLog;  // this start's mods boot log (model/modlog.h), written when the game starts and ends
                                        // (when the mods were not read yet: when the list arrives, or the game ends first)
        std::filesystem::path modLogsFolder() const { return logsFolder() / "mods"; }
        std::filesystem::path taskLogsFolder() const { return logsFolder() / "launcher"; } // every task's output (model/tasklog.h)
        // the last lines of a task's log for the clipboard: from its file, else what the screen holds; scrubbed
        std::string taskLogForCopy(const Task &t) const;
        bool play(std::string &error);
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
        bool installGameLanguage(const std::filesystem::path &source, int value, const std::string &name, std::string &error);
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
        void profileAction(const std::string &verb, const std::string &name, const std::string &arg = "");
        // The Graphics block (model/graphics.h, Settings and Setup's DLSS row; Windows): the renderer and the upscaler the
        // game starts with (its sa.ini keys) and whether DLSS can run. Files are looked at again every few seconds, the
        // graphics cards once per run.
        const graphics::Probe &graphicsProbe();
        bool setGraphics(const graphics::Choices &choices); // false: sa.ini could not be written
        void startDlssGet(); // Get DLSS files: tools/deps.py streamline --game-dir <the game's folder>, a task
        graphics::Probe gfxProbe;
        std::chrono::steady_clock::time_point gfxAt{};
        std::vector<graphics::Adapter> gfxGpus;
        bool gfxGpusRead = false;
        bool gfxKept = false; // keepSettings: the choice of this run (nothing written)
        graphics::Choices gfxKeptChoices;
        bool writeGameIni(const std::string &text); // the game's sa.ini replaced (a temporary file, then a rename)

        // The update check (src/util/update_check.h): at most once a day, never blocks; the banner offers the release page
        update::Result updateResult;
        update::State updateState;
        bool updateChecking = false, updateChecked = false;
        std::string updateStatus; // "" or one line ("Up to date", "Could not check")
        void startUpdateCheck(bool manual);
        bool updateBanner() const; // an update the player has not dismissed
        void dismissUpdate();
        void openUpdatePage() const;
        update::Channel updateChannelValue() const { return update::channelFromText(settings.updateChannel); }
        void setUpdateChannel(const std::string &channel); // "releases" / "main": forgets the offer, asks again

        // Updating from GitHub (model/tasks_update.cpp, docs/LAUNCHER.md "Updating from GitHub"): the banner's Update button
        // opens a panel (updatePanelOpen) that says what will happen; "Update" runs the work as the task "self_update".
        // Desktop only: updateAvailable() is false without tools or the update check.
        bool updatePanelOpen = false;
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
        void readUpdateNote();                   // the hand-off's note file, once, at start
        std::string installedVersionText() const; // VERSION's first line
        bool keepSettings = false; // screenshots and the self-test: launcher.ini is never written

        std::string toast; // a short message under the buttons
        double toastTime = 0;
        void say(const std::string &text, double now = -1);

        bool shortcut(std::string &error);
        std::filesystem::path savesFolder() const; // the game's data folder (the memory card, mods, backups)
        std::string next() const; // doctor's "next" with the launcher's own disc check over it; "recheck" when it failed

    private:
        std::unique_ptr<Process> m_doctor;
        std::unique_ptr<Process> m_update; // curl, one plain GET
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
            modsnative::Outcome outcome;
            ~ModsJob()
            {
                if (thread.joinable())
                    thread.join();
            }
        };
        std::unique_ptr<ModsJob> m_modsJob;
        void runModsNative(const std::string &kind, const std::string &title, const std::vector<std::string> &args);
        // one native job on a thread (the mods' and the saves' commands): `command` is what the task's log says it ran
        void runNativeJob(const std::string &kind, const std::string &title, const std::string &command,
                          std::function<modsnative::Outcome()> work);
        void runSavesNative(const std::string &kind, const std::string &title, const std::vector<std::string> &args);
        std::filesystem::path m_updateBody;
        std::vector<std::string> m_doctorOut;
        double m_now = 0;
        bool findPython(std::string &error);        // tasks_tools.cpp: the interpreter the tools run with
        bool syncBundledSource(std::string &error); // tasks_tools.cpp: the app's source copied into the data home
        void checkToolScripts();                    // tasks_tools.cpp: sets toolsProblem
        void loadGame(); // the disc (sa.ini, else a scan) and the last doctor answer, then a check
        void runTool(const std::string &kind, const std::string &title, const std::vector<std::string> &args);
        void handleLine(Task &t, const std::string &line);
        void openTaskLog(Task &t, const std::string &command, const std::vector<std::string> &envKeys);
        void finishTask(Task &t);
        void loadSettings();
        void loadFolder();
        bool writeIsoToIni(const std::filesystem::path &path);
    };
}
