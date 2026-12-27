// GTASALauncher ("GTA San Andreas Recompiled"): from a clone of this repository and your own disc to playing, without
// a terminal (docs/LAUNCHER.md).
//
// launcher/ is the native launcher of gta-vcs-recomp (GPL-3.0; THIRD_PARTY_NOTICES.md), modified for San Andreas in
// November 2026: its flow, tools, sheets, packaging guard, palette, scene and icon. GPL-3.0, as this repository.
//
//   GTASALauncher                              the window
//   GTASALauncher --check                      tools/doctor.py's report in the terminal
//   GTASALauncher --build [--iso X]            tools/build.py --recompile-if-needed, output in the terminal
//   GTASALauncher --play [--iso X]             start the game and wait for it; its exit code
//   GTASALauncher --prepare [--iso X] [--android] [--phone] [--dry-run]
//                                              tools/prepare.py: data home, disc, build tools, recompile, build (and
//                                              the phone pack; --phone installs app + pack with adb; --dry-run says how)
//   (a launcher with several titles, core/game.h kTitles: --game ID opens that one, with any of these and with --screenshot;
//    --prepare [--<id>-iso X ...] [--data DIR] sets up every title whose disc is given or known)
//   GTASALauncher --compress-disc ISO --to F.chd  a smaller copy of a disc image, checked (model/disc_shrink.h)
//   GTASALauncher --home                       where everything is (tools/sa_paths.py; another game: tools/data_dir.py)
//   GTASALauncher --migrate [--dry-run]        copy the data of a clone set up before the data home into it
//   GTASALauncher --phone                      tools/phone.py status: Android tools, APK, pack, phones
//   GTASALauncher --self-test [--iso X]        the launcher's own checks: repository, Python, scripts, doctor, disc
//                                              check, the refusal to package game files, renderer and fonts offscreen
//   GTASALauncher --task-test SCRIPT.py        a script as a task: its log file in <logs>/launcher, its end, what "Copy log"
//                                              copies (tools/launcher_tasklog_check.py; set SA_HOME to a scratch folder)
//   GTASALauncher --report-test PLAN.json     the Report a problem panel's report, without a window: PLAN.json says what is ticked
//                                              (model/report_plan.h; tools/launcher_report_check.py). --native-report: the C++ report
//                                              a phone makes, instead of tools/report.py. Prints "report-result: {...}"
//   GTASALauncher --media-test [--media-delete PATH] [--media-thumbs]   the Media page's list without a window (model/media.h; tools/launcher_media_check.py):
//                                              one "media: kind name bytes frames seconds" line per item; --media-delete tries the page's Delete;
//                                              --media-thumbs reads every picture's thumbnail (newest first, then oldest first) and prints the cache's counts (model/thumbs.h)
//   GTASALauncher --offline-test [--offline-full] [--offline-classify CODE MESSAGE LOG]   the Manual setup page's rows (id, state, folder) and
//                                              what a failed download is about, without a window (model/offline.h; tools/launcher_offline_check.py)
//   GTASALauncher --modpacks-test [PATH...] [--downloads FOLDER]   the Mod packs page's recipes and which one each PATH (a .zip or folder) is, without
//                                              a window (model/mod_packs.h; tools/mod_packs_check.py): "recipe: id badge", "category: id key", "match: id sure|likely|no path", "downloads: path"
//   GTASALauncher --clean-build DIR [--dry-run]   what "Delete build files" does to the build folder DIR, as one JSON line, no window (model/build_clean.h;
//                                              tools/launcher_buildclean_check.py)
//   ... --out FILE                             the output to a file instead (scripts, CI)
//   ... --native-mods                          the Mods page in C++ instead of tools/mods.py (SA_LAUNCHER_NATIVE_MODS=1)
//   ... --caps mobile                          what a phone's launcher has (model/caps.h): no tools, disc / mods / settings /
//                                              Play only; also SA_LAUNCHER_CAPS=mobile. Default: desktop (every feature)
//   ... --touch                                the mouse is a finger (no hover, drag scrolls) and the layout is the phone's
//                                              (caps.touchFirst); also SA_LAUNCHER_TOUCH=1. How the touch UI is run and
//                                              photographed on a computer (docs/LAUNCHER.md, "Touch")
//   ... --safe-area T,R,B,L                    the notch and bars, in dp (what a phone reports; for tests)
//   ... --viewport WxH                         the window's size in dp (--size in a screenshot)
//   ... --viewport-script "WxH[:T,R,B,L]@S;..."  the window's size (and safe area) changing during a screenshot run: dp, at S
//                                              seconds on its clock (a rotation, a fold, a split view; docs/LAUNCHER.md)
//   ... --shot-at "S;S;..."                    with --screenshot: a picture at each of these seconds (F-000.png...)
//   ... --keyboard-height N                    dp the soft keyboard covers while a text field has focus (a test's keyboard)
//   ... --touch-script "d:X,Y@T;m:X,Y@T;u:X,Y@T"   a finger's path in a screenshot run (dp, seconds on its clock);
//                                              "t:TEXT@T" types TEXT (printable ASCII, no ';') into the field that has the focus,
//                                              "k:VK@T" presses one key (its Windows key number: 84 is T, 27 is Esc),
//                                              "f:PATH@T" drops a file or folder on the window,
//                                              "w:X,Y,N@T" turns the mouse wheel N notches over (X, Y) (up positive)
//   GTASALauncher --screenshot F.png           the window rendered offscreen and saved (tests, docs; never a window):
//       [--screen S] [--demo D] [--mobile-fixture F.json]                what is shown (screens/screens.h: setup:disc, home, task, sheet:saves,
//                                              mods[:cleo|conflicts|inbox|log|selected] (with --demo mods), sheet:logs, sheet:android, sheet:game:display, dialog:quit,
//                                              gallery...; demo: running, count, link, firstlink, error, errorlog, done, playing,
//                                              stale, ready)
//       [--then S --at T]                      switch to S after T seconds (transitions)
//       [--frames N]                           N consecutive frames from the start (or from --then): F-000.png...
//       [--size WxH] [--scale K]               logical size (1100x700) and pixels per unit (1)
//       [--theme light|dark]                   the palette (dark when not given)
//       [--ui-size N]                          Settings' "Interface size" in percent (else launcher.ini's)
//       [--clock S]                            Home's moving scene S seconds in
//       [--action build --every S] [--iso X] [--wait S] [--pick-build-dir PATH]
//       [--async-thumbs]                       the Media page's thumbnails on the worker thread, as in the app (not in the frame)
//       [--state]                              print one line of where the window is after the picture: sheet, mode, the page's step, the
//                                              result of the last task (tools/launcher_mobile_page_check.py reads it)
//       [--hits FILE]                          with the picture, every widget that frame could be tapped on: "path<TAB>label<TAB>x y w h<TAB>on"
//                                              in dp (ui::frameHits; tools/launcher_hits.py finds a button by its label for a --touch-script)
//       [--fake-task SCRIPT.py [--fake-kind K]]  a script runs as task K (task_test; a kind the screens know, like ios_build, takes
//                                              the window) over the page shown, and is dismissed when it ends: the picture is the page
//                                              it came back to (tests/mobile_flow/fake_task.py; SA_FAKE_ERROR=<code> makes it fail)
//   (SDL3 backend) --sdl-test-script "d:X,Y@T;m:X,Y@T;u:X,Y@T"  with --screenshot: a finger through SDL's events
//   GTASALauncher --stats                      the window with a frame-time overlay (also Ctrl+Shift+F11)
//   GTASALauncher --hidden --quit-after S [--out F]   the real frame loop, never shown, for S seconds; then the frames
//                                              drawn and the CPU time used (the idle cost; tests)
//
// The frame loop: sleep in the OS until input, a wake from a tool's output, a timer or an animation wants a frame; then
// wait until the display can take one, read input, build the UI, one draw, present. An idle window uses no CPU or GPU.
#include "core/bundled_font.h"
#include "core/game.h"
#include "core/i18n.h"
#include "core/png.h"
#include "core/text.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "model/caps.h"
#include "model/catalogue_view.h"
#ifdef __ANDROID__
#include "model/android_bridge.h"
#endif
#include "model/achievements.h"
#include "model/auto_start.h"
#include "model/build_clean.h"
#include "model/disc_check.h"
#include "model/disc_shrink.h"
#include "model/disc_icon.h"
#include "model/documents.h"
#include "model/game_launcher.h"
#include "model/game_part.h"
#include "model/pack_status.h"
#include "model/phone_hooks.h"
#include "model/mobile_flow.h"
#include "model/media.h"
#include "model/offline.h"
#include "model/thumbs.h"
#include "model/mods_native.h"
#include "model/netplay.h"
#include "model/mod_packs.h"
#include "model/os.h"
#include "model/recomp_play.h"
#include "model/release.h"
#include "model/report_plan.h"
#include "model/system.h"
#include "model/library.h"
#include "model/tasks.h"
#include "platform/pad.h"
#include "platform/platform.h"
#ifdef SA_LAUNCHER_SDL3
#include "platform/platform_sdl3.h"
#endif
#include "render/draw.h"
#include "render/font.h"
#include "render/renderer.h"
#include "screens/file_picker.h"
#include "screens/game_window.h"
#include "screens/screens.h"
#include "screens/shell.h"
#include "ui/text_field.h"
#include "ui/theme.h"
#include "ui/ui.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <future>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif
#include <fstream>
#include <cstdlib>
#include <string>
#include <vector>

namespace fs = std::filesystem;
// Only a normal opening may auto-start. Commands, captures and the return from a game never do.
static bool g_allowAutoStart = false;
static bool g_libraryConfigure = false;
static bool g_openLibrary = false;
static std::string g_libraryGame;

static bool takeLibraryConfigure()
{
    const bool requested = sa_env::is1("SA_LIBRARY_CONFIGURE");
    if (requested) // A one-start request must not follow the game or its next launcher.
    {
#ifdef _WIN32
        _putenv_s("SA_LIBRARY_CONFIGURE", "");
#else
        unsetenv("SA_LIBRARY_CONFIGURE");
#endif
    }
    return requested;
}
using namespace launcher;

namespace
{
    std::string argValue(const std::vector<std::string> &args, const char *name)
    {
        const std::string joined = std::string(name) + "="; // --name=value too
        for (size_t i = 0; i < args.size(); ++i)
        {
            if (args[i] == name && i + 1 < args.size())
                return args[i + 1];
            if (args[i].rfind(joined, 0) == 0)
                return args[i].substr(joined.size());
        }
        return {};
    }

    // --game ID: the title to open (core/game.h kTitles; a game part's own tab by the game's id), for a launcher that has several
    std::string g_openTitle;
    bool openAskedTitle(App &app)
    {
        if (g_openTitle.empty() || app.selectTitle(g_openTitle) || (g_openTitle == core::kGame.id && app.selectPartTab()))
            return true;
        std::string ids;
        for (const core::Title &t : core::kTitles)
            ids += std::string(ids.empty() ? "" : ", ") + t.id;
        std::fprintf(stderr, "error: --game: %s has no '%s' (%s)\n", core::kGame.name, g_openTitle.c_str(), ids.c_str());
        return false;
    }

    bool hasArg(const std::vector<std::string> &args, const char *name)
    {
        for (const auto &a : args)
            if (a == name)
                return true;
        return false;
    }

    // what a phone reports and a test pretends: --safe-area, --viewport, --keyboard-height, --touch-script (all in dp)
    struct Display
    {
        platform::Insets safe;
        bool safeGiven = false;  // --safe-area: else the backend's own (a phone's notch) stays
        float keyboard = 0;
        int viewW = 0, viewH = 0;
        struct Step
        {
            double t;
            char kind; // d(own), m(ove), u(p), t(ext), f(ile dropped), w(heel)
            float x, y;
            float wheel; // kind w: notches, up positive
            std::string text; // kinds t and f
        };
        std::vector<Step> script;
        size_t scriptAt = 0;
        // --viewport-script: the window's size changing mid-run (offscreen runs): at `t` seconds the size is w x h dp
        // with this safe area (or the --safe-area when none is given)
        struct View
        {
            double t;
            int w, h;
            bool safe;
            platform::Insets inset;
        };
        std::vector<View> views;
        size_t viewAt = 0;
        std::vector<double> shotTimes; // --shot-at
        double origin = -1; // the script's clock starts when the checks have answered (the model runs on real time)
    };
    Display g_display;

    // a "--name value" pair taken out of the arguments (so the command line forms never see it)
    std::string takeArg(std::vector<std::string> &args, const char *name)
    {
        const std::string joined = std::string(name) + "=";
        for (size_t i = 0; i < args.size(); ++i)
        {
            const bool pair = args[i] == name && i + 1 < args.size();
            if (!pair && args[i].rfind(joined, 0) != 0)
                continue;
            std::string v = pair ? args[i + 1] : args[i].substr(joined.size());
            args.erase(args.begin() + long(i), args.begin() + long(i) + (pair ? 2 : 1));
            return v;
        }
        return {};
    }

    bool takeFlag(std::vector<std::string> &args, const char *name)
    {
        for (size_t i = 0; i < args.size(); ++i)
            if (args[i] == name)
            {
                args.erase(args.begin() + long(i));
                return true;
            }
        return false;
    }

    // "d:200,500@0.5;m:200,400@0.55;u:200,400@0.6": a finger's path, one step after another
    std::vector<Display::Step> parseScript(const std::string &text)
    {
        std::vector<Display::Step> steps;
        for (const std::string &part : core::splitParts(text, ';'))
        {
            Display::Step s{};
            if (part.size() > 2 && (part.compare(0, 2, "t:") == 0 || part.compare(0, 2, "f:") == 0 || part.compare(0, 2, "k:") == 0) && part.rfind('@') != std::string::npos && part.rfind('@') >= 2)
            {
                const size_t at = part.rfind('@');
                s.kind = part[0];
                s.text = part.substr(2, at - 2);
                s.t = std::atof(part.c_str() + at + 1);
                steps.push_back(s);
                continue;
            }
            char kind = 0;
            float x = 0, y = 0, n = 0;
            double t = 0;
            if (std::sscanf(part.c_str(), " w:%f,%f,%f@%lf", &x, &y, &n, &t) == 4)
            { // the mouse wheel over (x, y): n notches, up positive
                s.t = t, s.kind = 'w', s.x = x, s.y = y, s.wheel = n;
                steps.push_back(s);
                continue;
            }
            if (std::sscanf(part.c_str(), " %c:%f,%f@%lf", &kind, &x, &y, &t) == 4 && (kind == 'd' || kind == 'm' || kind == 'u'))
            {
                s.t = t, s.kind = kind, s.x = x, s.y = y;
                steps.push_back(s);
            }
        }
        return steps;
    }

    // "390x844@0;844x390:0,47,21,47@1.5": the window's sizes, one after another
    bool parseViews(const std::string &text, std::vector<Display::View> &out)
    {
        for (const std::string &part : core::splitParts(text, ';'))
        {
            if (part.empty())
                continue;
            Display::View v{};
            const size_t atSign = part.find('@');
            const size_t colon = part.find(':');
            const std::string size = part.substr(0, std::min(colon, atSign));
            if (std::sscanf(size.c_str(), "%dx%d", &v.w, &v.h) != 2 || v.w < 100 || v.h < 100)
                return false;
            if (colon != std::string::npos && colon < atSign)
            {
                platform::Insets &d = v.inset;
                if (std::sscanf(part.c_str() + colon + 1, "%f,%f,%f,%f", &d.top, &d.right, &d.bottom, &d.left) != 4)
                    return false;
                v.safe = true;
            }
            v.t = atSign == std::string::npos ? 0.0 : std::atof(part.c_str() + atSign + 1);
            out.push_back(v);
        }
        return !out.empty();
    }

    // the steps of a --viewport-script that are due: the window is now that big, with that notch (what a rotation does
    // on a phone: the platform's numbers change between two frames, the next frame is laid out for them)
    void applyViews(double upTo)
    {
        Display &d = g_display;
        while (d.viewAt < d.views.size() && d.views[d.viewAt].t <= upTo)
        {
            const Display::View &v = d.views[d.viewAt++];
            const float s = platform::window.dpiScale;
            platform::window.width = int(float(v.w) * s);
            platform::window.height = int(float(v.h) * s);
            const platform::Insets &i = v.safe ? v.inset : d.safe;
            platform::setSafeArea({i.top * s, i.right * s, i.bottom * s, i.left * s});
            platform::window.needsRedraw = true;
        }
    }

    void applyDisplay()
    {
        const float s = platform::window.dpiScale;
        const platform::Insets &d = g_display.safe;
        if (g_display.safeGiven)
            platform::setSafeArea({d.top * s, d.right * s, d.bottom * s, d.left * s});
        platform::touchSimulateKeyboard(g_display.keyboard * s);
    }

    // the finger of a --touch-script, as the mouse the touch layer turns into one
    void feedScript(double upTo)
    {
        const float s = platform::window.dpiScale;
        platform::Input &in = platform::input;
        while (g_display.scriptAt < g_display.script.size() && g_display.script[g_display.scriptAt].t <= upTo)
        {
            const Display::Step &step = g_display.script[g_display.scriptAt++];
            if (step.kind == 'f')
            {
                in.dropped.push_back(fs::path(step.text));
                continue;
            }
            if (step.kind == 'k')
            {
                if (const int vk = std::atoi(step.text.c_str()); vk > 0 && vk < 256)
                    in.keyPressed[vk] = true;
                continue;
            }
            if (step.kind == 't')
            {
                for (char c : step.text)
                    if (c >= 0x20 && c < 0x7F)
                        in.text.push_back(char32_t(c));
                    else if (c == '\n')
                        in.keyPressed[platform::kKeyEnter] = true; // Enter, Tab and Paste (Ctrl+V) as keys, in the text of a "t:" step
                    else if (c == '\t')
                        in.keyPressed[platform::kKeyTab] = true;
                    else if (c == 0x16)
                        in.ctrl = in.keyPressed['V'] = true;
                continue;
            }
            in.mouseInside = true;
            in.mouseMoved = true;
            in.mouseX = step.x * s;
            in.mouseY = step.y * s;
            if (step.kind == 'w')
                in.wheel += step.wheel;
            else if (step.kind == 'd')
                in.pressed[platform::kMouseLeft] = in.down[platform::kMouseLeft] = true;
            else if (step.kind == 'u')
            {
                in.released[platform::kMouseLeft] = true;
                in.down[platform::kMouseLeft] = false;
            }
        }
    }

    int runInConsole(const std::vector<std::string> &argv, const fs::path &cwd,
                     const std::vector<std::pair<std::string, std::string>> &env = {})
    {
        Process p;
        Process::Options options;
        options.cwd = cwd;
        options.inheritConsole = true;
        options.env = {{"PYTHONUTF8", "1"}};
        options.env.insert(options.env.end(), env.begin(), env.end());
        std::string error;
        if (!p.start(argv, options, error))
        {
            std::fprintf(stderr, "error: %s\n", error.c_str());
            return 1;
        }
        return p.wait();
    }

    // --mobile-flow F.json: the Mobile page's guided flow worked out from a fixture and printed as JSON (no window, no tool:
    // tools/launcher_mobile_page_check.py reads it). SA_LANG picks the language of the texts.
    int mobileFlowCommand(const std::string &file)
    {
        App app;
        if (!app.loadMobileFixture(pathFrom(file)))
        {
            std::fprintf(stderr, "error: can't read the fixture %s\n", file.c_str());
            return 2;
        }
        const char *env = std::getenv("SA_LANG");
        i18n::init(env && *env ? env : "en", "", "en");
        namespace mob = launcher::mobile;
        const mob::Flow f = mob::evaluate({app.phone, app.mobileDoctor, app.disc.ok, app.phoneInstalledRun, app.phoneChosen});
        static const char *kSteps[] = {"tools", "disc", "app", "pack", "phone", "installed"};
        static const char *kDo[] = {"setup_tools", "choose_disc", "build_app", "prepare_pack", "find_phone", "install", "open_app"};
        auto q = [](const std::string &t) {
            std::string o = "\"";
            for (char c : t)
            {
                if (c == '"' || c == '\\')
                    o += '\\';
                o += (c == '\n') ? ' ' : c;
            }
            return o + "\"";
        };
        std::printf("{\"items\": [");
        for (size_t i = 0; i < f.items.size(); ++i)
            std::printf("%s{\"step\": \"%s\", \"ok\": %s, \"title\": %s, \"detail\": %s}", i ? ", " : "", kSteps[int(f.items[i].step)],
                        f.items[i].mark == mob::Mark::Ok ? "true" : "false", q(f.items[i].title).c_str(), q(f.items[i].detail).c_str());
        std::printf("], \"next\": \"%s\", \"label\": %s, \"why\": %s, \"install_blocked\": %s, \"install_fix\": \"%s\", \"phones_ready\": %d, "
                    "\"hint\": %s, \"tools_ok\": %s, \"licences_pending\": %d, \"download_mb\": %d, \"phone\": %s",
                    kDo[int(f.next)], q(f.label).c_str(), q(f.why).c_str(), q(f.installBlocked).c_str(), kDo[int(f.installFix)], f.ready,
                    q(f.hint).c_str(), f.toolsOk ? "true" : "false", f.licencesPending, f.downloadMb, q(f.phoneSerial).c_str());
        // the wizard: each platform's steps in the order the page walks them, and where the page opens
        const mob::IosFlow ios = mob::iosEvaluate({app.ios, app.iosDevices, app.iosLines, app.iosChosen, app.disc.ok, app.iosBuilt,
                                                   app.iosInstalledRun, app.iosDiscPushed});
        auto steps = [&](const char *name, const mob::Wizard &w) {
            std::printf(", \"%s\": {\"first\": \"%s\", \"steps\": [", name, w.steps[size_t(w.first)].id.c_str());
            for (size_t i = 0; i < w.steps.size(); ++i)
                std::printf("%s{\"id\": \"%s\", \"ok\": %s, \"title\": %s, \"detail\": %s}", i ? ", " : "", w.steps[i].id.c_str(),
                            w.steps[i].done ? "true" : "false", q(w.steps[i].title).c_str(), q(w.steps[i].detail).c_str());
            std::printf("]}");
        };
        steps("android_wizard", mob::androidWizard(f, app.disc.ok));
        steps("ios_wizard", mob::iosWizard(ios));
        std::printf(", \"ios\": {\"checked\": %s, \"devices_usable\": %d, \"device\": %s, \"need_profile\": %s, \"code_missing\": %s, "
                    "\"free_account\": %s}}\n",
                    ios.checked ? "true" : "false", ios.usable, q(ios.deviceName).c_str(), ios.needProfile ? "true" : "false",
                    ios.codeMissing ? "true" : "false", ios.freeAccount ? "true" : "false");
        return 0;
    }

    // --clean-build DIR [--dry-run]: the plan (and, without --dry-run, the delete) of "Delete build files" for the build folder DIR.
    int cleanBuildCommand(const std::string &dir, bool dryRun)
    {
        const fs::path build = pathFrom(dir);
        const buildclean::Plan plan = buildclean::findBuildFiles(build);
        std::printf("{\"folders\": [");
        for (size_t i = 0; i < plan.folders.size(); ++i)
            std::printf("%s\"%s\"", i ? ", " : "", pathText(plan.folders[i].filename()).c_str());
        std::printf("], \"bytes\": %llu, \"refused\": \"%s\"", static_cast<unsigned long long>(plan.bytes), plan.problem.c_str());
        bool ok = true;
        uint64_t freed = 0;
        bool inUse = false;
        std::string error;
        if (!dryRun)
            ok = buildclean::run(build, freed, error, inUse);
        for (size_t i = 0; i < error.size(); ++i)
            if (error[i] == '"' || error[i] == '\\')
                error.insert(i++, "\\");
        std::printf(", \"freed\": %llu, \"ok\": %s, \"in_use\": %s, \"error\": \"%s\"}\n", static_cast<unsigned long long>(freed), ok ? "true" : "false",
                    inUse ? "true" : "false", error.c_str());
        return ok ? 0 : 1;
    }

    // --check-disc FILE: what the launcher says about a disc image, as one JSON line (no window, no tools; tools/launcher_disc_check.py).
    // --delete-disc FILE --within DIR: the delete a cut-off image's button does, refused for a file outside DIR.
    int discCommand(const std::string &file, const std::string &within)
    {
        const char *env = std::getenv("SA_LANG");
        i18n::init(env && *env ? env : "en", "", "en");
        auto q = [](const std::string &t) {
            std::string o = "\"";
            for (char c : t)
            {
                if (c == '"' || c == '\\')
                    o += '\\';
                o += (c == '\n') ? ' ' : c;
            }
            return o + "\"";
        };
        if (!within.empty())
        {
            std::string error;
            const bool ok = deleteDiscFile(pathFrom(file), {pathFrom(within)}, error);
            std::printf("{\"deleted\": %s, \"error\": %s}\n", ok ? "true" : "false", q(error).c_str());
            return ok ? 0 : 1;
        }
        const DiscResult r = checkDisc(pathFrom(file));
        std::printf("{\"ok\": %s, \"code\": %s, \"message\": %s, \"have\": %llu, \"want\": %llu}\n", r.ok ? "true" : "false", q(r.code).c_str(),
                    q(r.message).c_str(), static_cast<unsigned long long>(r.haveBytes), static_cast<unsigned long long>(r.wantBytes));
        return r.ok ? 0 : 1;
    }

    // --compress-disc ISO --to OUT.chd: what "Make the disc image smaller" does, with its progress on one line
    int shrinkCommand(const std::string &iso, const std::string &out)
    {
        if (out.empty())
        {
            std::fprintf(stderr, "error: --compress-disc ISO --to FILE.chd: say where the smaller copy goes\n");
            return 2;
        }
        ShrinkProgress progress;
        std::string error;
        std::atomic<bool> over{false};
        bool ok = false;
        std::thread work([&] {
            ok = shrinkDisc(pathFrom(iso), pathFrom(out), progress, error);
            over = true;
        });
        while (!over)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            if (progress.total)
                std::printf("\r%3.0f%%", 100.0 * double(progress.done) / double(progress.total));
            std::fflush(stdout);
        }
        work.join();
        std::printf("\n%s\n", ok ? "ok" : ("error: " + error).c_str());
        return ok ? 0 : 1;
    }

    // the plan a test ticks: {"game_logs": true, "task_logs": true, "crash": true, "device": true, "settings": true, "mods": true,
    // "saves": false, "screenshots": ["name.png"] or "all", "recording": "name.mp4", "recording_separate": false, "notes": "text"}
    int reportTest(App &app, const std::string &planFile, bool native)
    {
        namespace rp = launcher::report;
        bool ok = false;
        std::ifstream in(pathFrom(planFile), std::ios::binary);
        const std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const Json j = Json::parse(body, &ok);
        if (!ok)
        {
            std::fprintf(stderr, "error: %s is not JSON\n", planFile.c_str());
            return 2;
        }
        const rp::Folders folders = rp::foldersOf(app);
        rp::Plan plan = rp::scan(folders);
        auto flag = [&](const char *key, bool &value) {
            if (j.has(key))
                value = j[key].boolean(value);
        };
        flag("game_logs", plan.gameLogs);
        flag("task_logs", plan.taskLogs);
        flag("crash", plan.crashes);
        flag("device", plan.device);
        flag("settings", plan.settings);
        flag("mods", plan.mods);
        flag("saves", plan.saves);
        flag("recording_separate", plan.recordingSeparate);
        plan.notes = j["notes"].str();
        const Json &shots = j["screenshots"];
        for (rp::File &f : plan.screenshots)
        {
            f.on = shots.str() == "all";
            for (size_t i = 0; i < shots.size(); ++i)
                f.on = f.on || shots[i].str() == f.name;
        }
        for (size_t i = 0; i < plan.recordings.size(); ++i)
            if (plan.recordings[i].name == j["recording"].str())
                plan.recording = int(i);
        std::printf("plan: %d screenshots offered, %d ticked, %d recordings listed\n", int(plan.screenshots.size()), plan.selectedShots(),
                    int(plan.recordings.size()));
        std::printf("summary: %s\n", rp::summary(folders).c_str());
        std::printf("estimate: %llu\n", static_cast<unsigned long long>(plan.estimate()));
        std::printf("issue-url: %s\n", rp::issueUrl(app).c_str());
        if (j["only_summary"].boolean())
            return 0;
        if (native || !caps().runsTools)
        {
            const rp::Result r = rp::make(plan, folders);
            if (!r.ok)
            {
                std::fprintf(stderr, "error: %s\n", r.error.c_str());
                return 1;
            }
            std::printf("report-result: %s\n", rp::resultJson(r).c_str());
            return 0;
        }
        const fs::path notes = rp::writeNotes(plan, folders);
        app.startReport(plan.saves, rp::pythonArgs(plan, notes, {}));
        if (!app.task)
        {
            std::fprintf(stderr, "error: the report did not start\n");
            return 2;
        }
        while (app.busy())
        {
            app.update(platform::now());
            platform::sleepFor(0.02);
        }
        if (app.reportReady || (app.task && app.task->ok()))
        {
            const Json &res = app.reportReady ? app.reportResult : app.task->result;
            std::printf("report-path: %s\n", res["path"].str().c_str());
            return 0;
        }
        if (app.task)
            std::printf("report-error: %s %s\n", app.task->errorCode.c_str(), app.task->errorMessage.c_str());
        return 1;
    }

    int commandLine(const std::vector<std::string> &args)
    {
        if (const std::string cleanDir = argValue(args, "--clean-build"); !cleanDir.empty())
            return cleanBuildCommand(cleanDir, hasArg(args, "--dry-run"));
        if (const std::string discFile = argValue(args, "--check-disc"); !discFile.empty())
            return discCommand(discFile, "");
        if (const std::string discFile = argValue(args, "--delete-disc"); !discFile.empty())
            return discCommand(discFile, argValue(args, "--within"));
        if (const std::string discFile = argValue(args, "--compress-disc"); !discFile.empty())
            return shrinkCommand(discFile, argValue(args, "--to"));
        if (const std::string flowFile = argValue(args, "--mobile-flow"); !flowFile.empty())
            return mobileFlowCommand(flowFile);
        if (const std::string out = argValue(args, "--out"); !out.empty())
            redirectOutput(pathFrom(out));
        else
            attachParentConsole();
        App app;
        std::string error;
        // the self-test leaves the build folder as it was (no launcher.ini, no iso= written, no cached answer)
        app.keepSettings = hasArg(args, "--self-test");
        // init() runs the doctor in the background and scans for a disc; the command-line forms do their own
        if (!app.init(error))
        {
            std::fprintf(stderr, "error: %s\n", error.c_str());
            return 1;
        }
        if (!openAskedTitle(app))
            return 2;
        const std::string iso = argValue(args, "--iso");
        if (!iso.empty())
            app.chooseDisc(pathFrom(iso));
        auto tool = [&](const char *name) {
            std::vector<std::string> argv = app.python;
            argv.insert(argv.end(), {"-I", "-X", "utf8"});
            const std::vector<std::string> own = app.titleTool(name);
            argv.insert(argv.end(), own.begin(), own.end());
            return argv;
        };
        const auto env = app.homeEnv();
        // --task-test SCRIPT: the script as a task, as the Task screen runs a tool (its log file, its end), then what "Copy log"
        // would put on the clipboard. tools/launcher_tasklog_check.py (SA_HOME picks the data home; nothing else is touched)
        if (const std::string script = argValue(args, "--task-test"); !script.empty())
        {
            app.startTaskTest(script);
            if (!app.task)
            {
                std::fprintf(stderr, "error: the task did not start\n");
                return 2;
            }
            if (app.task->logFile)
                std::printf("task-log: %s\n", pathText(app.task->logFile->path()).c_str());
            std::fflush(stdout);
            while (app.busy())
            {
                app.update(platform::now());
                platform::sleepFor(0.02);
            }
            std::printf("task-exit: %d\ntask-ok: %d\ntask-error: %s\n", app.task->exitCode, app.task->ok() ? 1 : 0, app.task->errorCode.c_str());
            std::printf("copy-log-begin\n%scopy-log-end\n", app.taskLogForCopy(*app.task).c_str());
            return app.task->ok() ? 0 : 1;
        }
        // --report-test PLAN.json: what the Report a problem panel does when "Make the report" is pressed, for a test
        if (const std::string planFile = argValue(args, "--report-test"); !planFile.empty())
            return reportTest(app, planFile, hasArg(args, "--native-report"));
        // --offline-test [--offline-full] [--offline-classify CODE MESSAGE LOG]: the Manual setup page's rows and the failure
        // classifier, without a window (model/offline.h; tools/launcher_offline_check.py)
        if (hasArg(args, "--offline-test"))
        {
            namespace of = launcher::offline;
            const of::Dirs dirs = of::dirsFor(app);
            std::printf("offline-host: %s\n", of::hostKey().c_str());
            for (const of::Item *it : of::itemsHere())
            {
                const of::Status st = of::check(*it, dirs, hasArg(args, "--offline-full"));
                static const char *const names[] = {"missing", "found", "done", "wrong", "manual"};
                std::printf("offline: %s %s required=%d dir=%s | %s\n", it->id.c_str(), names[int(st.state)], it->required ? 1 : 0,
                            pathText(of::targetDir(*it, dirs)).c_str(), st.detail.c_str());
            }
            for (size_t i = 0; i + 3 < args.size(); ++i)
                if (args[i] == "--offline-classify")
                {
                    const of::Failure f = of::classify(args[i + 1], args[i + 2], args[i + 3]);
                    std::printf("offline-classify: blocked=%d entry=%s\n", f.blocked ? 1 : 0, f.entry.c_str());
                }
            return 0;
        }
        // --modpacks-test: the recipes and what a file is, without a window
        if (hasArg(args, "--modpacks-test"))
        {
            namespace mp = launcher::modpacks;
            for (const std::string &p : mp::problems())
                std::printf("recipe-problem: %s\n", p.c_str());
            for (const mp::Recipe &r : mp::recipes())
                std::printf("recipe: %s %s\n", r.id.c_str(), mp::recipeBadge(r).c_str());
            for (const mp::Recipe &r : mp::recipes())
                std::printf("category: %s %s\n", r.id.c_str(), core::modmeta::categoryKey(launcher::catview::categoryOf(r.category)));
            for (const mp::Recipe &r : mp::recipes())
                for (const std::string &t : r.titles)
                    std::printf("title: %s %s\n", r.id.c_str(), t.c_str());
            for (const mp::Recipe &r : mp::recipes())
                for (const mp::Part &p : r.parts)
                    if (!p.onlyWith.empty())
                        std::printf("only-with: %s|%s|%s|%s\n", r.id.c_str(), p.match.c_str(), p.status.c_str(), p.onlyWith.c_str());
            const std::string downloads = argValue(args, "--downloads");
            for (size_t i = 0; i < args.size(); ++i)
            {
                if (args[i].rfind("--", 0) == 0 || args[i] == downloads)
                    continue;
                std::vector<std::string> names;
                int64_t size = 0;
                const bool readable = mp::packFileNames(pathFrom(args[i]), names, size);
                for (const mp::Recipe &r : mp::recipes())
                {
                    const mp::Match m = readable ? mp::match(r, names, size, args[i]) : mp::Match::No;
                    std::printf("match: %s %s %s\n", r.id.c_str(), m == mp::Match::Sure ? "sure" : m == mp::Match::Likely ? "likely" : "no", args[i].c_str());
                }
            }
            if (!downloads.empty())
                for (const mp::Recipe &r : mp::recipes())
                    for (const auto &f : mp::findInDownloads(pathFrom(downloads), r))
                        std::printf("downloads: %s %s\n", r.id.c_str(), pathText(f.filename()).c_str());
            return 0;
        }
        // --media-test: the Media page's list, and its Delete, without a window
        if (hasArg(args, "--media-test"))
        {
            namespace md = launcher::media;
            const md::Roots roots = md::rootsFor(app.screenshotsFolder(), app.recordingsFolder(), app.capturesFolder(), app.photosFolder());
            for (const md::Item &it : md::scan(roots))
                std::printf("media: %s %s %llu frames=%d seconds=%.1f\n",
                            it.kind == md::Kind::Screenshot ? "screenshot" : it.kind == md::Kind::Video ? "video" : it.kind == md::Kind::Photo ? "photo" : "capture",
                            it.name.c_str(), static_cast<unsigned long long>(it.bytes), it.frames, it.seconds);
            if (hasArg(args, "--media-thumbs")) // the thumbnail cache's bound, without a window: every picture, newest first, then oldest first
            {
                launcher::thumbs::setSynchronous(true);
                const std::vector<md::Item> items = md::scan(roots);
                size_t asked = 0, readsAfterFirst = 0, hits = 0;
                for (int pass = 0; pass < 2; ++pass)
                {
                    const size_t before = launcher::thumbs::cacheStats().reads;
                    for (size_t n = 0; n < items.size(); ++n)
                        if (const md::Item &it = items[pass == 0 ? n : items.size() - 1 - n]; !md::picture(it).empty())
                        {
                            const auto pic = md::picture(it);
                            std::shared_ptr<const launcher::thumbs::Mosaic> m;
                            ++asked;
                            hits += launcher::thumbs::cached(pic, md::fileStamp(it), m) ? 1 : 0;
                            launcher::thumbs::get(pic, md::fileStamp(it), m);
                        }
                    if (pass == 1)
                        readsAfterFirst = launcher::thumbs::cacheStats().reads - before;
                }
                const launcher::thumbs::Stats ts = launcher::thumbs::cacheStats();
                std::printf("thumbs: asked=%zu hits=%zu entries=%zu reads=%zu evicted=%zu second_pass_reads=%zu\n", asked, hits, ts.entries,
                            ts.reads, ts.evicted, readsAfterFirst);
            }
            if (const std::string del = argValue(args, "--media-delete"); !del.empty())
            {
                md::Item it;
                it.path = pathFrom(del);
                std::error_code ec;
                it.kind = std::filesystem::is_directory(it.path, ec) ? md::Kind::Capture
                          : it.path.extension() == ".mp4"                  ? md::Kind::Video
                          : md::deletable(roots, md::Item{md::Kind::Photo, it.path}) ? md::Kind::Photo
                                                                           : md::Kind::Screenshot;
                std::string why;
                const bool ok = md::remove(roots, it, why);
                std::printf("media-delete: %s %s\n", ok ? "ok" : "refused", why.c_str());
            }
            return 0;
        }
        if (!Caps::standard().hasDataHome)
            for (const char *flag : {"--migrate", "--phone"})
                if (hasArg(args, flag))
                {
                    std::fprintf(stderr, "error: %s has no %s\n", core::kGame.name, flag);
                    return 2;
                }
        if (hasArg(args, "--check"))
        {
            auto argv = tool("doctor.py");
            if (app.disc.ok)
                argv.insert(argv.end(), {"--iso", pathText(app.iso)});
            return runInConsole(argv, app.root, env);
        }
        if (core::kGame.buildFolder && hasArg(args, "--build")) // the open title, from its disc
        {
            if (!app.disc.ok)
            {
                std::fprintf(stderr, "error: no disc: %s\n", app.disc.message.c_str());
                return 2;
            }
            auto argv = tool("build.py");
            argv.insert(argv.end(), {"--recompile-if-needed", pathText(app.iso)});
            launcher::gamePart().buildArgs(app, core::openTitle(), argv);
            return runInConsole(argv, app.root, env);
        }
        if (core::kTitleCount > 1 && hasArg(args, "--prepare")) // every title whose disc is given or known (prepare.py --<id>-iso)
        {
            std::vector<std::string> argv = app.python;
            argv.insert(argv.end(), {"-I", "-X", "utf8", app.titleTool("prepare.py").front()});
            bool given = false;
            for (const core::Title &t : core::kTitles)
                given = given || !argValue(args, ("--" + std::string(t.id) + "-iso").c_str()).empty();
            for (const core::Title &t : core::kTitles)
            {
                const std::string option = "--" + std::string(t.id) + "-iso";
                std::string disc = argValue(args, option.c_str());
                if (!given)
                    disc = pathText(app.knownDisc(t));
                if (!disc.empty())
                    argv.insert(argv.end(), {option, disc});
            }
            if (const std::string data = argValue(args, "--data"); !data.empty())
                argv.insert(argv.end(), {"--data", data});
            return runInConsole(argv, app.root, env);
        }
        if (hasArg(args, "--build") || hasArg(args, "--prepare"))
        {
            // one button, one command: tools/prepare.py (the optimised build; resumable)
            auto argv = tool("prepare.py");
            if (app.disc.ok)
                argv.push_back(pathText(app.iso));
            for (const char *flag : {"--android", "--phone", "--dry-run", "--install-deps"})
                if (hasArg(args, flag))
                    argv.push_back(flag);
            return runInConsole(argv, app.root, env);
        }
        if (hasArg(args, "--home"))
            return runInConsole(tool(Caps::standard().hasDataChoice ? "data_dir.py" : "sa_paths.py"), app.root, env);
        if (hasArg(args, "--migrate"))
        {
            auto argv = tool("sa_paths.py");
            argv.push_back("migrate");
            if (hasArg(args, "--dry-run"))
                argv.push_back("--dry-run");
            return runInConsole(argv, app.root, env);
        }
        if (hasArg(args, "--phone"))
        {
            auto argv = tool("phone.py");
            argv.push_back("status");
            return runInConsole(argv, app.root, env);
        }
        if (hasArg(args, "--play"))
        {
            if (!app.disc.ok)
            {
                std::fprintf(stderr, "error: no disc: %s\n", app.disc.message.c_str());
                return 2;
            }
            if (recomp_play::active && !fs::is_regular_file(app.gameProgram()))
            {
                std::fprintf(stderr, "The game isn't built yet: press Set Up again.\n");
                return recomp_play::kExitNotBuilt;
            }
            if (recomp_play::active)
                recomp_play::catchSignals();
            if (!app.play(error))
            {
                std::fprintf(stderr, "error: %s\n", error.c_str());
                return 1;
            }
            std::printf("playing %s; the game's output: %s\n", app.title(), pathText(app.gameLog).c_str());
            // --stop-after SECONDS: then what the Stop game button does (App::stopGame: a close request, the game ended
            // if it stays), waiting through App::update as the window does; tests and scripts
            if (const std::string after = argValue(args, "--stop-after"); !after.empty())
            {
                const double begin = platform::now(), stopAt = begin + std::atof(after.c_str());
                bool asked = false;
                double askedAt = 0;
                bool killed = false;
                while (app.gameRunning)
                {
                    const double now = platform::now();
                    if (!asked && now >= stopAt)
                    {
                        asked = true;
                        askedAt = now;
                        app.stopGame();
                        std::printf("stop game asked after %.1f s\n", now - begin);
                        std::fflush(stdout);
                    }
                    app.update(now);
                    killed = killed || app.gameKilled;
                    platform::sleepFor(0.05);
                }
                std::printf("game ended %.1f s after the stop%s (exit code %d)\n", platform::now() - askedAt,
                            killed ? ", killed by the launcher" : "", app.gameExit);
                return 0;
            }
            while (app.gameRunning) // as the window: App::update sees the end and judges it (checkGameEnd)
            {
                if (recomp_play::asked && !app.gameStopping())
                    app.stopGame();
                app.update(platform::now());
                platform::sleepFor(0.1);
            }
            std::printf("game ended (exit code %d)%s%s\n", app.gameExit, app.abnormalAsk ? "; unexpectedly: " : "",
                        app.abnormalAsk ? app.abnormalReason.c_str() : "");
            if (recomp_play::active && app.gameExit != 0 && !recomp_play::asked)
                app.keepGameEnd();
            return recomp_play::asked ? 0 : app.gameExit;
        }
        if (hasArg(args, "--self-test"))
        {
            int failed = 0;
            auto check = [&](bool ok, const std::string &what) {
                std::printf("[%s] %s\n", ok ? "ok" : "FAIL", what.c_str());
                failed += ok ? 0 : 1;
            };
            // a device that cannot start a process (--caps mobile: a phone) has no Python and no tools/ to check: those
            // checks are listed as skipped, not failed
            const bool tools = caps().runsTools;
            auto skip = [&](const std::string &what) { std::printf("[skip] %s: skipped (no tools on this device)\n", what.c_str()); };
            if (tools)
            {
                check(fs::is_regular_file(app.root / "tools" / "build.py"), "repository: " + pathText(app.root));
                check(!app.python.empty(), "python: " + app.pythonText);
                check(app.toolsProblem.empty(), app.toolsProblem.empty() ? "scripts: all in tools" : app.toolsProblem);
                for (int i = 0; i < 6000 && (app.doctorRunning || !app.doctorDone || app.doctorCached); ++i)
                {
                    app.update(i * 0.01);
                    platform::sleepFor(0.01);
                }
                check(app.doctor.isObject(), "doctor.py --json" + (app.doctorError.empty() ? "" : ": " + app.doctorError));
                check(!app.doctor["next"].str().empty(), "doctor's next step: " + app.doctor["next"].str());
            }
            else
                for (const char *what : {"repository", "python", "scripts", "doctor.py --json", "doctor's next step"})
                    skip(what);
            if (!iso.empty())
                check(app.disc.ok, "disc: " + app.disc.message + " (" + app.title() + ")");
            // the data home: the C++ resolver (src/util/sa_home.h) and tools/sa_paths.py name the same folders
            if (!core::kGame.dataFolder)
            {
                Process p;
                Process::Options options;
                options.cwd = app.root;
                options.env = env;
                std::vector<std::string> argv = tool("sa_paths.py");
                argv.push_back("--json");
                std::string err;
                bool same = false;
                std::string what = "no answer";
                if (tools && p.start(argv, options, err) && p.wait() == 0)
                {
                    const auto lines = p.takeLines();
                    bool ok = false;
                    const Json py = lines.empty() ? Json() : Json::parse(lines.back(), &ok);
                    std::error_code ec;
                    const bool sameBuild = ok && fs::weakly_canonical(pathFrom(py["build"].str()), ec) ==
                                                     fs::weakly_canonical(app.paths.build, ec);
                    const bool sameHome = ok && pathFrom(py["home"].str()) == app.paths.home;
                    // the launcher passes SA_HOME in home mode: Python then says "env" for the same folder
                    const bool sameMode = ok && (py["mode"].str() == app.paths.mode || (app.homeMode() && py["mode"].str() == "env"));
                    same = sameBuild && sameHome && sameMode;
                    what = app.paths.mode + ", " + pathText(app.paths.build) + (ok ? " (python: " + py["mode"].str() + ", " + py["build"].str() + ")" : "");
                }
                if (tools)
                    check(same, "data home: C++ and sa_paths.py agree: " + what);
                else
                    skip("data home: C++ and sa_paths.py agree");
                // the rules on folders made here (never the player's): SA_HOME wins; a clone set up before keeps build/
                const fs::path tmp = fs::temp_directory_path() / ("sa-home-selftest-" + std::to_string(processId()));
                std::error_code ec;
                fs::create_directories(tmp / "src" / "build", ec);
                std::ofstream(tmp / "src" / "build" / "sa.ini") << "iso=x\n";
                const std::string savedHome = sa_home::env("SA_HOME"), savedDefault = sa_home::env("SA_HOME_DEFAULT");
                auto setVar = [](const char *k, const std::string &v) {
#ifdef _WIN32
                    _putenv_s(k, v.c_str());
#else
                    if (v.empty())
                        unsetenv(k);
                    else
                        setenv(k, v.c_str(), 1);
#endif
                };
                setVar("SA_HOME_DEFAULT", pathText(tmp / "default"));
                setVar("SA_HOME", "");
                const sa_home::Paths legacy = sa_home::resolve(tmp / "src");
                setVar("SA_HOME", pathText(tmp / "h"));
                const sa_home::Paths envHome = sa_home::resolve(tmp / "src");
                setVar("SA_HOME", "");
                const sa_home::Paths fresh = sa_home::resolve(tmp / "nosource");
                setVar("SA_HOME", savedHome);
                setVar("SA_HOME_DEFAULT", savedDefault);
                fs::remove_all(tmp, ec);
                check(legacy.mode == "legacy" && legacy.build == tmp / "src" / "build", "data home: a clone set up before keeps build/");
                check(envHome.mode == "env" && envHome.build == tmp / "h" && envHome.data == tmp / "h" / "data",
                      "data home: SA_HOME wins (" + envHome.mode + ")");
                check(fresh.mode == "new" && fresh.build == tmp / "default", "data home: a new setup uses the default place");
            }
            // Exercise the real disc settings writer and reader in a temporary data folder, across launcher instances.
            {
                const fs::path tmp = fs::temp_directory_path() / ("launcher-disc-settings-" + std::to_string(processId()));
                std::error_code ec;
                launcher::App first, reopened;
                first.build = reopened.build = tmp;
                bool saved = true;
                for (const core::Title &t : core::kTitles)
                    saved = first.rememberDisc(t, tmp / (std::string(t.id) + ".iso")) && saved;
                for (const core::Title &t : core::kTitles)
                    saved = reopened.savedIso(reopened.titleBuild(t), t) == tmp / (std::string(t.id) + ".iso") && saved;
                check(saved, "disc settings: remembered after reopening, separately for each title");
                fs::remove_all(tmp, ec);
            }
            if (tools)
                check(app.doctor["game"]["id"].str() == app.gameId, std::string("doctor's game: ") + app.title() + ", build folder " +
                                                                       pathText(app.gameBuild()));
            else
                skip("doctor's game");
            const DiscResult missing = checkDisc(app.root / "no-such-disc.iso");
            check(!missing.ok && missing.code == "not_found", "disc check refuses a missing file");
            const DiscResult text = checkDisc(app.root / "README.md");
            check(!text.ok && text.code == "not_iso", "disc check refuses a text file: " + text.message);
            // the window icon made from the disc (model/disc_icon.h): a synthetic .ico, not the game's
            {
                std::vector<uint8_t> icn(discicon::kIcnSize, 0);
                icn[2] = 1;
                const size_t tex = icn.size() - 128 * 128 * 2;
                for (size_t i = 0; i < 128 * 128; ++i) // red 31 in the file's first 64 rows (the bottom of the picture), blue 31 above
                {
                    const uint16_t v = i < 128 * 64 ? 31 : uint16_t(31 << 10);
                    icn[tex + i * 2] = uint8_t(v);
                    icn[tex + i * 2 + 1] = uint8_t(v >> 8);
                }
                std::vector<uint32_t> px;
                const bool ok = discicon::fromIcn(icn, px);
                check(ok && px.size() == size_t(discicon::kOutSize) * discicon::kOutSize, "disc icon: a .ico becomes 256 x 256 pixels");
                auto closeTo = [&](size_t y, uint32_t want) {
                    const uint32_t c = px[y * discicon::kOutSize + 100];
                    return (c >> 24) == 255 && std::abs(int(c >> 16 & 255) - int(want >> 16 & 255)) < 8 &&
                           std::abs(int(c & 255) - int(want & 255)) < 8;
                };
                check(ok && closeTo(discicon::kOutSize - 1, 0xFFFF0000u) && closeTo(0, 0xFF0000FFu),
                      "disc icon: upright (the file's first row is the picture's bottom), 5-bit colour widened to 8");
                std::vector<uint8_t> bad(icn.begin(), icn.end() - 1);
                std::vector<uint32_t> none;
                check(!discicon::fromIcn(bad, none) && !discicon::fromDisc(app.root / "no-such-disc.iso", none), "disc icon: refuses a wrong size and a missing disc");
            }
            // the packaging guard: nothing the launcher bundles or hands on may come from the game (release.h)
            {
                const std::vector<std::string> refused = {"SLUS_209.46", "game/GTA SA.iso", "generated-sa/ee/out_0.cpp",
                                                          "build/elf/SLUS_209.46", std::string("build/") + core::openTitle().program, "mc0/BASLUS-20946GTA50000/x",
                                                          "models/gta3.img", "data/handling.cfg", "audio/SFX/GENRL"};
                const std::vector<std::string> allowed = {"launcher/main.cpp", "tools/build.py", "docs/LAUNCHER.md",
                                                          "LICENSE", "THIRD_PARTY_NOTICES.md", "GTASALauncher.app/Contents/Info.plist"};
                int wrong = 0;
                for (const auto &p : refused)
                    wrong += isGameDerived(p) ? 0 : 1;
                for (const auto &p : allowed)
                    wrong += isGameDerived(p) ? 1 : 0;
                check(wrong == 0, "packaging guard: refuses " + std::to_string(refused.size()) + " game-derived paths, keeps " +
                                      std::to_string(allowed.size()) + " project files");
                // the source copy inside the app (build.py --bundle-source): its own rule
                check(!isGameDerivedSource("Contents/Resources/source/src/disc/sa_disc_id.h") &&
                          !isGameDerivedSource("Contents/Resources/source/game/sa/sa.toml") &&
                          !isGameDerivedSource("Contents/Resources/source/tools/generated_command.txt") &&
                          isGameDerivedSource("Contents/Resources/source/generated/ee/out_0.cpp") &&
                          isGameDerivedSource("Contents/Resources/source/generated-sa/ee/out_0.cpp") &&
                          isGameDerivedSource("Contents/Resources/source/build/elf/SLUS_209.46") &&
                          isGameDerivedSource("Contents/Resources/source/x/game.iso"),
                      "packaging guard: the app's source copy keeps code, refuses discs, executables, generated code");
                std::vector<std::string> offenders;
                const bool clean = bundleIsClean(exePath(), offenders);
                check(clean, clean ? "this launcher carries no game files (" + pathText(bundleRoot(exePath()).filename()) + ")"
                                   : "the launcher's bundle holds game files: " + offenders.front());
            }
            // the Mobile page's error codes all have plain words (tools/phone.py, tools/ios.py); nothing is built or installed
            if (core::kGame.gamePages || core::kGame.phoneApp)
            {
                int unknown = 0;
                std::string which; // dup-ok: a list of error codes; only the shape of a string list is the same
                // (the codes tools/phone.py, tools/android.py, tools/android_doctor.py and tools/ios.py die with; tools/android_tools_check.py
                // and this list are the two ends of one contract)
                for (const char *code : {"no_device", "many_devices", "pack_mismatch", "no_xcode", "no_ios_sdk", "xcode_licence",
                                         "not_set_up", "provision_failed", "no_app", "ios_developer_mode", "ios_untrusted",
                                         "ios_locked", "ios_failed", "not_macos", "no_app_file", "app_file", "no_profile", "is_simulator", "stale_generated",
                                         "no_space", "device_unauthorized", "device_offline", "device_no_permissions",
                                         "device_recovery", "device_bootloader", "device_authorizing", "device_connecting",
                                         "device_unsupported", "licences_pending", "licences_failed", "sdk_package_failed",
                                         "dependency_failed", "key_error", "no_release_key", "no_apk", "no_pack", "no_adb",
                                         "adb_failed", "push_incomplete", "no_app_folder", "no_android_sdk", "no_android_ndk",
                                         "no_glslang", "no_disc", "wrong_disc", "no_generated_code", "android_failed"})
                    if (std::string(errorHelp(code).title) == errorHelp("no-such-code").title)
                        ++unknown, which += std::string(" ") + code;
                const auto hasTool = [&app](const char *name) { // the game's own, or the shared one
                    return fs::is_regular_file(app.root / core::kGame.toolsFolder / name) || fs::is_regular_file(app.root / "tools" / name);
                };
                if (tools)
                    check(unknown == 0 && hasTool("ios.py") && hasTool("phone.py"),
                          "Mobile: tools/phone.py, tools/ios.py and their error codes" + which);
                else
                    skip("Mobile: tools/phone.py, tools/ios.py and their error codes");
            }
            // the problem report (tools/report.py) into a temporary folder: made, with its manifest, and no user name in
            // its summary
            if (!tools)
                skip("report.py");
            else
            {
                const fs::path out = fs::temp_directory_path() / ("sa-report-selftest-" + std::to_string(processId()) + ".zip");
                Process p;
                Process::Options options;
                options.cwd = app.root;
                options.env = env;
                options.env.push_back({"SA_PROGRESS", "json"});
                options.env.push_back({"RECOMP_GAME", core::kGame.id}); // which game a shared tool works for (tools/games.py)
                if (core::kGame.progressEnv)
                    options.env.push_back({core::kGame.progressEnv, "json"});
                std::vector<std::string> argv = tool("report.py");
                argv.push_back(pathText(out));
                std::string err;
                Json result;
                if (p.start(argv, options, err) && p.wait() == 0)
                    for (const auto &line : p.takeLines())
                        if (line.rfind(core::kGame.eventPrefix, 0) == 0)
                        {
                            bool ok = false;
                            Json e = Json::parse(line.substr(std::string_view(core::kGame.eventPrefix).size()), &ok);
                            if (ok && e.has("result"))
                                result = e;
                        }
                std::error_code ec;
                const std::string user = sa_home::env(launcher::os::kWindows ? "USERNAME" : "USER");
                const std::string summary = result["summary"].str();
                bool manifest = false;
                for (size_t i = 0; i < result["contents"].size(); ++i)
                    manifest |= result["contents"][i].str() == "MANIFEST.txt";
                if (!caps().hasReportPanel) // a game's own report: the zip alone
                    check(fs::is_regular_file(out, ec) && result["result"].str() == "ok", "report.py: the zip is made");
                else
                    check(fs::is_regular_file(out, ec) && manifest && !summary.empty() &&
                          (user.size() < 3 || summary.find(user) == std::string::npos),
                          "report.py: " + std::to_string(int(result["files"].num())) + " files, manifest, summary without the user name");
                fs::remove(out, ec);
            }
            // the Mods page without Python (model/mods_native.h), in a scratch folder: where there are no tools to run
            // (--caps mobile) and with --native-mods; on a desktop that runs tools/mods.py, tools/mods_parity_check.py compares them
            if (app.nativeMods())
            {
                namespace mn = launcher::modsnative;
                std::error_code ec;
                const fs::path tmp = fs::temp_directory_path() / ("sa-mods-selftest-" + std::to_string(processId()));
                fs::remove_all(tmp, ec);
                fs::create_directories(tmp / "src" / "Test Car" / "models", ec);
                for (const char *f : {"car.dff", "car.txd"})
                    std::ofstream(tmp / "src" / "Test Car" / "models" / f, std::ios::binary) << std::string(300, 'x');
                const fs::path mods = tmp / "mods";
                auto count = [&](const mn::Outcome &o, const std::string &name, bool *enabled = nullptr) {
                    bool ok = false;
                    const Json j = Json::parse(o.json, &ok);
                    int n = 0;
                    for (size_t i = 0; ok && i < j["mods"].size(); ++i)
                        if (j["mods"][i]["name"].str() == name)
                        {
                            ++n;
                            if (enabled)
                                *enabled = j["mods"][i]["enabled"].boolean();
                        }
                    return n;
                };
                const mn::Outcome empty = mn::run(mods, {"list"});
                check(empty.ok && count(empty, "Test Car") == 0, "native mods: list of a folder that is not there yet");
                const mn::Outcome installed = mn::run(mods, {"install", pathText(tmp / "src" / "Test Car")});
                check(installed.ok, "native mods: install a folder" + (installed.ok ? "" : ": " + installed.errorMessage));
                bool enabled = false;
                const mn::Outcome listed = mn::run(mods, {"list"});
                check(listed.ok && count(listed, "Test Car", &enabled) == 1 && enabled, "native mods: the installed mod is listed, on");
                bool off = true;
                const mn::Outcome disabled = mn::run(mods, {"disable", "Test Car"});
                check(disabled.ok && count(mn::run(mods, {"list"}), "Test Car", &off) == 1 && !off, "native mods: disable");
                const mn::Outcome missingMod = mn::run(mods, {"enable", "No Such Mod"});
                check(!missingMod.ok && missingMod.errorCode == "no_mod", "native mods: an unknown mod is refused (" + missingMod.errorCode + ")");
                const mn::Outcome removed = mn::run(mods, {"remove", "Test Car"});
                check(removed.ok && count(mn::run(mods, {"list"}), "Test Car") == 0, "native mods: remove");
                fs::remove_all(tmp, ec);
            }
            // the game pack's status (model/pack_status.h) on a scratch folder, and the two ways Play starts the game
            // (model/game_launcher.h); tools/pack_status_check.py has the import and the refusals on real packs
            {
                namespace pk = launcher::pack;
                std::error_code ec;
                const fs::path tmp = fs::temp_directory_path() / ("sa-pack-selftest-" + std::to_string(processId()));
                fs::remove_all(tmp, ec);
                fs::create_directories(tmp, ec);
                pk::Expect expect;
                expect.abi = "selftest-abi";
                check(pk::inspect(tmp, expect).state == pk::State::None, "game pack: an empty folder is no pack");
                std::ofstream(tmp / expect.library, std::ios::binary) << "\x7f" "ELF" << std::string(60, 'x');
                const auto info = [&](const std::string &abi, int size) {
                    return "{\"format\": 1, \"game\": \"" + expect.game + "\", \"abi\": \"" + abi + "\", \"elf_sha1\": \"" + expect.elfSha1 +
                           "\", \"library\": \"" + expect.library + "\", \"size\": " + std::to_string(size) + ", \"sha256\": \"00\"}";
                };
                std::ofstream(tmp / "pack.json") << info("selftest-abi", 64);
                const pk::Status ready = pk::inspect(tmp, expect);
                check(ready.state == pk::State::Ready && ready.size == 64, "game pack: ready (" + pk::line(ready) + ")");
                const pk::Status deep = pk::inspect(tmp, expect, true);
                check(deep.state == pk::State::Bad && deep.code == "damaged", "game pack: the deep check reads the library's checksum");
                std::ofstream(tmp / "pack.json") << info("another-abi", 64);
                check(pk::inspect(tmp, expect).state == pk::State::Old, "game pack: made for another version is old");
                std::ofstream(tmp / "pack.json") << info("selftest-abi", 65);
                check(pk::inspect(tmp, expect).code == "size", "game pack: a size that is not the file's is damaged");
                fs::remove_all(tmp, ec);

                launcher::GameLaunch seen;
                bool entered = false;
                launcher::setHandoverHooks({[&](const launcher::GameLaunch &l, std::string &) { seen = l; entered = true; return true; }, {}, {}, {}});
                auto handover = launcher::makeHandoverLauncher();
                std::string why;
                launcher::GameLaunch go;
                go.disc = "disc.iso";
                go.env = {{"SA_HOME", "x"}};
                check(handover->start(go, why) && entered && seen.disc == go.disc && seen.env.size() == 1 && handover->running(),
                      "game launcher: a handover gives the platform the launch and runs until the platform says otherwise");
                launcher::setHandoverHooks({});
                check(!launcher::makeHandoverLauncher()->start(go, why) && !why.empty(),
                      "game launcher: a handover with no platform hook says so (" + why + ")");
                check(std::string(launcher::makeGameLauncher(launcher::Caps::desktop())->name()) == "spawn" &&
                          std::string(launcher::makeGameLauncher(launcher::Caps::mobile())->name()) == "handover",
                      "game launcher: the desktop's caps spawn, the phone's hand over");
#ifndef _WIN32
                {
                    // documents (model/documents.h): a picked address is opened through the platform's hook and read as a path
                    namespace dc = launcher::documents;
                    check(dc::isUri("content://a/b") && !dc::isUri("/a/b") && !dc::isUri("relative/file.iso") && !dc::isUri("C:\\x"),
                          "documents: an address is told from a path");
                    check(dc::openable("/tmp/x.iso") == fs::path("/tmp/x.iso") && dc::openable("content://a/b") == fs::path("content://a/b"),
                          "documents: with no hook a path and an address stay as they are");
                    int asked = 0;
                    dc::Hooks hooks;
                    hooks.openFd = [&](const std::string &uri) { ++asked; return uri == "content://a/disc" ? ::open("/dev/null", O_RDONLY) : -1; };
                    hooks.name = [](const std::string &) { return std::string("sa.iso"); };
                    dc::setHooks(hooks);
                    const fs::path opened = dc::openable("content://a/disc");
                    check(asked == 1 && opened.string().rfind("/proc/self/fd/", 0) == 0, "documents: an address becomes a descriptor's path (" + opened.string() + ")");
                    check(dc::openable("content://a/other") == fs::path("content://a/other"), "documents: an address that can't be opened stays as it is");
                    check(dc::displayName("content://a/disc") == "sa.iso" && dc::displayName("/x/y/z.iso") == "z.iso", "documents: the provider's name, or the file's");
                    dc::setHooks({});
                }
#endif
            }
            // the renderer and the fonts, offscreen (a GPU, or WARP without one)
            std::string renderError;
            const bool rendered = render::rendererInit(nullptr, 64, 64, renderError) && render::fontsInit(renderError);
            // SA_SELFTEST_NO_GPU=1 (CI on a virtual Mac without a Metal device): a missing renderer is reported, not failed
            if (!rendered && sa_env::is1("SA_SELFTEST_NO_GPU"))
                std::printf("[skip] renderer: %s (SA_SELFTEST_NO_GPU)\n", renderError.c_str());
            else
                check(rendered, rendered ? "renderer: " + render::rendererStats.api + " (" + render::rendererStats.adapter +
                                               "), " + render::fontRasterizer()
                                         : "renderer: " + renderError);
            render::fontsShutdown();
            render::rendererShutdown();
            // the bundled UI font (a phone's build): a TrueType file of a believable size
            if (size_t fontSize = 0; const unsigned char *font = core::bundledUiFont(fontSize))
                check(fontSize > 100000 && font[0] == 0 && font[1] == 1 && font[2] == 0 && font[3] == 0,
                      "bundled UI font: Inter, " + std::to_string(fontSize) + " bytes");
            std::printf("%s\n", failed ? "self-test FAILED" : "self-test ok");
            return failed ? 1 : 0;
        }
        std::fprintf(stderr, "usage: GTASALauncher [--check | --prepare [--android] [--phone] [--dry-run] | --home | --migrate "
                             "[--dry-run] | --phone | --play | --self-test] [--iso PATH] [--out FILE]\n");
        return 1;
    }

    // ---- the window ------------------------------------------------------------------------------------------------

    struct Shots
    {
        int uiSize = 0; // --ui-size
        std::string path, screen, demo, then, action, iso, pickBuildDir, theme, mobileFixture;
        bool printState = false; // --state: after the picture, one line of where the window is (screens::state)
        std::string hits;        // --hits FILE: the widgets of the pictured frame (ui::frameHits)
        std::string fakeTask, fakeKind = "task_test"; // --fake-task SCRIPT [--fake-kind K]: a task started over the page, dismissed when it ends
        double wait = 3.0, every = 0, at = 1.0, clock = 0;
        int frames = 0;
        int width = 1100, height = 700;
        float scale = 1;
    };

    constexpr int kWidth = 1100, kHeight = 700, kMinWidth = 920, kMinHeight = 600;
    constexpr float kMaxFrameDt = 0.1f; // a hitch or a breakpoint doesn't jump animations

    struct Loop
    {
        App *app = nullptr;
        const Shots *shots = nullptr;
        double lastTime = 0;
        bool resumed = true;     // woke from sleeping: assume one refresh for dt
        bool timedWake = false;  // the sleep ended on its timeout: one frame (no settle frame, unlike input)
        int settleFrames = 0;
        bool stats = false;
        double fixedTime = 0;    // screenshots: a fixed 60 Hz clock
        double realStart = 0;    // screenshots: when the first frame ran (real time)
        float cpuMs = 0, intervalMs = 0, renderMs = 0; // the frame, and the renderer's part of it (upload + submit)
        long long frames = 0;
        double cpuTotalMs = 0, cpuMaxMs = 0, renderTotalMs = 0;
    };
    Loop g_loop;

    void drawStats()
    {
        using namespace render;
        const Layer previous = setLayer(Layer::Overlay);
        const float s = ui::state.scale;
        const core::Rect box{draw.width - 236 * s, 52 * s, 220 * s, 92 * s};
        rect(box, core::rgb(0x000000, 190), 8 * s);
        char lines[4][96];
        std::snprintf(lines[0], sizeof(lines[0]), "frame %.2f ms (%.2f render), %.1f apart", g_loop.cpuMs, g_loop.renderMs,
                      g_loop.intervalMs);
        std::snprintf(lines[1], sizeof(lines[1]), "%d instances, %d draw, %zu B up", rendererStats.instances,
                      rendererStats.drawCalls, rendererStats.uploadBytes);
        std::snprintf(lines[2], sizeof(lines[2]), "atlas %d, %s", atlas.size, rendererStats.warp ? "WARP" : "GPU");
        std::snprintf(lines[3], sizeof(lines[3]), "%.0f Hz, scale %.2f%s", platform::window.refreshHz, s,
                      platform::window.reducedMotion ? ", reduced motion" : "");
        for (int i = 0; i < 4; ++i)
            drawText(kFontMono, 11.5f * s, box.x + 10 * s, box.y + (20 + 19 * i) * s, core::rgb(0xD8F5EE), lines[i]);
        setLayer(previous);
    }

    void runFrame()
    {
        Loop &L = g_loop;
        const double start = platform::now();
        double dt;
        if (L.shots)
        {
            // a fixed 60 Hz clock (the same picture every run); a real build runs on real time
            dt = 1.0 / 60.0;
            // [launcher] Past --wait the picture waits for things that take real time (the doctor's answer, a tool's process):
            // the clock stands still meanwhile, so the picture's time (Home's scene behind a page) does not depend on how long
            // they took (it did: the same fixture gave a different picture each run). Single pictures only.
            const Shots &sh = *L.shots;
            const bool single = sh.action.empty() && sh.frames == 0 && sh.every <= 0 && g_display.shotTimes.empty();
            const bool realTime = L.app && (!L.app->doctorDone || L.app->doctorRunning || L.app->catalogueRefreshing() || (L.app->busy() && L.app->task->process) || screens::multiplayerAsking() || screens::libraryDownloadsPending() ||
                                            achievements::isBusy()); // a sign-in or a list on its way takes real time too
            if (L.realStart <= 0)
                L.realStart = start;
            if (single && realTime && L.fixedTime >= sh.wait && start - L.realStart < 600) // never forever: 10 min of real time at most
                dt = 0;
            L.fixedTime = sh.action.empty() ? L.fixedTime + dt : std::max(L.fixedTime + dt, start);
        }
        else
        {
            dt = start - L.lastTime;
            L.intervalMs = float(dt * 1000.0);
            // after sleeping, the gap says nothing about how long this frame will be on screen: one refresh
            if (L.resumed)
                dt = 1.0 / platform::window.refreshHz;
        }
        L.lastTime = start;
        L.resumed = false;
        L.timedWake = false;
        // an immediate-mode UI settles a frame after input (a click can change what is drawn above it)
        if (platform::window.needsRedraw)
            L.settleFrames = 1;
        else if (L.settleFrames > 0)
            --L.settleFrames;
        platform::window.needsRedraw = false;

        // the display's scale times the interface size: both can change between two frames; glyphs rasterise again
        if (const float scale = screens::interfaceScale(*L.app); scale != ui::state.scale)
        {
            ui::state.scale = scale;
            render::fontsClearCache();
        }
        const double wall = L.shots ? L.fixedTime : start;
        L.app->update(wall);
        if (platform::input.key(platform::kKeyF12 - 1) && platform::input.ctrl && platform::input.shift)
            L.stats = !L.stats;
        if (platform::input.key(platform::kKeyF12 - 2) && platform::input.ctrl && platform::input.shift)
            render::rendererSimulateDeviceLoss(); // Ctrl+Shift+F10: as after a driver reset
        if (L.shots)
        {
            platform::input.padActivate = false;
            platform::pad::playTestScript(L.fixedTime); // deterministic offscreen controller input
            applyViews(g_display.origin < 0 ? 0.0 : L.fixedTime - g_display.origin);
#ifdef SA_LAUNCHER_SDL3
            if (platform::sdl3::testScriptActive())
                platform::sdl3::testFeed(L.fixedTime); // the finger through SDL's events
            else
#endif
                feedScript(L.fixedTime); // a --touch-script's finger, as this frame's mouse
        }
#ifdef __ANDROID__
        { // the activity's surface comes and goes (background, a turn): the renderer is told when the window changed
            static void *window = nullptr;
            if (void *now = platform::nativeHandle(); now != window)
            {
                window = now;
                render::rendererSetNativeWindow(now);
            }
        }
#endif
        platform::touchFrame();
        ui::routePadTyping();
        auto layoutPass = [&](float step) {
            render::fontsBeginFrame();
            render::beginFrame(float(platform::window.width), float(platform::window.height));
            ui::beginFrame(step, wall);
            screens::frame(*L.app);
            ui::drawPadTyping();
            if (L.stats)
                drawStats();
            ui::endFrame();
        };
        layoutPass(std::min(float(dt), kMaxFrameDt));
        if (ui::state.relayout)
        {
            // the window changed shape and something (a scrolled list) only knew once it was laid out: draw the frame
            // again for the new shape, with the input of this frame already used and no time passing
            platform::pad::endPadFrame();
            platform::endFrame();
            platform::input.touches.clear();
            layoutPass(0.0f);
        }
        platform::pad::endPadFrame();
        platform::endFrame();
        render::endFrame();
        const double renderStart = platform::now();
        render::rendererRender(screens::clearColor(), platform::window.width, platform::window.height);
        const double end = platform::now();
        L.renderMs = float((end - renderStart) * 1000.0);
        L.renderTotalMs += L.renderMs;
        L.cpuMs = float((end - start) * 1000.0);
        L.frames++;
        L.cpuTotalMs += L.cpuMs;
        L.cpuMaxMs = std::max(L.cpuMaxMs, double(L.cpuMs));
    }

    constexpr double kPadWait = 0.03; // seconds between two looks at the gamepads (platform/pad.h)

    bool wantsFrame()
    {
        const double now = g_loop.shots ? g_loop.fixedTime : platform::now();
        return platform::window.needsRedraw || g_loop.settleFrames > 0 || ui::state.animating || g_loop.timedWake ||
               (ui::state.wakeAt > 0 && now >= ui::state.wakeAt);
    }

#if !defined(__ANDROID__) && !defined(SA_LAUNCHER_SDL3)
    // the launcher's own file dialog (screens/file_picker.h): the frames and the sleeping of launcherMain's loop until it closes
    bool ownPicker(const platform::PickRequest &request, std::filesystem::path &out)
    {
        platform::input.padActivate = false;
        screens::openFilePicker(request);
        while (screens::filePickerOpen())
        {
            platform::pumpEvents();
            const bool pad = platform::window.focused && !platform::window.minimized && !g_loop.app->gameRunning;
            platform::pad::feedPads(platform::now(), pad, true);
            if (platform::window.quitRequested) // stays set: the main loop asks and closes
                screens::cancelFilePicker();
            else if (platform::window.minimized || !wantsFrame())
            {
                double timeout = 1.0; // a tool's clock, a build's progress behind the dialog
                if (ui::state.wakeAt > 0 && !platform::window.minimized)
                    timeout = std::clamp(ui::state.wakeAt - platform::now(), 0.0, timeout);
                platform::waitForEvents(pad ? std::min(timeout, kPadWait) : timeout);
                g_loop.resumed = true;
                g_loop.timedWake = !platform::window.minimized && (!pad || platform::now() - g_loop.lastTime >= timeout);
            }
            else
            {
                render::rendererWaitForFrame();
                platform::pumpEvents();
                runFrame();
                render::rendererPresent(true);
            }
        }
        return screens::filePickerResult(out);
    }
#endif

    // frames Win32's modal loops ask for (the window dragged or resized, a file dialog up)
    void modalFrame()
    {
        render::rendererWaitForFrame();
        runFrame();
        render::rendererPresent(true);
    }

    std::string numbered(const std::string &path, int index)
    {
        char suffix[16];
        std::snprintf(suffix, sizeof(suffix), "-%03d", index);
        const size_t dot = path.rfind('.');
        return path.substr(0, dot) + suffix + (dot == std::string::npos ? "" : path.substr(dot));
    }

    bool saveShot(const std::string &path)
    {
        std::vector<uint8_t> rgba;
        int w = 0, h = 0;
        if (!render::rendererReadback(rgba, w, h) || !core::writePng(pathFrom(path), w, h, rgba.data()))
        {
            std::fprintf(stderr, "error: could not save %s\n", path.c_str());
            return false;
        }
        std::printf("screenshot: %s (%.1f s)\n", path.c_str(), g_loop.fixedTime);
        return true;
    }

    // --hits FILE: one line per widget of the frame just drawn (tab-separated; tabs / line breaks in a label become spaces)
    void writeHits(const std::string &file)
    {
        auto clean = [](std::string t) {
            for (char &c : t)
                if (c == '\t' || c == '\n' || c == '\r')
                    c = ' ';
            return t;
        };
        std::ofstream out(pathFrom(file), std::ios::binary | std::ios::trunc);
        for (const ui::Hit &h : ui::frameHits())
            out << clean(h.path) << '\t' << clean(h.label) << '\t' << h.r.x << ' ' << h.r.y << ' ' << h.r.w << ' ' << h.r.h << '\t'
                << (h.enabled ? 1 : 0) << '\n';
        if (!out)
            std::fprintf(stderr, "error: can't write %s\n", file.c_str());
    }

    // [sa] Keep the DiscTailor icon when a disc is selected. The optional old desktop
    // behaviour reads the disc on a worker and only changes the live window icon.
    void updateDiscIcon(const App &app)
    {
        static const bool enabled = sa_env::flag("SA_LAUNCHER_DISC_ICON", !core::kGame.transitionToLibrary);
        if (!enabled || phone::libraryHost())
            return;
        static fs::path started;
        static std::future<std::vector<uint32_t>> job;
        if (job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            const std::vector<uint32_t> px = job.get();
            if (px.empty())
                std::fprintf(stderr, "[icon] no icon read from the disc: keeping the app's icon\n");
            else
            {
                platform::setWindowIcon(px.data(), discicon::kOutSize, discicon::kOutSize);
                std::fprintf(stderr, "[icon] window icon set from the disc\n");
            }
        }
        if (!caps().hasGamePages || job.valid() || !app.disc.ok || app.iso.empty() || documents::isUri(app.iso) || app.iso == started)
            return;
        started = app.iso;
        job = std::async(std::launch::async, [iso = app.iso] {
            std::vector<uint32_t> px;
            if (!discicon::fromDisc(iso, px))
                px.clear();
            return px;
        });
    }

    constexpr int kNoWindow = -1; // gui() under recomp_play: the launcher window could not open

    int gui(const Shots *shots, bool stats, bool hidden = false, double quitAfter = -1, const std::string &iso = {})
    {
        // an error before the window is there: a box, unless RecompLauncher's Play waits for a game
        const auto cannotOpen = [&](const std::string &text) {
            if (shots || recomp_play::active)
                std::fprintf(stderr, "error: %s\n", text.c_str());
            else
                platform::errorBox(text);
            return recomp_play::active ? kNoWindow : 1;
        };
        App app;
        const bool keep = shots && !sa_env::is1("SA_LAUNCHER_SAVE_SETTINGS"); // a check with a data home of its own may write it
        app.keepSettings = keep; // a screenshot (its game, its theme) never writes launcher.ini
        std::string error;
        if (!app.init(error))
        {
#if defined(__APPLE__) && !defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
            // On a clean Mac, even /usr/bin/python3 can be Apple's installer stub. Offer recovery before any Python runs.
            if (!shots && !hidden && !recomp_play::active && !std::getenv("SA_LAUNCHER_NO_DIALOGS") && caps().runsTools &&
                (!app.root.empty() || !app.bundledSource.empty()) && !launcher::macCommandLineTools())
            {
                i18n::init("system", "", launcher::systemLanguage());
                if (!launcher::recoverMacCommandLineTools())
                    return 1;
                if (!app.init(error))
                    return cannotOpen(error);
            }
            else
#endif
                return cannotOpen(error);
        }
        if (!openAskedTitle(app))
            return 2;
        if (!iso.empty())
            app.chooseDisc(pathFrom(iso));
        if (recomp_play::active && !fs::is_regular_file(app.gameProgram()))
        {
            std::fprintf(stderr, "The game isn't built yet: press Set Up again.\n");
            return recomp_play::kExitNotBuilt;
        }
        if (!shots && caps().spawnsGame && !sa_env::isNonEmpty("DT_BOOTSTRAP"))
            app.takeGameEnd();
        if (!shots && !hidden)
            app.checkAnnouncements(false);
        if (!shots && !hidden && !phone::libraryHost())
        {
            if (!sa_env::isNonEmpty("DT_BOOTSTRAP"))
                app.checkNews();             // "New in X.Y.Z" once after an update (docs/LAUNCHER.md)
            // Only persistent desktop packages may advertise their own location.
            // Do not claim development worktrees, translocated apps or mounted AppImages.
            if (caps().runsTools && !recomp_play::active && !app.bundledSource.empty() &&
                !sa_env::isNonEmpty("APPIMAGE") && pathText(exePath()).find("/AppTranslocation/") == std::string::npos)
                for (const auto &entry : core::library::titles)
                    if (std::string_view(entry.id) == core::openTitle().id && library::registered(entry).empty())
                    {
                        std::string ignored;
                        library::registerLauncher(entry, exePath(), ignored);
                        break;
                    }
            if (!sa_env::isNonEmpty("DT_BOOTSTRAP") && !recomp_play::active)
                library::discoverCompanions(app.root);
            screens::startLauncherCheck(app);
            if (!sa_env::isNonEmpty("DT_BOOTSTRAP"))
                app.startUpdateCheck(false); // at most once a day, in the background, never blocks (docs/LAUNCHER.md)
        }
        g_loop.app = &app;
        g_loop.shots = shots;
        g_loop.stats = stats;
        if (shots)
        {
            // no window: a fixed size and scale, drawn into a texture
            platform::window.width = int(float(shots->width) * shots->scale);
            platform::window.height = int(float(shots->height) * shots->scale);
            platform::window.dpiScale = shots->scale;
            platform::window.refreshHz = 60;
            platform::window.reducedMotion = false;
            app.keepSettings = keep; // the screenshot's theme and game stay out of launcher.ini
            app.settings.theme = shots->theme == "light" ? "light" : "dark";
            if (shots->uiSize > 0)
                app.settings.uiSize = shots->uiSize;
            if (!shots->iso.empty())
                app.chooseDisc(pathFrom(shots->iso));
            if (!shots->mobileFixture.empty() && !app.loadMobileFixture(pathFrom(shots->mobileFixture)))
            {
                std::fprintf(stderr, "error: can't read the fixture %s\n", shots->mobileFixture.c_str());
                return 1;
            }
        }
        else if (!platform::init("DiscTailor", g_display.viewW > 0 ? g_display.viewW : kWidth,
                                 g_display.viewH > 0 ? g_display.viewH : kHeight,
                                 g_display.viewW > 0 ? std::min(kMinWidth, g_display.viewW) : kMinWidth,
                                 g_display.viewH > 0 ? std::min(kMinHeight, g_display.viewH) : kMinHeight, error))
            return cannotOpen(error);
        if (recomp_play::active && hidden && sa_env::is1("SA_LAUNCHER_TEST_NO_WINDOW")) // a test: as without a display
            return platform::shutdown(), kNoWindow;
        // Linux: a hidden run draws offscreen - presenting to a window that is never shown can block forever (Wayland's
        // FIFO waits for a frame callback that never comes); Windows presents to its hidden window as before
#ifdef _WIN32
        // (a scripted test may run where no screen is, as a service: no swap chain there)
        void *target = shots || (hidden && sa_env::isNonEmpty("SA_PLAY_SCRIPT")) ? nullptr : platform::nativeHandle();
#else
        void *target = shots || hidden ? nullptr : platform::nativeHandle();
#endif
        if (!render::rendererInit(target, platform::window.width,
                                  platform::window.height, error) ||
            !render::fontsInit(error))
        {
            const int code = cannotOpen(error);
            if (recomp_play::active)
                platform::shutdown();
            return code;
        }
        bool graphicsUp = true;
        Process::setWakeHook(platform::wake);
        platform::setModalFrame(modalFrame);
#if !defined(__ANDROID__) && !defined(SA_LAUNCHER_SDL3)
        if (!hidden && !shots)
            platform::setOwnPicker(ownPicker);
#endif
        ui::state.scale = screens::interfaceScale(app);
        ui::recordHits(shots && !shots->hits.empty());
        applyDisplay();

        screens::Options options;
        options.screenshot = shots != nullptr;
        if (shots)
        {
            options.screen = shots->screen;
            options.demo = shots->demo;
            options.clock = shots->clock;
        }
        ui::state.wall = shots ? 0 : platform::now();
        // Paste in a text field reads the system clipboard (a picture test sets SA_LAUNCHER_TEST_CLIPBOARD: its own text, the real
        // clipboard is never touched); a picture made without a window never draws a password as text
        ui::setPasteSource([]() -> std::string {
            if (const char *t = std::getenv("SA_LAUNCHER_TEST_CLIPBOARD"))
                return t;
            return launcher::pasteText();
        });
        ui::setSecretsMasked(shots != nullptr);
        screens::init(app, options);
        if (g_libraryConfigure && !shots && !hidden)
            screens::openSheet(screens::Sheet::Settings);
        else if (g_openLibrary && (!shots || shots->screen.empty()))
            screens::openLibraryCard(g_libraryGame);

        // the first frame is drawn before the window appears: it never flashes empty
        g_loop.lastTime = platform::now();
        render::rendererWaitForFrame();
        runFrame();
        render::rendererPresent(true);
        if (!shots && !hidden)
            platform::show();
        screens::gamewindow::noWindow = hidden;
        // behind the game the launcher needs no graphics card: its device, its fonts and their atlas go, and come back with a frame drawn
        screens::gamewindow::graphics = [&](bool on) {
            if (on == graphicsUp)
                return true;
            if (!on)
            {
                render::fontsShutdown();
                render::rendererShutdown();
                return !(graphicsUp = false);
            }
            std::string why;
            if (!render::rendererInit(target, platform::window.width, platform::window.height, why) || !render::fontsInit(why))
            {
                std::fprintf(stderr, "the launcher's graphics did not come back: %s\n", why.c_str());
                render::fontsShutdown();
                render::rendererShutdown();
                return false;
            }
            graphicsUp = true;
            g_loop.resumed = true;
            render::rendererWaitForFrame();
            runFrame();
            render::rendererPresent(true);
            return true;
        };
        if (recomp_play::active)
        {
            recomp_play::noteWindow("open");
            recomp_play::catchSignals();
            if (!hidden && sa_env::strOr("RECOMPLAUNCHER_MODE") == "bigpicture" && !platform::window.maximized)
                platform::toggleMaximize();
        }
        if (shots)
            platform::pad::setTestScript(sa_env::strOr("SA_LAUNCHER_PAD_SCRIPT"));
        else if (hidden)
            platform::pad::setTestScript(sa_env::strOr("SA_PLAY_SCRIPT"));
        double scriptTime = 0, scriptNow = platform::now(); // stands still while the game, a task or the first check runs
        const double cpuAtStart = processCpuSeconds(), timeAtStart = platform::now();
        const long long framesAtStart = g_loop.frames;

        bool startedAction = false, switched = false, fakeStarted = false, fakeDismissed = false;
        double fakeEnded = -1;
        int shotIndex = 0, framesSaved = 0;
        int thumbsIdle = 0; // frames since the thumbnail worker last had a read (--async-thumbs: the picture waits for them)
        double lastShot = -1e9, framesFrom = 0;
        launcher::autostart::Once autoStart;
        while (!screens::closing())
        {
            const bool enabled = app.settings.autoStart[&core::openTitle() - core::kTitles];
            const bool allowed = !g_openLibrary && g_allowAutoStart && !screens::libraryPage(screens::shell.sheet) &&
                                 !hidden && !shots && !app.partTab &&
                                 app.updateNote.empty() && !sa_env::is1("SA_UPDATE_JUST_UPDATED") &&
                                 !sa_env::is1("PS2X_HIDDEN") && !sa_env::isNonEmpty("SA_PLAY_SCRIPT") &&
                                 !sa_env::is1("SA_KEEP_SETTINGS");
            const bool checking = app.busy() || app.doctorRunning || (caps().runsTools && (!app.doctorDone || app.doctorCached));
            const bool ready = app.disc.ok && app.next() == "play" && app.missingFix().second <= app.settings.playedWithoutFix;
            if (autoStart.consider(allowed, enabled, checking, ready) == launcher::autostart::Action::Play)
                screens::play(app, nullptr, 0, true); // warnings remain; never run optional preparation automatically
            if (shots)
            {
                const double t = g_loop.fixedTime;
                if (!shots->pickBuildDir.empty() && !startedAction && app.doctorDone && !app.doctorCached)
                {
                    startedAction = true; // as if the folder dialog had answered
                    app.startBuildDirCheck(pathFrom(shots->pickBuildDir));
                }
                if (shots->action == "build" && !startedAction && app.doctorDone && !app.doctorCached)
                {
                    startedAction = true;
                    app.startBuild();
                }
                // --fake-task: a task over the page that is showing (the tools/launcher_mobile_page_check.py's way to see a page come
                // back from a task): started when the page has settled, dismissed a moment after it ends, as a click on OK would
                if (!shots->fakeTask.empty() && !fakeStarted && t >= 0.8 && app.doctorDone && !app.busy())
                {
                    fakeStarted = true;
                    app.startTaskTest(shots->fakeTask, shots->fakeKind);
                }
                if (fakeStarted && !fakeDismissed && !app.task && t >= 1.0)
                    fakeDismissed = true; // a task that ends well can clear itself (the Android install): nothing to dismiss
                if (fakeStarted && !fakeDismissed && app.task && app.task->finished)
                {
                    if (fakeEnded < 0)
                        fakeEnded = t;
                    if (t - fakeEnded >= 1.2)
                    {
                        fakeDismissed = true;
                        app.dismissTask();
                    }
                }
                if (!shots->then.empty() && !switched && t >= shots->at)
                {
                    switched = true;
                    screens::show(app, shots->then);
                    framesFrom = t;
                }
                runFrame();
                thumbsIdle = launcher::thumbs::busy() ? 0 : thumbsIdle + 1;
                const double now = g_loop.fixedTime;
                if (g_display.origin < 0 && app.doctorDone && !app.doctorRunning)
                    g_display.origin = now; // --viewport-script and --shot-at count from here
                // frames of an animation: from the start, or from the switch
                if (shots->frames > 0 && (shots->then.empty() || switched) && framesSaved < shots->frames && now >= framesFrom)
                {
                    saveShot(numbered(shots->path, framesSaved++));
                    if (framesSaved == shots->frames)
                        break;
                    continue;
                }
                if (!g_display.shotTimes.empty())
                {
                    // --shot-at: a picture at each of the times (the first frame at or after it)
                    if (g_display.origin < 0)
                        platform::sleepFor(0.005);
                    else if (shotIndex < int(g_display.shotTimes.size()) &&
                             now - g_display.origin >= g_display.shotTimes[size_t(shotIndex)])
                    {
                        saveShot(numbered(shots->path, shotIndex++));
                        if (shotIndex == int(g_display.shotTimes.size()))
                            break;
                    }
                    continue;
                }
                const bool settled = app.doctorDone && !app.doctorRunning && !app.catalogueRefreshing() && !screens::gameSettingsLoading() && !screens::multiplayerAsking() && !screens::libraryDownloadsPending() && now >= shots->wait && (shots->then.empty() || switched) &&
                                     (shots->fakeTask.empty() || fakeDismissed) && thumbsIdle >= 3 &&
                                     !(app.busy() && (app.task->process || app.nativeJobRuns())); // the sheets' lists (mods.py, backup.py); a demo task has neither
                const bool actionDone = shots->action.empty() ? settled : startedAction && !app.busy() && settled;
                const bool periodic = shots->every > 0 && now - lastShot >= shots->every;
                if (shots->frames == 0 && (periodic || actionDone))
                {
                    saveShot(shots->every > 0 && !actionDone ? numbered(shots->path, shotIndex++) : shots->path);
                    if (!shots->hits.empty()) // --every: each picture's widgets, F.0000.hits beside F-0000.png
                        writeHits(shots->every > 0 && !actionDone ? numbered(shots->hits, shotIndex - 1) : shots->hits);
                    if (shots->printState)
                    {
                        std::printf("state: %s\n", screens::state().c_str());
                        std::printf("catalogue: serial=%ld entries=%zu status=%s\n", launcher::modpacks::serial(), launcher::modpacks::recipes().size(), app.catalogueStatus.c_str());
                        const launcher::thumbs::Stats ts = launcher::thumbs::cacheStats();
                        std::printf("thumbs: entries=%zu reads=%zu evicted=%zu segs=%zu busy=%d\n", ts.entries, ts.reads, ts.evicted, ts.segs,
                                    int(launcher::thumbs::busy()));
                    }
                    lastShot = now;
                    if (actionDone)
                        break;
                }
                // the model runs on real time (the tools take theirs); keep a modest pace while waiting on them
                if (!actionDone && app.doctorRunning)
                    platform::sleepFor(0.005);
                if (app.busy() && (app.task->process || app.nativeJobRuns()))
                    platform::sleepFor(0.02);
                if (now > 3600 * 3)
                    break;
                continue;
            }

            if (quitAfter > 0 && platform::now() - timeAtStart >= quitAfter)
                break;
            platform::pumpEvents();
            screens::gamewindow::followGame(app);
            if (screens::closing())
                break;
            if (hidden && !shots)
            {
                const double now = platform::now();
                scriptTime += app.gameRunning || app.busy() || !app.doctorDone || app.doctorCached ? 0 : now - scriptNow;
                scriptNow = now;
                if (platform::pad::playTestScript(scriptTime))
                    screens::gamewindow::pressPlay(app);
            }
            const bool pad = !hidden && !shots && graphicsUp && platform::window.focused &&
                             !platform::window.minimized && !app.gameRunning;
            if (!hidden && !shots)
                platform::pad::feedPads(platform::now(), pad, false);
            if (!shots && !hidden)
                updateDiscIcon(app);
            if (platform::window.quitRequested)
            {
                platform::window.quitRequested = false;
                screens::requestQuit(app);
                if (screens::closing())
                    break;
            }
            if (platform::window.minimized || !graphicsUp || !wantsFrame())
            {
                // sleep until input, a tool's output, or a frame asked for at a time
                double timeout = -1;
                // (minimized, a frame asked for is drawn on restore: a time already past would wake this at once,
                // again and again - the playing clock while the game runs)
                if (ui::state.wakeAt > 0 && !platform::window.minimized && graphicsUp)
                    timeout = std::max(ui::state.wakeAt - platform::now(), 0.0);
                if (app.doctorRunning || app.busy() || app.gameRunning)
                    timeout = timeout < 0 ? 1.0 : std::min(timeout, 1.0); // clocks on screen; a tool's grace after exit
                if (quitAfter > 0)
                {
                    const double left = std::max(0.0, quitAfter - (platform::now() - timeAtStart));
                    timeout = timeout < 0 ? left : std::min(timeout, left);
                }
                // a gamepad and a stop asked by a signal wake nothing: looked at often, without drawing a frame for it
                // ... and what the game writes for us (screens/game_window.cpp)
                const double every = std::min((pad || recomp_play::active) ? kPadWait : 1e9, screens::gamewindow::lookEvery());
                const bool look = every < 1e9 && (timeout < 0 || timeout > every);
                platform::waitForEvents(look ? every : timeout);
                g_loop.resumed = true;
                if (timeout >= 0 && !platform::window.minimized && (!look || platform::now() - g_loop.lastTime >= timeout))
                    g_loop.timedWake = true;
                continue;
            }
#ifndef _WIN32
            // a hidden run draws offscreen, where nothing paces frames: the display's rate, as a window would have
            if (hidden)
            {
                static double nextFrame = 0;
                const double t = platform::now();
                platform::sleepFor(nextFrame - t);
                nextFrame = std::max(nextFrame, t) + 1.0 / platform::window.refreshHz;
            }
#endif
            // every wait is paired with a present, or the swap chain's latency budget drifts
            render::rendererWaitForFrame();
            platform::pumpEvents(); // input that arrived while waiting makes this frame
            render::rendererWaitForFrame(); // a modal loop entered during the pump may have presented meanwhile
            runFrame();
            render::rendererPresent(true);
            screens::runPending(); // file dialogs: between frames, never inside one
            platform::input.padActivate = false;
        }

        if (quitAfter > 0)
        {
            const long long frames = g_loop.frames - framesAtStart;
            std::printf("frames drawn: %lld in %.1f s; frame %.3f ms average (renderer %.3f), %.3f ms worst; process CPU %.0f ms "
                        "(doctor.py ran %s)\n",
                        frames, platform::now() - timeAtStart, g_loop.cpuTotalMs / double(std::max(g_loop.frames, 1LL)),
                        g_loop.renderTotalMs / double(std::max(g_loop.frames, 1LL)), g_loop.cpuMaxMs,
                        (processCpuSeconds() - cpuAtStart) * 1000.0, app.doctorCached ? "on" : "to the end");
        }
        const int failed = shots && app.task && app.task->finished && !app.task->ok() ? 1 : 0;
        app.task.reset(); // a task cancelled on the way out: its job ends the tree
        achievements::shutdown(); // pending requests are dropped; a running curl is killed within 50 ms, nothing is waited for
        Process::setWakeHook(nullptr);
        if (graphicsUp)
        {
            render::fontsShutdown();
            render::rendererShutdown();
        }
        if (!shots)
            platform::shutdown();
        if (!shots)
            screens::gamewindow::windowGone(app);
        return failed ? failed : screens::gamewindow::exitCode();
    }
}

// RecompLauncher's Play uses our window and the same per-title auto-start setting.
// SA_PLAY_NOTE tells the caller when the window opens and when Play starts the game.
static int playWindow(std::vector<std::string> args)
{
    attachParentConsole();
    // The same launcher preference governs ordinary starts and RecompLauncher's Play.
    // A scripted check or an explicit return always opens the window without starting a game.
    g_allowAutoStart = !g_libraryConfigure && !sa_env::is1("PS2X_HIDDEN") && !sa_env::isNonEmpty("SA_PLAY_SCRIPT");
    const int code = gui(nullptr, false, sa_env::is1("PS2X_HIDDEN"), -1, argValue(args, "--iso"));
    return code == kNoWindow ? 1 : code;
}

int launcherMain(const std::vector<std::string> &argsIn)
{
    g_libraryConfigure = takeLibraryConfigure();
    g_allowAutoStart = !g_libraryConfigure &&
                       (argsIn.empty() || (argsIn.size() == 2 && argsIn[0] == "--game") ||
                        (argsIn.size() == 1 && argsIn[0].rfind("--game=", 0) == 0));
    std::vector<std::string> args = argsIn;
    g_libraryGame = takeArg(args, "--library-game");
    g_openLibrary = takeFlag(args, "--library") || !g_libraryGame.empty();
    takeFlag(args, "--return-to-launcher"); // suppress auto-start on a game's return
    if (core::kGame.updateRepo)
        update::setDefaultRepo(core::kGame.updateRepo); // this game's releases (src/util/update_check.h)
    if (core::kTitleCount > 1)
        g_openTitle = takeArg(args, "--game");
    launcher::netplay::dropInherited(); // a game that brought the launcher back: its multiplayer orders were for that start
    // The build tools queue behind each other through tools/slots.py (a rule for machines that several people or jobs
    // share). A player's own launcher never waits for it: every tool it starts inherits this.
#ifdef _WIN32
    if (!std::getenv("SA_NO_SLOT"))
        _putenv_s("SA_NO_SLOT", "1");
#else
    setenv("SA_NO_SLOT", "1", 0);
#endif
#ifdef __ANDROID__
    // The phone's app (libsa_launcher.so, hosted by LauncherActivity): the hooks into the Java side, the app's folders and a
    // phone's feature set. --caps / SA_LAUNCHER_CAPS below still win (a test over adb).
    launcher::android::install();
    setCaps(Caps::mobile());
    if (!launcher::phone::libraryHost())
        launcher::android::importPushedPacks();
#endif
    if (const int demo = sa_env::intOr("SA_LAUNCHER_DEVICE_DEMO", -1); demo >= 0 && demo <= 4)
        launcher::phone::installDemoDevice(demo); // a device check's answer for screenshots (model/phone_hooks.h)
    // --caps NAME (or SA_LAUNCHER_CAPS): the feature set to show, before anything reads it
    {
        std::string name = argValue(args, "--caps");
        if (const char *env = std::getenv("SA_LAUNCHER_CAPS"); name.empty() && env)
            name = env;
        if (!name.empty())
        {
            Caps chosen;
            if (!capsByName(name, chosen))
            {
                std::fprintf(stderr, "--caps: unknown set '%s' (desktop, mobile, ios)\n", name.c_str());
                return 2;
            }
            setCaps(chosen);
        }
        for (size_t i = 0; i + 1 < args.size(); ++i)
            if (args[i] == "--caps")
            {
                args.erase(args.begin() + long(i), args.begin() + long(i) + 2);
                break;
            }
    }
    // [sa] under RecompLauncher (RECOMPLAUNCHER=1) it installs the releases: no update check and no self-update here
    if (sa_env::is1("RECOMPLAUNCHER"))
    {
        Caps c = caps();
        c.hasUpdateCheck = false;
        setCaps(c);
    }
    // --native-mods (or SA_LAUNCHER_NATIVE_MODS=1): the Mods page without Python, as on a phone (model/mods_native.h)
    {
        Caps c = caps();
        if (hasArg(args, "--native-mods") || sa_env::flagExact("SA_LAUNCHER_NATIVE_MODS", false))
        {
            c.nativeMods = true;
            setCaps(c);
        }
        args.erase(std::remove(args.begin(), args.end(), std::string("--native-mods")), args.end());
    }
    // touch (docs/LAUNCHER.md, "Touch"): the mouse as a finger and the phone's layout; what a phone reports, pretended
    {
        bool touch = takeFlag(args, "--touch");
        if (sa_env::is1("SA_LAUNCHER_TOUCH"))
            touch = true;
        if (touch)
        {
            Caps c = caps();
            c.touchFirst = true;
            setCaps(c);
            platform::touchSimulate(true);
        }
        if (const std::string v = takeArg(args, "--safe-area"); !v.empty())
        {
            platform::Insets &d = g_display.safe;
            if (std::sscanf(v.c_str(), "%f,%f,%f,%f", &d.top, &d.right, &d.bottom, &d.left) != 4)
            {
                std::fprintf(stderr, "--safe-area: T,R,B,L in dp, like 47,0,34,0\n");
                return 2;
            }
            g_display.safeGiven = true;
        }
        if (const std::string v = takeArg(args, "--viewport"); !v.empty())
            if (std::sscanf(v.c_str(), "%dx%d", &g_display.viewW, &g_display.viewH) != 2 || g_display.viewW < 100 || g_display.viewH < 100)
            {
                std::fprintf(stderr, "--viewport: WxH in dp, like 390x844\n");
                return 2;
            }
        if (const std::string v = takeArg(args, "--viewport-script"); !v.empty())
            if (!parseViews(v, g_display.views))
            {
                std::fprintf(stderr, "--viewport-script: WxH[:T,R,B,L]@seconds;..., like \"390x844@0;844x390:0,47,21,47@1\"\n");
                return 2;
            }
        if (const std::string v = takeArg(args, "--shot-at"); !v.empty())
        {
            size_t at = 0;
            while (at < v.size())
            {
                size_t end = v.find(';', at);
                if (end == std::string::npos)
                    end = v.size();
                g_display.shotTimes.push_back(std::atof(v.substr(at, end - at).c_str()));
                at = end + 1;
            }
        }
        if (const std::string v = takeArg(args, "--keyboard-height"); !v.empty())
            g_display.keyboard = float(std::atof(v.c_str()));
        if (const std::string v = takeArg(args, "--touch-script"); !v.empty())
            g_display.script = parseScript(v);
        // --sdl-test-script: the same finger, but through SDL's event queue (SDL_EVENT_FINGER_*), the way a phone's
        // touches arrive; only the SDL3 backend has it (LAUNCHER_BACKEND=sdl3, tools/launcher_sdl3_check.py)
        if (const std::string v = takeArg(args, "--sdl-test-script"); !v.empty())
        {
#ifdef SA_LAUNCHER_SDL3
            std::string error;
            if (!platform::sdl3::testScript(v, error))
            {
                std::fprintf(stderr, "%s\n", error.c_str());
                return 2;
            }
#else
            std::fprintf(stderr, "--sdl-test-script needs the SDL3 backend (cmake -DLAUNCHER_BACKEND=sdl3)\n");
            return 2;
#endif
        }
    }
    const bool window = takeFlag(args, "--play-window");
    recomp_play::active = window || (hasArg(args, "--play") && sa_env::is1("RECOMPLAUNCHER"));
    if (window)
        return playWindow(args);
    recomp_play::windowless = recomp_play::active;
    if (hasArg(args, "--screenshot"))
    {
        if (const std::string out = argValue(args, "--out"); !out.empty())
            redirectOutput(pathFrom(out));
        else
            attachParentConsole();
        Shots shots;
        shots.path = argValue(args, "--screenshot");
        // the pictures are in the frame that is photographed (model/thumbs.h); --async-thumbs reads them on the worker as the
        // app does (tools/launcher_media_check.py: the cache across a scroll)
        launcher::thumbs::setSynchronous(!hasArg(args, "--async-thumbs"));
        shots.screen = argValue(args, "--screen");
        shots.uiSize = std::atoi(argValue(args, "--ui-size").c_str());
        if (const std::string step = argValue(args, "--step"); !step.empty())
        {
            static const char *pages[] = {"setup:folder", "setup:disc", "setup:tools", "setup:game", "sheet:saves", "sheet:settings", "sheet:logs"};
            const int n = std::atoi(step.c_str());
            if (n >= 0 && n < 7)
                shots.screen = pages[n];
        }
        shots.demo = argValue(args, "--demo");
        shots.mobileFixture = argValue(args, "--mobile-fixture"); // the Mobile page's answers from a file (docs/LAUNCHER.md)
        shots.theme = argValue(args, "--theme");
        shots.then = argValue(args, "--then");
        shots.action = argValue(args, "--action");
        shots.iso = argValue(args, "--iso");
        shots.pickBuildDir = argValue(args, "--pick-build-dir");
        shots.printState = hasArg(args, "--state");
        shots.hits = argValue(args, "--hits");
        shots.fakeTask = argValue(args, "--fake-task");
        if (const std::string v = argValue(args, "--fake-kind"); !v.empty())
            shots.fakeKind = v;
        if (const std::string v = argValue(args, "--wait"); !v.empty())
            shots.wait = std::atof(v.c_str());
        if (const std::string v = argValue(args, "--every"); !v.empty())
            shots.every = std::atof(v.c_str());
        if (const std::string v = argValue(args, "--clock"); !v.empty())
            shots.clock = std::atof(v.c_str());
        if (const std::string v = argValue(args, "--at"); !v.empty())
            shots.at = std::atof(v.c_str());
        if (const std::string v = argValue(args, "--frames"); !v.empty())
            shots.frames = std::atoi(v.c_str());
        if (const std::string v = argValue(args, "--scale"); !v.empty())
            shots.scale = std::max(0.5f, float(std::atof(v.c_str())));
        if (const std::string v = argValue(args, "--size"); !v.empty())
            std::sscanf(v.c_str(), "%dx%d", &shots.width, &shots.height);
        if (g_display.viewW > 0) // --viewport: the same, in the words of a phone's test
        {
            shots.width = g_display.viewW;
            shots.height = g_display.viewH;
        }
        if (!g_display.views.empty()) // --viewport-script: the first step is the size the run starts at
        {
            shots.width = g_display.views[0].w;
            shots.height = g_display.views[0].h;
        }
        return gui(&shots, false);
    }
    if (hasArg(args, "--hidden"))
    {
        if (const std::string out = argValue(args, "--out"); !out.empty())
            redirectOutput(pathFrom(out));
        else
            attachParentConsole();
        const std::string after = argValue(args, "--quit-after");
        return gui(nullptr, false, true, after.empty() ? 10.0 : std::atof(after.c_str()));
    }
    if (!args.empty() && !hasArg(args, "--stats"))
        return commandLine(args);
    return gui(nullptr, hasArg(args, "--stats"));
}
