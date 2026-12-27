// The window's frame: which mode is shown and the transitions between them, the readings of the model the screens
// share, and the actions several screens start.
#include "model/phone_hooks.h"
#include "util/env.h"
#include "util/u8path.h"
#include "shell.h"
#include "library_wave.h"

#include "file_picker.h"
#include "game_window.h"
#include "mod_packs.h"

#include "core/i18n.h"
#include "model/os.h"
#include "model/achievements.h"
#include "model/game_part.h"
#include "model/offline.h"
#include "model/recomp_play.h"
#include "model/system.h"
#include "platform/platform.h"

#include <utility>
#include <cmath>
#include <fstream>
#include <iterator>
#include <ctime>

namespace fs = std::filesystem;

namespace screens
{
    Shell shell;
    Layout layout;

    // The room the screens have: a desktop's window under its title bar (drawn here, as it always was); a phone's
    // inside the safe area (the notch, the bars), above the tab strip, or above the soft keyboard while it is up.
    Rect frameLayout(Rect window)
    {
        layout.window = window;
        if (!theme::touchFirst)
        {
            Rect content = window;
            core::cutTop(content, drawTitleBar(window));
            layout.content = content;
            layout.tabs = layout.keyboard = 0;
            return content;
        }
        const platform::Insets &in = platform::window.safeArea;
        ui::animate(layout.keyboard, platform::window.keyboardHeight, 18);
        // the keyboard covers the strip (a field has the keyboard's room, not the tabs')
        layout.tabs = layout.keyboard > px(1) || libraryPage(shell.sheet) ? 0.0f :
            px(theme::tap(phoneSideways() ? theme::kTabStripShort : theme::kTabStrip)) + in.bottom;
        const float bottom = window.bottom() - std::max({layout.keyboard, layout.tabs, float(in.bottom)});
        layout.content = {window.x + in.left, window.y + in.top, window.w - in.left - in.right, bottom - window.y - in.top};
        core::cutTop(layout.content, drawTouchHeader(layout.content));
        platform::Chrome chrome; // no title bar to drag: the phone has none
        platform::setChrome(chrome);
        return layout.content;
    }

    namespace
    {
        int g_forcedMode = -1; // --screen: a mode shown whatever the model says
        float g_dark = -1; // the palette, 1 dark, 0 light: fades across when it changes

        // the folder warnings that need action; the doctor marks the others level "info" (they work as they are)
        size_t actionableWarnings(const App &app)
        {
            const launcher::Json &list = app.doctor["folder"]["warnings"];
            size_t n = 0;
            for (size_t i = 0; i < list.size(); ++i)
                n += list[i]["level"].str() == "info" ? 0 : 1;
            return n;
        }
        bool hasWarnings(const App &app) { return actionableWarnings(app) > 0; }

        void demoTask(App &app, const std::string &demo)
        {
            if (demo == "playing")
            {
                app.gameRunning = true;
                app.gameStart = ui::state.wall - 754;
                return;
            }
            if (demo == "playable") // Home with Play ready and a disc taken as checked: a test's stand-in for the game can be started
            {
                app.disc.ok = true;
                app.disc.code = "ok";
                app.discChecked = true;
                app.iso = "GTA_SA.iso";
                bool ok = false;
                app.doctor = launcher::Json::parse("{}", &ok); // not "Checking": a script's clicks come before the real answer does
                app.doctorDone = true;
                app.doctorCached = false;
                return;
            }
            if (demo == "transition" || demo == "transition-note" || demo == "announcement")
            {
                if (demo == "announcement")
                    app.announcement = {"example", app.newsSentenceText(), 4102444800LL};
                else
                {
                    app.newsText = app.newsSentenceText();
                    app.newsOpen = !app.newsText.empty();
                    app.updateResult = update::transitionResult(200,
                        R"([{"tag_name":"disctailor-v1.0.0","draft":false,"prerelease":false,"html_url":"https://github.com/batinium/DiscTailor/releases/tag/disctailor-v1.0.0","assets":[{"name":"DiscTailor-1.0.0-android.apk","size":100,"browser_download_url":"https://github.com/batinium/DiscTailor/releases/download/disctailor-v1.0.0/DiscTailor-1.0.0-android.apk"}]}])",
                        update::parseVersion("0.1.3"), false, "android");
                    app.updateNoteOpen = demo == "transition-note";
                }
                return;
            }
            if (demo == "update") // the update banner, from canned release JSON (no network)
            {
                app.updateResult = update::evaluate(
                    200,
                    "{\"tag_name\":\"v0.2.0\",\"html_url\":\"https://github.com/example/example/releases/tag/v0.2.0\","
                    "\"body\":\"## What is new\\n- Profiles that survive an update\\n- A quieter menu\"}",
                    update::parseVersion("0.1.0"), false);
                app.updateStatus = "Update available: v0.2.0";
                return;
            }
            // the phone's banner (run with --caps mobile --touch): a release whose notes carry a newer APK; "update-pack" adds the game
            // pack line (the app's pack was made for another interface id), "update-pack-keep" the pack that still fits
            if (demo == "update-phone" || demo == "update-pack" || demo == "update-pack-keep")
            {
                const bool pack = demo != "update-phone";
                app.updateResult = update::evaluate(
                    200,
                    std::string("{\"tag_name\":\"v0.2.0\",\"html_url\":\"https://github.com/example/example/releases/tag/v0.2.0\","
                                "\"body\":\"New in 0.2.0: Mods keep their order after an update, and the touch controls remember their place.\\n"
                                "APK: 0.2.0\\n") +
                        (pack ? (demo == "update-pack" ? "Pack interface: ffffffffffffffff\\n" : "Pack interface: 0123456789abcdef\\n") : "") + "\"}",
                    update::parseVersion("0.1.0"), false);
                app.updateStatus = "Update available: v0.2.0";
                if (pack)
                {
                    app.packDemo = true;
                    app.packStatus.state = launcher::pack::State::Ready;
                    app.packStatus.code = "ok";
                    app.packStatus.abi = "0123456789abcdef";
                    app.packStatus.size = 213ull * 1000 * 1000;
                    app.disc.ok = true;
                    app.disc.code = "ok";
                    app.discChecked = true;
                    app.iso = "GTA_SA.iso";
                }
                return;
            }
            if (demo == "update-note") // the phone's panel behind the pill
            {
                demoTask(app, "update-pack");
                app.updateNoteOpen = true;
                return;
            }
            if (demo == "news") // "New in X.Y.Z" after an update (and no banner)
            {
                app.newsText = "Mods keep their order after an update, and the touch controls remember their place.";
                app.newsOpen = true;
                return;
            }
            if (demo == "update-news") // both: the banner and the sentence
            {
                demoTask(app, "update");
                demoTask(app, "news");
                return;
            }
            if (demo == "updatepanel") // the panel an Update button opens, on canned data (nothing is downloaded or run)
            {
                app.updateResult = update::evaluate(
                    200,
                    "{\"tag_name\":\"v0.2.0\",\"html_url\":\"https://github.com/example/example/releases/tag/v0.2.0\","
                    "\"body\":\"## What is new\\n- Profiles that survive an update\\n- A quieter menu\\n- Faster boot\\n\\n## Fixes\\n"
                    "- The map no longer flickers\\n- Touch controls remember their place\\n\\nsha256: "
                    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\"}",
                    update::parseVersion("0.1.0"), false);
                if (const char *notesFile = sa_env::nonEmpty("SA_LAUNCHER_DEMO_NOTES")) // tests: a real release's notes (Markdown)
                {
                    std::ifstream in(sa_util::pathOf(notesFile), std::ios::binary);
                    app.updateResult.release.rawNotes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                    app.updateResult.release.fullNotes = update::fullNotes(app.updateResult.release.rawNotes);
                }
                app.updateStatus = "Update available: v0.2.0";
                app.updatePanelOpen = true;
                app.updateFactsReady = true;
                app.updateFacts.writable = true;
                app.updateMethod = {update::Method::Tarball, update::Why::None};
                return;
            }
            if (demo == "updatepanel-nohash" || demo == "updatepanel-blocked")
            {
                app.updateResult = update::evaluate(
                    200, "{\"tag_name\":\"v0.2.0\",\"html_url\":\"https://github.com/example/example/releases/tag/v0.2.0\",\"body\":\"A small fix.\"}",
                    update::parseVersion("0.1.0"), false);
                app.updatePanelOpen = true;
                app.updateFactsReady = true;
                app.updateMethod = demo == "updatepanel-blocked" ? update::MethodChoice{update::Method::Unsupported, update::Why::GitDirty}
                                                                 : update::MethodChoice{update::Method::Tarball, update::Why::None};
                return;
            }
            if (demo == "stale" || demo == "ready" || demo.rfind("stories", 0) == 0) // (stories...: states of the tab with both games, no task)
                return; // Home reads them: the build out of date, Play offered
            if (demo == "gameerror")
            {
                app.gameEnded = true;
                app.gameExit = int(0xC0000005u);
                return;
            }
            app.task = std::make_unique<launcher::Task>();
            launcher::Task &t = *app.task;
            t.kind = "build";
            t.title = std::string("Building ") + core::openTitle().discName;
            const double now = ui::state.wall;
            t.stages = {{"disc", "Extracting SLUS_209.46 and the overlays from your disc", now - 900, now - 899},
                        {"recompiler", "Building the recompiler", now - 899, now - 860},
                        {"translate", "Translating MIPS to C++", now - 860, now - 770},
                        {"vu1", "Compiling VU1 microcode", now - 770, now - 766},
                        {"compile", "Compiling the game", now - 766, 0}};
            t.startTime = now - 900;
            t.done = 1180;
            t.total = 3400;
            t.eta = 1420;
            t.note = "compiling";
            for (int i = 0; i < 60; ++i)
                t.log.push_back("[build] [" + std::to_string(400 + i * 13) + "/3400] Building CXX object CMakeFiles/ps2EntryRunner.dir/generated/ps2_recomp_" +
                                std::to_string(i) + ".cpp.obj");
            if (demo == "link" || demo == "firstlink") // the ThinLTO link: timed against the last one, or not at all
            {
                t.stages.back().end = now - 62;
                t.stages.push_back({"link", "Linking and optimising the game (ThinLTO)", now - 62, 0});
                t.done = demo == "link" ? 62 : 0;
                t.total = demo == "link" ? 133 : 0;
                t.eta = demo == "link" ? 71 : -1;
                t.note = "linking";
            }
            if (demo == "errorblocked") // a download an antivirus or proxy stopped: the card that offers the manual way (no network is touched)
            {
                t.kind = "tools";
                t.title = "Installing the build tools";
                t.stages.resize(2);
                t.stages.back() = {"download_cmake", "Downloading CMake", now - 4, now};
                t.finished = true;
                t.exitCode = 1;
                t.endTime = now;
                t.errorCode = "download_failed";
                t.errorMessage = "CMake 3.21 or newer not found, and downloading it failed (<urlopen error [SSL: CERTIFICATE_VERIFY_FAILED] certificate verify failed: unable to get local issuer certificate>)";
                t.log.clear();
                t.log.push_back("[toolchain] no CMake 3.21 or newer found: downloading https://github.com/Kitware/CMake/releases/download/v4.4.5/cmake-4.4.5-windows-x86_64.zip");
                const launcher::offline::Failure f = launcher::offline::classify(t.errorCode, t.errorMessage, "");
                t.manualBlocked = f.blocked;
                t.manualEntry = f.entry;
            }
            if (demo == "error" || demo == "errorlog") // errorlog: the task has its log file, as a real one does (screenshots)
            {
                if (demo == "errorlog")
                {
                    t.logFile = std::make_shared<launcher::tasklog::Log>();
                    t.logFile->open(app.taskLogsFolder(), "android_pack", t.title, "python3 -I ~/game/tools/android.py pack --progress json", {"SA_PROGRESS"}, "");
                    t.logFile->line("[android] compiling the game with the NDK");
                    t.logFile->line("LLVM ERROR: IO failure on output stream: no space on device");
                    t.logFile->end(1, 900, "failed (disk_full): building ps2EntryRunner failed");
                }
                t.finished = true;
                t.exitCode = 1;
                t.endTime = now;
                t.stages.back().end = now;
                t.errorCode = "disk_full";
                t.errorMessage = "building ps2EntryRunner failed";
                t.errorLog = "build/build.log";
                t.log.push_back("LLVM ERROR: IO failure on output stream: no space on device");
            }
            if (demo == "done")
            {
                t.finished = true;
                t.exitCode = 0;
                t.endTime = now;
                t.stages.back().end = now;
                t.done = t.total;
            }
        }

        Mode decideMode(const App &app)
        {
            if (g_forcedMode >= 0)
                return Mode(g_forcedMode);
            if (app.task && takesOver(*app.task))
                return Mode::Task;
            if (shell.setupOpen)
                return Mode::Setup;
            if (app.partTab)
                return Mode::Home; // the part's own page says what is missing
            if (!app.disc.ok)
                return Mode::Setup;
            if (!launcher::caps().hasSetupPipeline)
                return Mode::Home; // the disc is the only step there is
            if (!app.doctorDone || app.doctorFailed())
                return Mode::Home; // Home says it is checking, or why it couldn't
            const std::string next = app.next();
            if (next == "tools" || cpuUnsupported(app))
                return Mode::Setup;
            if (next == "build" && !app.doctor["build"]["built"].boolean())
                return Mode::Setup; // the first build is the last setup step; an update is Home's
            return Mode::Home;
        }

        void drawMode(Mode mode, Rect content)
        {
            switch (mode)
            {
            case Mode::Setup: drawSetup(content); break;
            case Mode::Home: drawHome(content); break;
            case Mode::Task: drawTask(content); break;
            }
        }

        void keyboard(App &app)
        {
            const platform::Input &in = platform::input;
            if (in.key(platform::kKeyEscape))
            {
                if (shell.dialog != Dialog::None)
                    shell.dialog = Dialog::None;
                else if (shell.sheet == Sheet::Multiplayer && multiplayerBack())
                    ;
                else if (shell.sheet == Sheet::Library && launcher::phone::libraryHost())
                    launcher::phone::appHooks()->libraryCommand("exit");
                else if (shell.sheet != Sheet::None)
                    shell.sheet = sheetBehind(shell.sheet);
                else if (const auto *host = launcher::phone::appHooks(); host && host->returnToLibrary)
                    host->returnToLibrary(false);
                else if (shell.setupOpen && shell.mode == Mode::Setup)
                    shell.setupOpen = false;
                else if (recomp_play::active && !app.gameRunning && shell.mode == Mode::Home) // a gamepad's way back to RecompLauncher
                    requestQuit(app);
            }
            if (in.key(platform::kKeyF1) && launcher::caps().hasReport)
                openSheet(shell.sheet == Sheet::Logs ? Sheet::None : Sheet::Logs);
            if (in.ctrl && in.key('L') && app.task)
                shell.showLog = !shell.showLog;
            if (in.key(platform::kKeyF12) && in.ctrl && in.shift)
                g_forcedMode = -1;
        }
    }

    // ---- readings ------------------------------------------------------------------------------------------------

    bool cpuUnsupported(const App &app)
    {
        const launcher::Json &cpu = app.doctor["cpu"];
        return cpu.isObject() && !cpu["ok"].boolean();
    }

    namespace
    {
        // while the cached answer shows, only "fine" is believed; anything else is still being checked
        ui::Status believed(const App &app, ui::Status s)
        {
            return app.doctorCached && s != ui::Status::Good ? ui::Status::Checking : s;
        }
    }

    ui::Status folderStatus(const App &app)
    {
        if (!app.doctorDone)
            return ui::Status::Checking;
        if (app.doctorFailed())
            return ui::Status::Warning;
        return believed(app, hasWarnings(app) ? ui::Status::Warning : ui::Status::Good);
    }

    ui::Status discStatus(const App &app)
    {
        if (app.discChecked && app.disc.ok)
            return ui::Status::Good;
        return app.discChecked ? ui::Status::Failed : ui::Status::Missing;
    }

    ui::Status toolsStatus(const App &app)
    {
        if (!app.doctorDone)
            return ui::Status::Checking;
        if (app.doctorFailed())
            return ui::Status::Warning;
        const launcher::Json &d = app.doctor;
        ui::Status s = ui::Status::Good;
        if (cpuUnsupported(app))
            s = ui::Status::Failed;
        else if (!d["compiler"]["ok"].boolean() || !d["downloads"]["ok"].boolean())
            s = d["build"]["current"].boolean() ? ui::Status::Warning : ui::Status::Missing;
        else if (!d["memory"]["ok"].boolean())
            s = ui::Status::Warning;
        if (app.busy() && app.task->kind == "tools")
            s = ui::Status::Running;
        return believed(app, s);
    }

    ui::Status gameStatus(const App &app)
    {
        if (app.busy() && app.task->kind == "build")
            return ui::Status::Running;
        if (!app.doctorDone)
            return ui::Status::Checking;
        if (app.doctorFailed())
            return ui::Status::Warning;
        const launcher::Json &b = app.doctor["build"];
        return believed(app, b["current"].boolean() ? ui::Status::Good : b["built"].boolean() ? ui::Status::Warning : ui::Status::Missing);
    }

    ui::Status stepStatus(const App &app, int step)
    {
        switch (step)
        {
        case kStepFolder: return folderStatus(app);
        case kStepDisc: return discStatus(app);
        case kStepTools: return toolsStatus(app);
        default: return gameStatus(app);
        }
    }

    std::string folderLine(const App &app)
    {
        if (!app.doctorDone || app.doctorCached)
            return tr("Checking");
        if (app.doctorFailed())
            return tr("Couldn't check");
        const size_t n = actionableWarnings(app);
        if (n)
            return trn("{0} thing to check", "{0} things to check", long(n));
        return trf("{0} free", {gigabytes(app.doctor["folder"]["free_bytes"].num())});
    }

    std::string discLine(const App &app)
    {
        if (!app.discChecked)
            return tr("Not chosen yet");
        if (app.disc.ok)
            return trf("USA {0}, verified", {core::openTitle().version});
        return tr(app.disc.code == "not_found" ? "File not found" : app.disc.code == "not_iso" ? "Not a disc image"
                  : app.disc.code == "elf_only"  ? "You need the .iso"
                                                 : "Not the right disc");
    }

    std::string toolsLine(const App &app)
    {
        if (app.busy() && app.task->kind == "tools")
            return tr("Installing");
        if (!app.doctorDone || app.doctorCached)
            return tr("Checking");
        if (app.doctorFailed())
            return tr("Couldn't check");
        if (cpuUnsupported(app))
            return tr("Processor too old");
        if (!app.doctor["compiler"]["ok"].boolean())
            return tr("Needs installing");
        return tr("Ready");
    }

    std::string gameLine(const App &app)
    {
        if (app.busy() && app.task->kind == "build")
            return tr("Building");
        if (!app.doctorDone || app.doctorCached)
            return tr("Checking");
        if (app.doctorFailed())
            return tr("Couldn't check");
        const launcher::Json &b = app.doctor["build"];
        if (b["current"].boolean())
            return tr("Built, up to date");
        return tr(b["built"].boolean() ? "Needs an update" : "Not built yet");
    }

    std::string stepLine(const App &app, int step)
    {
        switch (step)
        {
        case kStepFolder: return folderLine(app);
        case kStepDisc: return discLine(app);
        case kStepTools: return toolsLine(app);
        default: return gameLine(app);
        }
    }

    const char *stepName(int step)
    {
        static const char *names[] = {TR_NOOP("Disc"), TR_NOOP("Folder"), TR_NOOP("Build tools"), TR_NOOP("Game")};
        return tr(names[std::clamp(step, 0, 3)]).c_str();
    }

    bool takesOver(const launcher::Task &t)
    {
        // the quiet ones (lists, a backup, a report, mods) show in their sheets; a failed build or install takes the window
        const bool quiet = t.kind == "backup_list" || t.kind == "backup" || t.kind == "report" || t.kind.rfind("mods", 0) == 0 ||
                           t.kind == "rip_list" || t.kind.rfind("build_dir", 0) == 0 || t.kind == "phone_status" ||
                           t.kind == "home_plan" || t.kind == "home_set" || t.kind == "phone_copy" || t.kind == "bugreport" ||
                           t.kind == "ios_status" || t.kind == "ios_devices" || t.kind == "clean_build" || t.kind == "packs" ||
                           t.kind == "game_backup" || t.kind == "game_restore"; // packs: a game part's (model/game_part.h)
        return t.kind == "build" || t.kind == "tools" || t.kind == "self_update" || t.kind == "rip" || t.kind == "restore" || t.kind == "android_apk" ||
               t.kind == "android_pack" || t.kind == "android_sdk" || t.kind == "android_setup" || t.kind == "android_licences" ||
               t.kind == "android_release" || t.kind == "android_key" || t.kind == "home_migrate" || t.kind == "home_disc" || t.kind == "disc_shrink" || t.kind == "phone_log" ||
               t.kind == "phone_install" || t.kind == "ios_build" || t.kind == "ios_file" || t.kind == "ios_disc" || t.kind == "ios_install" ||
               t.kind == "ios_run" || t.kind == "ios_log" ||
               (!quiet && t.finished && !t.ok() && !t.cancelled);
    }

    std::string duration(double seconds)
    {
        const int s = std::max(0, int(seconds));
        char a[16], b[16];
        if (s >= 3600)
        {
            std::snprintf(a, sizeof(a), "%d", s / 3600);
            std::snprintf(b, sizeof(b), "%02d", s / 60 % 60);
            return trf("{0}h {1}m", {a, b});
        }
        if (s >= 60)
        {
            std::snprintf(a, sizeof(a), "%d", s / 60);
            std::snprintf(b, sizeof(b), "%02d", s % 60);
            return trf("{0}m {1}s", {a, b});
        }
        std::snprintf(a, sizeof(a), "%d", s);
        return trf("{0}s", {a});
    }

    std::string gigabytes(double bytes)
    {
        char text[32];
        const double gb = bytes / double(1ull << 30);
        std::snprintf(text, sizeof(text), gb < 10 ? "%.1f" : "%.0f", gb);
        return trf("{0} GB", {text});
    }

    std::string buildSummary(const App &app)
    {
        const launcher::Json &info = app.doctor["build"]["info"];
        std::string out;
        if (const double t = info["time"].num(); t > 0)
        {
            const double ago = double(std::time(nullptr)) - t;
            const int days = int(ago / 86400);
            out = ago < 120 ? tr("Built just now")
                  : ago < 3600 ? trn("Built {0} minute ago", "Built {0} minutes ago", long(ago / 60))
                  : ago < 86400 ? trn("Built {0} hour ago", "Built {0} hours ago", long(ago / 3600))
                  : days == 1 ? tr("Built yesterday") : trn("Built {0} day ago", "Built {0} days ago", days);
        }
        // how it was optimised, and for which processor, says nothing to a player (they are in the report); only a developer's quick build is worth a word
        if (const std::string opt = info["opt"].str(); opt == "none" || opt.rfind("quick build", 0) == 0)
            out += (out.empty() ? "" : "  \xC2\xB7  ") + std::string(tr("Quick build"));
        return out;
    }

    // the launcher's own setting, off until the player turns it on
    bool reduceMotion(const App &app) { return app.settings.reduceMotion; }

    bool darkTheme(const App &app)
    {
        if (app.settings.theme == "light" || app.settings.theme == "dark")
            return app.settings.theme == "dark";
        return platform::window.darkMode;
    }

    bool canPlay(const App &app) { return app.next() == "play" && !app.doctorCached && !app.gameRunning; }

    // ---- actions -------------------------------------------------------------------------------------------------

    void chooseIso()
    {
        shell.pending = [] {
            fs::path picked;
            if (platform::openFileDialog(picked, trf("Choose your {0} disc (PS2, USA, {1})", {core::openTitle().discName, core::openTitle().version}).c_str(),
                                         {{tr("PS2 disc image (*.iso, *.chd)").c_str(), "*.iso;*.chd"}, {tr("All files").c_str(), "*"}}))
            {
                shell.app->chooseDisc(picked);
                if (!shell.app->disc.ok)
                    openSetup(kStepDisc);
                else if (launcher::caps().hasPackImport && !shell.app->packStatus.ready())
                    openSetup(kStepPack); // a phone: the game pack is the step after the disc
            }
        };
    }

    void chooseBuildDir(const fs::path &start)
    {
        shell.pending = [start] {
            fs::path picked;
            if (platform::openFolderDialog(picked, tr("Choose where to build the game").c_str(), start))
            {
                shell.app->startBuildDirCheck(picked);
                shell.awaitingBuildDir = true;
            }
        };
    }

    void chooseRipTarget()
    {
        shell.pending = [] {
            fs::path picked;
            const fs::path suggested = launcher::knownFolder(launcher::Folder::Documents) / core::openTitle().isoFileName;
            if (platform::saveFileDialog(picked, tr("Save the disc image as").c_str(), suggested, {{tr("Disc image (*.iso)").c_str(), "*.iso"}}, "iso"))
                shell.app->startRip(shell.ripDrive, picked);
        };
    }

    // a mod to install (mods.py install): the game's installer's rules, into the folder the game reads
    std::vector<platform::FileType> modTypes()
    {
        return {{tr("Mods (*.zip, *.7z, *.rar, *.dff, *.txd, *.ide, *.dat, *.cfg, *.ifp, *.col, *.lua)").c_str(),
                 "*.zip;*.7z;*.rar;*.dff;*.txd;*.ide;*.ipl;*.dat;*.cfg;*.ifp;*.col;*.lua"},
                {tr("All files").c_str(), "*"}};
    }

    void installMod(const fs::path &path)
    {
        if (launcher::gamePart().installMods(*shell.app, {path})) // [bully] a file of the game's own (a drop goes the same way)
            return;
        shell.app->startModsCommand({"install", launcher::pathText(path)}, trf("Installing {0}", {launcher::pathText(path.filename())}));
    }

    void installMods(const std::vector<fs::path> &paths)
    {
        if (paths.empty() || launcher::gamePart().installMods(*shell.app, paths))
            return;
        if (paths.size() == 1)
            return installMod(paths[0]);
        std::vector<std::string> args = {"install"};
        for (const fs::path &p : paths)
            args.push_back(launcher::pathText(p));
        shell.app->startModsCommand(args, trf("Installing {0} mods", {std::to_string(paths.size())}));
    }

    void chooseModFile()
    {
        // a screenshot run never opens a file panel: SA_LAUNCHER_PICK_FILE is the pick (tools/launcher_mods_touch_check.py)
        if (shell.options.screenshot)
        {
            if (const fs::path picked = launcher::pathFrom(sa_env::strOr("SA_LAUNCHER_PICK_FILE")); !picked.empty())
                installMod(picked);
            return;
        }
        shell.pending = [] {
            fs::path picked;
            if (platform::openFileDialog(picked, tr("Install a mod: choose a .zip or a mod file").c_str(), modTypes()))
                installMod(picked);
        };
    }

    void chooseModFolder()
    {
        shell.pending = [] {
            fs::path picked;
            if (platform::openFolderDialog(picked, tr("Install a mod: choose its folder").c_str(),
                                           launcher::knownFolder(launcher::Folder::Downloads)))
                installMod(picked);
        };
    }

    void play(App &app, const launcher::netplay::Start *net, int slot, bool automatic)
    {
        const auto &device = launcher::phone::deviceState();
        if (!shell.chipWarned && !app.gameRunning &&
            (device.level == 3 || device.unknown || (app.settings.chipWarning && device.untested)))
        {
            shell.playNet = net ? std::optional(*net) : std::nullopt;
            shell.playSlot = slot;
            shell.playAutomatic = automatic;
            openDialog(Dialog::ChipNotTested); // before every start, until "Don't show this again" (Settings > Device has the switch)
            return;
        }
        if (!automatic && launcher::gamePart().beforePlay(app, slot, net)) // something of the game's own runs first, and then plays
        {
            if (net && shell.sheet == Sheet::Multiplayer)
                shell.sheet = Sheet::None; // Home shows what runs
            return;
        }
        if (const int fix = app.missingFix().second; fix > app.settings.playedWithoutFix && !app.gameRunning)
        {
            shell.playNet = net ? std::optional(*net) : std::nullopt;
            shell.playSlot = slot;
            shell.playAutomatic = automatic;
            openDialog(Dialog::MakeAgain); // once: "Play anyway" is remembered
            return;
        }
        shell.chipWarned = false;
        shell.setupOpen = false;
        shell.pinnedStep = -1;
        app.dismissTask();
        std::string error;
        gamewindow::offerLink(app);
        if (!app.play(error, net, slot))
        {
            gamewindow::notPlayed(app, error);
            toast(error, theme::kRed);
            return;
        }
        shell.gameErrorDismissed = false;
        if (shell.options.screenshot)
            return;
        gamewindow::stepAside(app);
    }

    // a sheet the caps leave out cannot be opened (a key, a link, --screen)
    bool sheetAvailable(Sheet sheet)
    {
        const launcher::Caps &c = launcher::caps();
        switch (sheet)
        {
        case Sheet::Saves: return c.hasBackup;
        case Sheet::Logs: return c.hasReport;
        case Sheet::Report: return c.hasReportPanel;
        case Sheet::Media: return c.hasMedia;
        case Sheet::Mods: return c.hasModsPage;
        case Sheet::Mobile: return c.hasPhoneInstall;
        case Sheet::Folder: return c.hasDataHome;
        case Sheet::LibraryLinks: return c.runsTools;
        case Sheet::GameSettings: return c.runsTools && core::kGame.settingsDump; // phones cannot ask the game executable for its settings
        case Sheet::Achievements: return c.hasAchievements && core::achievementsHashOf(core::openTitle()) && !(shell.app && shell.app->partTab); // as Multiplayer
        case Sheet::GameLanguage: return c.hasGamePages;
        case Sheet::Multiplayer: return c.hasMultiplayer && !(shell.app && shell.app->partTab); // never on the game part's own tab
        case Sheet::GameKeys: return c.hasGamePages && !c.touchFirst; // F keys: a computer's keyboard
        default: return true;
        }
    }

    void openSheet(Sheet sheet)
    {
        if (const auto *host = launcher::phone::appHooks(); sheet == Sheet::LibraryAccount && host && host->libraryAccount)
        {
            host->libraryAccount();
            return;
        }
        if (const auto *host = launcher::phone::appHooks();
            (sheet == Sheet::Library || sheet == Sheet::LibraryOptions) && host && host->returnToLibrary)
        {
            host->returnToLibrary(sheet == Sheet::LibraryOptions);
            return;
        }
        if (!sheetAvailable(sheet))
            sheet = Sheet::None;
        if ((sa_env::isNonEmpty("DT_BOOTSTRAP") || launcher::phone::libraryHost()) && !libraryPage(sheet))
            sheet = Sheet::Library;
        const auto from = shell.sheet;
        if (sheet == Sheet::Settings && from != Sheet::Settings && from != Sheet::LibraryOptions &&
            from != Sheet::GameSettings && from != Sheet::GameLanguage && from != Sheet::Licences)
            shell.manageParent = from == Sheet::LibraryDetail ? from : Sheet::None;
        shell.sheet = sheet;
        if (sheet == Sheet::Saves)
            shell.backupsAsked = false; // the list again
        if (sheet == Sheet::Multiplayer)
            multiplayerOpened(*shell.app);
        if (sheet == Sheet::Mods)
            shell.modsAsked = false; // the list again
        if (sheet == Sheet::Achievements && core::openTitle().achievementsHash)
            achievementsTitle(*shell.app); // the player may have chosen another data folder
    }

    void openDialog(Dialog dialog) { shell.dialog = dialog; }

    void openSetup(int step)
    {
        shell.setupOpen = true;
        shell.pinnedStep = step;
        if (step < 0)
            shell.walkStep = -1; // opened again: from the first step
        shell.sheet = Sheet::None;
    }

    void toast(const std::string &text, Color color)
    {
        shell.toasts.push_back({text, ui::state.wall, color ? color : theme::kTeal});
        if (shell.toasts.size() > 3)
            shell.toasts.erase(shell.toasts.begin());
    }

    // ---- layout helpers ------------------------------------------------------------------------------------------

    float reveal(double since, int index)
    {
        if (ui::state.motion <= 0)
            return 1;
        const float t = float((ui::state.time - since - index * 0.04) / 0.45);
        if (t < 1)
            ui::keepAnimating();
        return core::easeOutCubic(t);
    }

    void pushReveal(double since, int index, float distance)
    {
        const float e = reveal(since, index);
        render::pushOpacity(e);
        render::pushOffset(0, std::round((1 - e) * px(distance)));
    }

    void popReveal()
    {
        render::popOffset();
        render::popOpacity();
    }

    float header(Rect r, std::string_view eyebrowText, Color eyebrowColor, std::string_view title, std::string_view description)
    {
        float y = r.y;
        if (!eyebrowText.empty())
        {
            ui::eyebrow(r.x, y, eyebrowColor, eyebrowText);
            y += px(22);
        }
        const float ts = px(theme::kTitle);
        const render::FontMetrics m = render::metrics(render::kFontSemibold, ts);
        // (a phone's narrow column cuts a long title with an ellipsis rather than at the screen's edge)
        const std::string shown = theme::touchFirst ? render::ellipsize(render::kFontSemibold, ts, title, r.w) : std::string(title);
        render::drawText(render::kFontSemibold, ts, r.x - px(1), y + m.ascent, theme::kText, shown);
        y += m.ascent + m.descent + px(8);
        if (!description.empty())
            y += ui::paragraph(render::kFontBody, px(theme::bodyText()), {r.x, y, std::min(r.w, px(620)), 0}, theme::kDim, description) + px(4);
        return y + px(18);
    }

    float row(Rect r, std::string_view name, std::string_view value, Color valueColor)
    {
        const float nameW = px(130);
        // (a longer language: the name takes a second line rather than being cut with an ellipsis)
        const bool fits = render::measure(render::kFontBody, px(theme::smallText()), name) <= nameW - px(6);
        const float nameH = fits ? px(24)
                                 : ui::paragraph(render::kFontBody, px(theme::smallText()), {r.x, r.y + px(3), nameW - px(6), 0}, theme::kFaint, name, 1.25f) + px(6);
        if (fits)
            ui::label(render::kFontBody, px(theme::smallText()), {r.x, r.y, nameW, px(24)}, theme::kFaint, name);
        const float h = std::max(nameH, ui::paragraphHeight(render::kFontBody, px(theme::bodyText()), r.w - nameW, value, 1.4f));
        ui::paragraph(render::kFontBody, px(theme::bodyText()), {r.x + nameW, r.y + px(1), r.w - nameW, 0},
                      valueColor ? valueColor : theme::kText, value, 1.4f);
        return h + px(6);
    }

    float windowScale() { return ui::state.scale; }

    float interfaceScale(const App &app)
    {
        const float dpi = std::max(platform::window.dpiScale, 0.01f);
        const float w = float(platform::window.width) / dpi, h = float(platform::window.height) / dpi;
        // a large size stops growing where the layout would no longer fit the window
        const bool touch = launcher::caps().touchFirst;
        const float fits = w > 0 && h > 0 ? std::min(w / (touch ? 300.0f : 760.0f), h / (touch ? 250.0f : 460.0f)) : 10.0f;
        const float want = theme::kDensity * float(app.settings.uiSize) / 100.0f;
        theme::factor = std::min(want, std::max(fits, theme::kDensity));
        return dpi * theme::factor;
    }

    // ---- the frame -----------------------------------------------------------------------------------------------

    void init(App &app, const Options &options)
    {
        shell = Shell();
        shell.app = &app;
        shell.options = options;
        achievementsTitle(app, launcher::phone::libraryHost() || sa_env::isNonEmpty("DT_BOOTSTRAP"));
        if (!options.demo.empty())
            demoTask(app, options.demo);
        if (!options.screen.empty())
            show(app, options.screen);
        shell.mode = decideMode(app);
        shell.previousMode = shell.mode;
        shell.modeSince = ui::state.time;
        shell.stepSince = ui::state.time;
    }

    void show(App &app, const std::string &screen)
    {
        const size_t colon = screen.find(':');
        const std::string kind = screen.substr(0, colon), which = colon == std::string::npos ? "" : screen.substr(colon + 1);
        if (kind == "setup")
        {
            static const char *steps[] = {"disc", "folder", "tools", "game", "pack"};
            int step = -1;
            for (int i = 0; i < 5; ++i)
                if (which == steps[i])
                    step = i;
            openSetup(step);
            g_forcedMode = int(Mode::Setup);
        }
        else if (kind == "home")
        {
            shell.setupOpen = false;
            g_forcedMode = int(Mode::Home);
        }
        else if (kind == "task")
        {
            if (!app.task)
                demoTask(app, "running");
            g_forcedMode = int(Mode::Task);
        }
        else if (kind == "sheet" && which.rfind("report", 0) == 0)
        {
            reportDemo(which.size() > 7 ? which.substr(7) : ""); // report, report-made, report-notes, report-ticked
            openSheet(Sheet::Report);
        }
        else if (kind == "sheet" && which.rfind("offline", 0) == 0)
        {
            offlineDemo(which.size() > 8 ? which.substr(8) : ""); // offline, offline-blocked, offline-phone
            openSheet(Sheet::Offline);
        }
        else if (kind == "sheet" && which.rfind("achievements", 0) == 0)
        {
            if (which.size() > 13) // achievements-signedout, -signedin, -signedin300, -again, -off, -failure ...: canned, nothing sent; plain "achievements" is the live page
                achievementsDemo(which.substr(13));
            openSheet(Sheet::Achievements);
        }
        else if (kind == "sheet" && which.rfind("media", 0) == 0)
        {
            mediaDemo(which.size() > 6 ? which.substr(6) : "");
            openSheet(Sheet::Media);
        }
        else if (kind == "sheet" && which.rfind("multiplayer", 0) == 0)
        {
            multiplayerDemo(app, which.size() > 12 ? which.substr(12) : ""); // the first question, -where, -agree, -host, -online, -join, -pasted, ...: made-up addresses
            g_forcedMode = int(Mode::Home);
        }
        else if (kind == "sheet")
            openSheet(which == "library" ? Sheet::Library : which == "launcher" ? Sheet::LibraryOptions
                      : which == "about" ? Sheet::LibraryAbout : which == "links" ? Sheet::LibraryLinks
                      : which == "library-licences" ? Sheet::LibraryLicences
                      : which == "account" ? Sheet::LibraryAccount : which == "appearance" ? Sheet::LibraryAppearance
                      : which == "import" ? Sheet::LibraryImport
                      : which == "covers" ? Sheet::LibraryCovers
                      : which == "sources" ? Sheet::LibrarySources
                      : which == "request" ? Sheet::LibraryRequest : which == "saves" ? Sheet::Saves : which == "settings" ? Sheet::Settings
                      : which == "language"                ? Sheet::Language
                      : which == "gamelanguage"            ? Sheet::GameLanguage
                      : which == "gamekeys"                ? Sheet::GameKeys
                      : which == "logs" || which == "help" ? Sheet::Logs
                      : which == "gamesettings"            ? Sheet::GameSettings
                      : which == "mods"                    ? Sheet::Mods
                      : which == "media"                   ? Sheet::Media
                      : which == "licences" || which == "licences-others" ? (licencesDemo(which == "licences-others"), Sheet::Licences)
                      : which == "android" || which == "mobile" ? Sheet::Mobile
                                                           : Sheet::Folder);
        else if (kind == "mods")
        {
            openSheet(Sheet::Mods);
            showModsSection(which);
        }
        else if (kind == "gamesettings") // gamesettings:world
            showGameSettingsGroup(which), openSheet(Sheet::GameSettings);
        else if (kind == "dialog")
        {
            if (which == "restore")
                shell.restoreName = "saves-20261121-210412";
            if (which == "cancel" && !app.task)
                demoTask(app, "running");
            if (which == "report") // a made report, as report.py answers (screenshots)
            {
                bool ok = false;
                app.reportResult = launcher::Json::parse(
                    "{\"path\": \"~/Library/Application Support/GTASARecompiled/reports/report-20261122-170102.zip\", \"size\": 2831155, \"files\": 14, \"with_saves\": false, \"in_it\": [\"the newest crash / freeze report or bug capture (crash.txt, log.txt, state.txt, its frames)\", \"the newest run logs of the game (settings that differ from the defaults, environment, plugins, mods, the last run's end)\", \"sa.ini (without the disc's path) and launcher.ini\", \"the game's output as the launcher started it (first and last lines)\", \"the build's logs, the newest performance CSV, the checks and the computer\"], \"not_in_it\": [\"your disc image, its executable or any file from it\", \"the recompiled code and the game binary\", \"mod files themselves\", \"your memory card (saves), unless you chose to include it\", \"your user name and home folder (replaced by <user> and ~ in every text)\"]}", &ok);
            }
            if (which == "crashed")
                app.abnormalReason = "The game crashed (report crash-20261122-170044)";
            if (which == "deleteiso" && app.shrunkIso.empty())
                app.shrunkIso = app.paths.disc / "sa.iso"; // a made-up name for the picture
            if (which == "clean" && app.buildFilesBytes <= 0)
                app.buildFilesBytes = 1700ll << 20; // a made-up size for the picture
            if (which == "restoregame")
                shell.restoreFile = "GTA-compiled-game-0.1.3-macOS-20261225.zip", shell.restoreTitles = {&core::openTitle()}; // a made-up name for the picture
            openDialog(which == "restoregame" ? Dialog::RestoreGame : which == "clean" ? Dialog::CleanBuild : which == "restore" ? Dialog::Restore : which == "quit" ? Dialog::Quit : which == "report" ? Dialog::Report
                       : which == "crashed" ? Dialog::Crashed : which == "again" ? Dialog::MakeAgain : which == "chip" ? Dialog::ChipNotTested : which == "shrink" ? Dialog::ShrinkDisc : which == "deleteiso" ? Dialog::DeleteIso : Dialog::CancelTask);
        }
        else if (kind == "gallery")
            g_forcedMode = 100;
    }

    void requestQuit(App &app)
    {
        if (app.busy() && takesOver(*app.task))
            openDialog(Dialog::Quit);
        else
            shell.quitNow = true;
    }

    bool closing() { return shell.quitNow; }

    namespace
    {
        std::string achievementsState()
        {
            namespace la = launcher::achievements;
            const la::View v = la::accountView();
            return std::string(" ach=") + (v.ready ? core::ach::accountStateName(v.state) : "starting") + " fail=" + core::ach::failureName(v.failure) +
                   " list=" + std::to_string(la::catalogList().entries.size()) + " listfail=" + core::ach::failureName(la::listFailure()) +
                   " sent=" + std::to_string(la::requestsSent());
        }
    }

    std::string state()
    {
        const char *sheet = "other";
        switch (shell.sheet)
        {
        case Sheet::None: sheet = "none"; break;
        case Sheet::Library: sheet = "library"; break;
        case Sheet::LibraryOptions: sheet = "launcher"; break;
        case Sheet::LibraryAbout: sheet = "about"; break;
        case Sheet::LibraryLicences: sheet = "library-licences"; break;
        case Sheet::LibraryLinks: sheet = "links"; break;
        case Sheet::LibraryAccount: sheet = "account"; break;
        case Sheet::LibraryAppearance: sheet = "appearance"; break;
        case Sheet::LibraryImport: sheet = "import"; break;
        case Sheet::LibraryCovers: sheet = "covers"; break;
        case Sheet::LibrarySources: sheet = "sources"; break;
        case Sheet::LibraryDetail: sheet = "detail"; break;
        case Sheet::LibraryRequest: sheet = "request"; break;
        case Sheet::Saves: sheet = "saves"; break;
        case Sheet::Settings: sheet = "settings"; break;
        case Sheet::Language: sheet = "language"; break;
        case Sheet::GameLanguage: sheet = "gamelanguage"; break;
        case Sheet::GameKeys: sheet = "gamekeys"; break;
        case Sheet::Multiplayer: sheet = "multiplayer"; break;
        case Sheet::Logs: sheet = "logs"; break;
        case Sheet::Mods: sheet = "mods"; break;
        case Sheet::Mobile: sheet = "mobile"; break;
        case Sheet::Media: sheet = "media"; break;
        case Sheet::Offline: sheet = "offline"; break;
        case Sheet::Licences: sheet = "licences"; break;
        case Sheet::Achievements: sheet = "achievements"; break;
        case Sheet::GameSettings: sheet = "gamesettings"; break;
        default: break;
        }
        const char *mode = shell.mode == Mode::Setup ? "setup" : shell.mode == Mode::Home ? "home" : "task";
        const Shell::Outcome &o = shell.outcome;
        return std::string("sheet=") + sheet + " mode=" + mode + " page=" + std::to_string(shell.pagePos) + " outcome=" +
               (!o.valid ? "none" : o.ok ? "ok" : o.cancelled ? "stopped" : "fail") + " kind=" + (o.valid ? o.kind : "-") +
               " built=" + (shell.app && shell.app->iosBuilt ? "1" : "0") + " busy=" + (shell.app && shell.app->task ? shell.app->task->kind : "-") +
               achievementsState(); // " ach=signed-in fail=none list=300 sent=3" (no name, no secret)
    }

    void runPending()
    {
        if (!shell.pending)
            return;
        auto pending = std::move(shell.pending);
        shell.pending = nullptr;
        pending();
    }

    Color clearColor() { return theme::kNight; }

    void frame(App &app)
    {
        shell.app = &app;
        pollLauncherCheck(app);
        const platform::Input &in = platform::input;
        const Rect window{0, 0, float(platform::window.width), float(platform::window.height)};
        // the launcher's own setting decides, both ways (Windows' "Animate controls and elements inside windows" is
        // off on many PCs tuned for speed - it only gives the starting value)
        ui::state.motion = reduceMotion(app) ? 0.0f : 1.0f;
        theme::touchFirst = launcher::caps().touchFirst; // the layout for a finger, from the caps (never from a platform macro)

        // light or dark: the whole palette crossfades (a quarter of a second), the window's frame switches with it
        const bool dark = darkTheme(app);
        if (g_dark < 0)
            g_dark = dark ? 1.0f : 0.0f;
        ui::animate(g_dark, dark ? 1.0f : 0.0f, 14);
        if (const core::Face face = core::openTitle().face; face != theme::faceNow) // another title's tab: its colours the same way
        {
            theme::faceWas = theme::faceNow;
            theme::faceNow = face;
            theme::faceMix = ui::state.motion > 0 ? 0.0f : 1.0f;
        }
        ui::animate(theme::faceMix, 1.0f, 9);
        theme::apply(g_dark);
        const auto colors = libraryColors(app.settings.libraryPalette);
        auto &palette = theme::current;
        const auto text = core::mix(core::rgb(0x101d32), core::rgb(0xf3f7ff), g_dark);
        palette.night = colors.top;
        palette.base = core::mix(colors.top, colors.surface, .32f);
        palette.surface = colors.surface;
        palette.surfaceHi = core::mix(colors.surface, text, .07f);
        palette.surfaceTop = core::mix(colors.surface, text, .12f);
        palette.text = text;
        palette.dim = core::mix(colors.surface, text, .78f);
        palette.faint = core::mix(colors.surface, text, .64f);
        palette.pink = colors.accent;
        palette.pinkHi = core::mix(colors.accent, text, .16f);
        palette.onPink = core::mix(core::rgb(0xffffff), core::rgb(0x07182b), g_dark);
        palette.teal = colors.accent;
        palette.second = palette.surfaceHi;
        palette.secondHi = palette.surfaceTop;
        palette.secondLine = core::mix(colors.surface, colors.accent, .38f);
        palette.secondText = text;
        palette.logFill = colors.top;
        palette.well = colors.surface;
        palette.wellBottom = palette.base;
        palette.wellGlow = core::mix(colors.surface, colors.accent, .12f);
        palette.wellGlowBottom = core::mix(colors.surface, colors.accent, .24f);
        launcher::gamePart().update(app);
        // another tab (App::selectTitle): its own state, its page from the start
        {
            static std::string shownTab;
            const std::string tab = app.partTab ? "#part" : app.gameId;
            // The library account is independent of every game's eligibility switch and unlock list.
            static bool libraryAccount = false;
            const bool account = launcher::phone::libraryHost() || sa_env::isNonEmpty("DT_BOOTSTRAP") ||
                                 shell.sheet == Sheet::LibraryAccount || shell.sheet == Sheet::LibraryOptions;
            if (tab != shownTab || account != libraryAccount)
            {
                libraryAccount = account;
                achievementsTitle(app, account);
            }
            if (tab != shownTab && !shownTab.empty())
            {
                shell.backupsAsked = shell.modsAsked = false;
                shell.setupOpen = std::exchange(shell.setupStays, false);
                shell.pinnedStep = shell.setupOpen ? kStepDisc : -1;
                shell.walkStep = -1;
                shell.gameErrorDismissed = shell.showDrives = shell.shrinkChecked = false;
                shell.exportSave.clear();
                multiplayerTitleChanged(app);
                if (shell.mode != Mode::Task)
                {
                    shell.previousMode = shell.mode = decideMode(app);
                    shell.modeSince = shell.stepSince = ui::state.time;
                }
            }
            shownTab = tab;
        }
        platform::setDarkFrame(dark);

        // files dropped on the window: on the Mods sheet a mod to install, anywhere else a disc
        for (const fs::path &file : in.dropped)
        {
            if (shell.sheet == Sheet::Mods)
            {
                if (!app.takes())
                    toast(trf("Wait for \"{0}\" to finish, then drop the mods again.", {app.task->title}), theme::kAmber);
                else if (modsShowsPacks())
                {
                    if (!launcher::gamePart().installMods(app, in.dropped)) // [bully] a file of the game's own first
                        modpacks::dropped(in.dropped);
                } // the Mod packs page: the drop is the file of the pack's step 2, nothing installs yet
                else
                    installMods(in.dropped); // every file of the drop, one command
                break;
            }
            app.chooseDisc(file);
            if (app.partTab)
                break; // the part has said what it did with it
            if (!app.disc.ok)
                openSetup(kStepDisc);
            else
                toast(trf("Disc verified: {0}", {launcher::pathText(file.filename())}));
            break;
        }
        // the model's messages become toasts
        if (!app.toast.empty() && (app.toast != shell.lastToast || app.toastTime != shell.lastToastTime))
        {
            shell.lastToast = app.toast;
            shell.lastToastTime = app.toastTime;
            toast(app.toast);
        }
        // a build folder checked by tools/build_dir.py: confirm when the answer comes
        if (shell.awaitingBuildDir && !app.busy())
        {
            shell.awaitingBuildDir = false;
            if (app.buildDirCheck.has("path"))
                openDialog(Dialog::BuildDir);
        }
        if (!filePickerOpen()) // it has the keyboard
            keyboard(app);
        if ((sa_env::isNonEmpty("DT_BOOTSTRAP") || launcher::phone::libraryHost()) && shell.sheet == Sheet::None)
            openSheet(Sheet::Library);
        pollPhoneBuild();
        launcher::achievements::poll(); // the sign-in and the list's answers, finished on this thread
        achievementsLeft();             // a page that is left holds no password
        // Home's cards: the card's files and the mods, read once when the checks have answered and nothing runs
        {
            static int listsAsked = 0;
            if (!launcher::phone::libraryHost() && !sa_env::isNonEmpty("DT_BOOTSTRAP") && launcher::caps().hasBackup && listsAsked < 2 && app.doctorDone && !app.doctorCached && !app.busy() && !app.gameRunning &&
                g_forcedMode < 0 && shell.options.demo.empty())
            {
                if (listsAsked == 0)
                    app.startBackupList();
                else
                    app.startModsList();
                ++listsAsked;
            }
        }
        // --demo count: the sample build gains 1% every 0.8 s (the rolling percentage, frame by frame)
        if (shell.options.demo == "count" && app.task && !app.task->finished)
        {
            launcher::Task &t = *app.task;
            const int steps = int(ui::state.wall / 0.8);
            t.done = std::min(t.total, 1180 + steps * t.total / 100);
            ui::wakeAt((steps + 1) * 0.8);
        }

        if (g_forcedMode == 100)
        {
            drawBackdrop(window, 0);
            Rect content = window;
            core::cutTop(content, drawTitleBar(window));
            drawGallery(content);
            drawToasts(window);
            drawFilePicker(window);
            return;
        }

        const Mode mode = decideMode(app);
        // Setup, once on screen, is left by the person (Next on its last step, Close, Home), not by a check turning
        // green; the last run's cached answer doesn't count
        if (mode == Mode::Setup && !app.doctorCached)
            shell.setupOpen = true;
        if (mode != shell.mode)
        {
            const Mode was = shell.mode;
            shell.previousMode = shell.mode;
            shell.mode = mode;
            shell.modeSince = ui::state.time;
            shell.showLog = false;
            if (mode == Mode::Task)
            {
                // a page (Mobile, Logs...) would hide what just started: close it so the progress shows, and remember it (and
                // the place on it) so the task's end comes back to the page it was started from, not to Home
                shell.returnSheet = fullPage(shell.sheet) ? shell.sheet : Sheet::None;
                shell.returnPos = shell.returnSheet != Sheet::None ? shell.pagePos : -1;
                shell.outcome = {};
                if (fullPage(shell.sheet))
                    shell.sheet = Sheet::None;
                // started from Setup, its end comes back to that step; from elsewhere, to Home (or Setup, if needed)
                if (was != Mode::Setup)
                    shell.setupOpen = false;
                shell.pinnedStep = -1;
            }
            else if (was == Mode::Task && shell.returnSheet != Sheet::None)
            {
                // the task is over (dismissed, success or failure): the page it was started from, with the result on it
                openSheet(shell.returnSheet);
                shell.returnSheet = Sheet::None;
                shell.returned = shell.sheet != Sheet::None;
            }
        }
        shell.pagePos = -1; // the page drawn below says where it is
        if (fullPage(shell.sheet))
            render::rect(window, theme::kBase);
        else
        {
            libraryWave(window, !app.gameRunning, app.settings.libraryPalette, app.settings.libraryMotion);
            render::rect(window, core::withAlpha(theme::kNight, .48f));
        }
        const Rect content = frameLayout(window);

        // the mode that is leaving fades and drifts up while the new one rises in
        const float out = ui::state.motion > 0 ? float((ui::state.time - shell.modeSince) / 0.22) : 1.0f;
        if (out < 1 && shell.previousMode != shell.mode && shell.sheet != Sheet::Mods && !fullPage(shell.sheet))
        {
            ui::keepAnimating();
            ui::pushDisabled();
            render::pushOpacity(1 - core::easeOutCubic(out));
            render::pushOffset(0, -std::round(core::easeOutCubic(out) * px(10)));
            drawMode(shell.previousMode, content);
            render::popOffset();
            render::popOpacity();
            ui::popDisabled();
        }
        if (shell.sheet == Sheet::Mods)
        {
            render::rect(content, core::withAlpha(theme::kBase, 0.72f)); // grey text stays readable over the sun
            drawModsPage(content);                         // a page of its own over the backdrop
        }
        else if (!fullPage(shell.sheet))
            drawMode(shell.mode, content); // the other tabs (drawSheets) are pages over the backdrop too

        drawSheets(window);
        gamewindow::drawStarting(app);
        shell.returned = false; // a page that came back from a task has read where it was left
        if (theme::touchFirst)
            drawTabStrip(window);
        drawDialogs(window);
        drawToasts(window);
        drawFilePicker(window);
        if (theme::touchFirst && layout.keyboard > px(1))
        {
            // the soft keyboard's place (a phone draws its own over it; a test shows where it would be)
            const Rect plate{window.x, window.bottom() - layout.keyboard, window.w, layout.keyboard};
            render::rect(plate, theme::kSurfaceTop);
            render::rect({plate.x, plate.y, plate.w, ui::hairline()}, theme::ink(0.10f));
        }
    }
}
