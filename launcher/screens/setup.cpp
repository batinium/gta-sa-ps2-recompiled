// Setup: the guided sequence until the game can be played. A rail of the four steps (Folder, Disc, Build tools,
// Game) fills in as they are done; one step at a time below it, large. A step that turns good plays its check, holds
// a moment, and the next slides in. Any step can be looked at from the rail.
#include "shell.h"

#include "core/i18n.h"
#include "model/documents.h"
#include "model/os.h"
#include "model/phone_build.h"
#include "model/system.h"
#include "platform/platform.h"

#include <cmath>
#include <cstdlib>

namespace fs = std::filesystem;

namespace screens
{
    using namespace render;
    using core::mix;
    using core::withAlpha;
    using core::rgb;
    using ui::ButtonStyle;

    namespace
    {
        uint64_t g_lastFrame = 0;
        int g_direction = 1;

        bool setupNeeded(const App &app)
        {
            if (!app.disc.ok)
                return true;
            if (!launcher::caps().hasSetupPipeline) // a phone: the disc, then the game pack
                return launcher::caps().hasPackImport && !app.packStatus.ready();
            if (!app.doctorDone || app.doctorFailed())
                return false;
            const std::string next = app.next();
            return next == "tools" || cpuUnsupported(app) || (next == "build" && !app.doctor["build"]["built"].boolean());
        }

        int firstStep() { return launcher::caps().hasSetupPipeline ? kStepFolder : kStepDisc; }

        // Next on the last step: the walk is over, Home
        void leaveSetup()
        {
            shell.setupOpen = false;
            shell.pinnedStep = -1;
            shell.walkStep = -1;
        }

        // a button cut from the footer row: from the right (the primary end) or the left
        // A phone upright has no room for a row of buttons: they are stacked, each the width of the card, the one to do
        // first on top. The footer is drawn once dry to count them (and so to know its height), then for real.
        struct FooterMode
        {
            bool stacked = false, dry = false;
            bool leaves = false; // the step's own Next leaves Setup: no Close beside it
            int count = 0;
        } g_footer;

        bool footerButton(Rect &row, std::string_view text, ButtonStyle style, char32_t icon = 0, bool enabled = true,
                          bool fromRight = true)
        {
            if (g_footer.dry)
            {
                ++g_footer.count;
                return false;
            }
            if (g_footer.stacked)
            {
                const Rect r = core::cutTop(row, px(theme::minTap()));
                core::cutTop(row, px(8));
                bool clicked = ui::button(text, r, style, icon, enabled);
                if (style == ButtonStyle::Primary && enabled && ui::inputAllowed() && !ui::state.focusVisible &&
                    platform::input.key(platform::kKeyEnter))
                    clicked = true;
                return clicked;
            }
            const float w = ui::buttonWidth(text, icon);
            const Rect r = fromRight ? core::cutRight(row, w) : core::cutLeft(row, w);
            if (fromRight)
                core::cutRight(row, px(10));
            else
                core::cutLeft(row, px(8));
            bool clicked = ui::button(text, core::centred(r, r.w, px(theme::tap(40))), style, icon, enabled);
            // Enter does the primary thing (unless the keyboard is walking the controls)
            if (style == ButtonStyle::Primary && enabled && ui::inputAllowed() && !ui::state.focusVisible &&
                platform::input.key(platform::kKeyEnter))
                clicked = true;
            return clicked;
        }

        // the last step's Next, once the step is met
        void leaveButton(Rect &footer)
        {
            g_footer.leaves = true;
            if (footerButton(footer, tr("Next"), ButtonStyle::Primary, theme::icon::kChevronRight))
                leaveSetup();
        }

        void heading(Rect r, float &y, std::string_view text)
        {
            ui::label(kFontSemibold, px(15.5f), {r.x, y, r.w, px(24)}, theme::kText, text);
            y += px(28);
        }

        // a step's paragraph (kept readable on a wide window)
        void stepNote(Rect r, float &y, std::string_view text, Color color = theme::kDim) { para(r, y, text, color, 640, 6); }

        // a card inside the step for something that needs a look (amber) or is wrong (red)
        void callout(Rect r, float &y, Color color, std::string_view title, std::string_view body)
        {
            const float textW = r.w - px(56);
            const float h = px(18) + px(22) + ui::paragraphHeight(kFontBody, px(theme::bodyText()), textW, body) + px(16);
            const Rect box{r.x, y, r.w, h};
            rectEx(box, withAlpha(color, 0.08f), withAlpha(color, 0.05f), px(10), withAlpha(color, 0.25f), ui::hairline());
            drawIcon(kFontIcons, px(15), box.x + px(24), box.y + px(28), color, color == theme::kRed ? theme::icon::kCancel : theme::icon::kWarning);
            ui::label(kFontSemibold, px(theme::bodyText()), {box.x + px(44), box.y + px(16), textW, px(22)}, theme::kText, title);
            ui::paragraph(kFontBody, px(theme::bodyText()), {box.x + px(44), box.y + px(40), textW, 0}, theme::kDim, body);
            y += h + px(12);
        }

        void checkFailed(App &app, Rect r, float &y)
        {
            callout(r, y, theme::kRed, tr("Couldn't check"), app.doctorError);
            const std::string again = tr("Check again");
            if (ui::button(app.doctorRunning ? tr("Checking...") : again, {r.x, y, ui::buttonWidth(again, theme::icon::kRefresh), px(38)},
                           ButtonStyle::Secondary, theme::icon::kRefresh, !app.doctorRunning))
                app.refresh();
            y += px(50);
        }

        void checking(Rect r, float &y)
        {
            busyLine(r, y, tr("Checking this computer..."));
            y += px(34);
        }

        // ---- the steps ---------------------------------------------------------------------------------------------

        // Each step is drawn twice a frame: its body inside the card's scroll area (returns where it ended), then its
        // footer's buttons under it (footer pass: body not drawn).
        float stepFolder(App &app, Rect body, Rect &footer, bool footerPass)
        {
            if (footerPass)
            {
                if (footerButton(footer, tr("Next"), ButtonStyle::Primary, theme::icon::kChevronRight, app.doctorDone))
                    shell.pinnedStep = kStepDisc;
                return 0;
            }
            float y = body.y;
            y = header({body.x, y, body.w, 0}, trf("STEP {0} OF {1}", {"1", "4"}), theme::kPink, tr("Where the game goes"),
                       tr("Pick another drive if space is tight."));
            drawFolderBody(body, y);
            return y;
        }

        void discFooter(App &app, Rect &footer)
        {
            const bool ok = app.discChecked && app.disc.ok;
            if (ok)
            {
                if (!launcher::caps().hasSetupPipeline && !launcher::caps().hasPackImport)
                    leaveButton(footer);
                else if (footerButton(footer, tr("Next"), ButtonStyle::Primary, theme::icon::kChevronRight))
                    shell.pinnedStep = launcher::caps().hasSetupPipeline ? kStepTools : kStepPack;
                if (footerButton(footer, tr("Choose another"), ButtonStyle::Secondary))
                    chooseIso();
            }
            else if (footerButton(footer, tr("Choose your .iso"), ButtonStyle::Primary, theme::icon::kOpenFile))
                chooseIso();
            // tools/rip_disc.py is Windows only (for now)
            if (launcher::os::kWindows && launcher::caps().hasDiscInstall &&
                footerButton(footer, tr("Copy from a DVD drive"), ButtonStyle::Ghost, theme::icon::kDisc, !app.busy(), false))
            {
                app.drives = launcher::Json();
                app.startRipList();
                shell.showDrives = true;
            }
            if (footerButton(footer, tr("Search again"), ButtonStyle::Ghost, theme::icon::kRefresh, true, false))
            {
                app.scanForDisc();
                if (!app.disc.ok)
                    toast(tr("No San Andreas .iso found yet."), theme::kAmber);
            }
        }

        float stepDisc(App &app, Rect body, Rect &footer, bool footerPass)
        {
            if (footerPass)
            {
                discFooter(app, footer);
                return 0;
            }
            float y = body.y;
            y = header({body.x, y, body.w, 0},
                       launcher::caps().hasSetupPipeline ? trf("STEP {0} OF {1}", {"2", "4"})
                       : launcher::caps().hasPackImport  ? trf("STEP {0} OF {1}", {"1", "2"})
                                                         : std::string(),
                       theme::kPink, tr("Your disc"),
                       tr("Choose your own PS2 disc image of GTA: San Andreas (USA, v1.03)."));

            // the drop zone: it answers while a file is dragged over the window
            const bool ok = app.discChecked && app.disc.ok;
            // the card grows with a long verdict (a cut-off image names its sizes and what to do)
            // a narrow card (a phone upright) gives the text the room the disc's mark would take
            const bool narrow = body.w < px(420);
            const bool noMark = body.w < px(300); // a large interface size: the whole card is for the words
            const float textLeft = px(noMark ? 16 : narrow ? 76 : 112);
            const std::string verdict = app.disc.message + (ok && app.discFound ? "  -  " + tr("found automatically") : std::string());
            float zoneH = px(116);
            if (app.discChecked && !app.disc.message.empty())
                zoneH = std::max(zoneH, px(72) + ui::paragraphHeight(kFontBody, px(theme::smallText()), body.w - textLeft - px(18), verdict) + px(14));
            const Rect zone{body.x, y, body.w, zoneH};
            const ui::Interaction in = ui::interact(ui::id("#dropzone"), zone, true);
            ui::Widget &w = *in.w;
            const bool over = platform::input.dragOver;
            ui::animate(w.t, over ? 1.0f : 0.0f, 14);
            const float glow = w.t;
            const float breathe = over ? 0.5f + 0.5f * std::sin(float(ui::state.time) * 5.0f) : 0.0f;
            if (over)
                ui::keepAnimating();
            const Rect box = zone.scaled(1.0f + 0.012f * glow);
            if (glow > 0.01f)
                shadow(box, withAlpha(theme::kPink, 0.20f * glow + 0.08f * breathe), px(18), px(14));
            const Color edge = ok && glow < 0.5f ? withAlpha(theme::kTeal, 0.35f) : mix(theme::ink(0.10f + 0.06f * w.hover), theme::kPink, glow);
            rectEx(box, mix(theme::kWell, theme::kWellGlow, glow), mix(theme::kWellBottom, theme::kWellGlowBottom, glow), px(14), edge,
                   px(1.5f) + px(0.5f) * glow);
            const Color iconColor = glow > 0.5f ? theme::kPink : ok ? theme::kTeal : app.discChecked ? theme::kRed : theme::kDim;
            const float iconCx = box.x + px(narrow ? 40 : 60), iconCy = box.cy();
            if (!noMark)
            {
                circle(iconCx, iconCy, px(narrow ? 24 : 32), withAlpha(iconColor, 0.10f));
                drawIcon(kFontIcons, px(narrow ? 24 : 28), iconCx, iconCy, iconColor, theme::icon::kDisc);
            }
            const float tx = box.x + textLeft, tw = box.right() - tx - px(18);
            if (glow > 0.5f)
            {
                ui::label(kFontSemibold, px(18), {tx, box.y, tw, box.h}, theme::kText, tr("Drop to use it"));
            }
            else if (app.discChecked)
            {
                const std::string &code = app.disc.code;
                const std::string tag = tr(ok ? TR_NOOP("VERIFIED") : code == "not_found" ? TR_NOOP("NOT FOUND") : code == "not_iso" ? TR_NOOP("NOT AN ISO")
                                  : code == "elf_only"                 ? TR_NOOP("ELF ONLY")
                                  : code == "truncated"                ? TR_NOOP("CUT OFF")
                                                                       : TR_NOOP("NOT SUPPORTED"));
                const float pw = ui::pillWidth(tag);
                ui::label(kFontSemibold, px(16), {tx, box.y + px(22), tw - pw - px(12), px(24)}, theme::kText,
                          launcher::documents::isUri(app.iso) ? launcher::documents::displayName(app.iso)
                                                              : launcher::pathText(app.iso.filename()));
                ui::pill({box.right() - pw - px(16), box.y + px(23), pw, px(22)}, tag, ok ? theme::kTeal : theme::kRed);
                ui::label(kFontBody, px(theme::smallText()), {tx, box.y + px(48), tw, px(20)}, theme::kFaint,
                          launcher::documents::isUri(app.iso) ? std::string() : launcher::pathText(app.iso.parent_path()));
                ui::paragraph(kFontBody, px(theme::smallText()), {tx, box.y + px(72), tw, 0}, ok ? theme::kDim : theme::kRed, verdict);
            }
            else if (theme::touchFirst)
            {
                // nothing is dragged onto a phone and nothing is clicked: the zone is a button
                ui::label(kFontSemibold, px(17), {tx, box.y, tw, box.h}, theme::kText, tr("Choose a disc image"));
            }
            else
            {
                ui::label(kFontSemibold, px(17), {tx, box.y + px(36), tw, px(26)}, theme::kText, tr("Drop your .iso here"));
                ui::label(kFontBody, px(theme::bodyText()), {tx, box.y + px(66), tw, px(22)}, theme::kDim,
                          launcher::os::kWindows && launcher::caps().hasDiscInstall ? tr("Or click to choose it, or copy it from a DVD.")
                                                                                    : tr("Or click to choose it."));
            }
            if (in.clicked)
                chooseIso();
            ui::tooltip(ui::id("#dropzone"), zone, tr("Choose a disc image"));
            y += zone.h + px(18);

            // a copy that did not finish (the game would stop with "error reading disk"): say what to do, and where the
            // file is the app's own, let it be deleted from here (asking twice)
            if (app.discChecked && app.disc.code == "truncated")
            {
                static bool confirmDelete = false;
                if (app.discDeletable())
                {
                    stepNote(body, y, tr("Delete this file, then copy the whole disc image again."),
                         theme::kAmber);
                    const std::string label = confirmDelete ? tr("Really delete it? This can't be undone.") : tr("Delete this file");
                    if (ui::button(label, {body.x, y, ui::buttonWidth(label), px(38)}, confirmDelete ? ButtonStyle::Danger : ButtonStyle::Secondary,
                                   theme::icon::kCancel, !app.busy()))
                    {
                        if (confirmDelete)
                            app.deleteChosenDisc();
                        confirmDelete = !confirmDelete;
                    }
                    y += px(52);
                }
                else
                {
                    confirmDelete = false;
                    stepNote(body, y, tr("Replace this file with a complete copy, or choose another disc."),
                         theme::kAmber);
                }
            }

            if (shell.showDrives)
            {
                heading(body, y, tr("Copy from a DVD drive"));
                stepNote(body, y, tr("Insert the disc. It's copied to a 4.5 GB .iso."));
                if (app.busy() && app.task->kind == "rip_list")
                    checking(body, y);
                else if (!app.drives.size())
                    stepNote(body, y, tr("No DVD drive found on this computer."), theme::kAmber);
                else
                    for (size_t i = 0; i < app.drives.size(); ++i)
                    {
                        const launcher::Json &d = app.drives[i];
                        const std::string drive = d["drive"].str();
                        const std::string detail = d["ok"].boolean() ? d["message"].str() + "  (" + d["boot"].str() + ")" : d["message"].str();
                        if (ui::choiceRow("drive" + drive, {body.x, y, body.w, px(54)}, drive, detail, shell.ripDrive == drive, d["ok"].boolean()))
                            shell.ripDrive = drive;
                        y += px(58);
                    }
                float bx = body.x;
                const std::string copyL = tr("Copy to .iso..."), lookL = tr("Look again");
                const float w1 = ui::buttonWidth(copyL);
                if (ui::button(copyL, {bx, y, w1, px(38)}, ButtonStyle::Secondary, 0, !shell.ripDrive.empty() && !app.busy()))
                    chooseRipTarget();
                bx += w1 + px(8);
                const float w2 = ui::buttonWidth(lookL);
                if (ui::button(lookL, {bx, y, w2, px(38)}, ButtonStyle::Ghost, 0, !app.busy()))
                    app.startRipList();
                bx += w2 + px(8);
                if (ui::button(tr("Close") + "##drives", {bx, y, ui::buttonWidth(tr("Close")), px(38)}, ButtonStyle::Ghost))
                    shell.showDrives = false;
                y += px(52);
            }
            return y;
        }

        // one checked thing: a badge, its name, what was found
        void checkRow(Rect body, float &y, std::string_view idLabel, ui::Status status, std::string_view name, std::string_view value)
        {
            const float h = std::max(px(44), ui::paragraphHeight(kFontBody, px(theme::bodyText()), body.w - px(190), value, 1.4f) + px(20));
            ui::statusBadge(ui::id(idLabel), body.x + px(14), y + px(22), px(11), status);
            ui::label(kFontSemibold, px(theme::bodyText()), {body.x + px(40), y + px(11), px(140), px(22)}, theme::kText, name);
            ui::paragraph(kFontBody, px(theme::bodyText()), {body.x + px(180), y + px(12), body.w - px(190), 0},
                          status == ui::Status::Failed || status == ui::Status::Missing ? theme::kRed : theme::kDim, value, 1.4f);
            y += h;
            rect({body.x + px(40), y - 1, body.w - px(40), 1}, theme::ink(0.05f));
        }

        float stepTools(App &app, Rect body, Rect &footer, bool footerPass)
        {
            const launcher::Json &d = app.doctor;
            const launcher::Json &c = d["compiler"], &cpu = d["cpu"], &dl = d["downloads"];
            const bool cached = app.doctorCached;
            const std::string code = c["code"].str();
            const bool ready = app.doctorDone && !app.doctorFailed();
            const bool needCompiler = ready && !c["ok"].boolean() && !cached;
            if (footerPass)
            {
                if (needCompiler)
                {
                    const char *label = launcher::os::kMac        ? TR_NOOP("Install the Command Line Tools")
                                        : !launcher::os::kWindows ? TR_NOOP("Install packages")
                                        : code == "no_clang"   ? TR_NOOP("Add the Clang tools")
                                        : code == "old_clang"  ? TR_NOOP("Update Visual Studio")
                                                               : TR_NOOP("Install build tools");
                    if (footerButton(footer, tr(label), ButtonStyle::Primary, theme::icon::kDownload, !app.busy()))
                        app.startInstallTools();
                    if (!launcher::os::kWindows && !launcher::os::kMac)
                    {
                        // the same command in a terminal: where there is no password prompt for pkexec to show
                        if (footerButton(footer, tr("Install in a terminal"), ButtonStyle::Ghost, theme::icon::kCode, !app.busy(), false))
                            launcher::openTerminal(c["command"].str());
                    }
                    else if (code != "no_clang" && code != "old_clang")
                        ui::label(kFontBody, px(theme::smallText()), core::cutRight(footer, px(84)), theme::kFaint, tr("about 6 GB"), ui::Align::Right);
                }
                else if (footerButton(footer, tr("Next"), ButtonStyle::Primary, theme::icon::kChevronRight, ready && !cpuUnsupported(app) && !cached))
                    shell.pinnedStep = kStepGame;
                if (footerButton(footer, app.doctorRunning ? tr("Checking...") : tr("Check again"), ButtonStyle::Ghost, theme::icon::kRefresh, !app.doctorRunning, false))
                    app.refresh();
                return 0;
            }
            float y = body.y;
            y = header({body.x, y, body.w, 0}, trf("STEP {0} OF {1}", {"3", "4"}), theme::kPink, tr("Build tools"),
                       launcher::os::kWindows && c["toolchain"].str() == "msvc"
                           ? tr("The game is built on this computer with free tools. The game itself is never downloaded.")
                       : launcher::os::kWindows
                           ? tr("The game is built on this computer with free tools. The game itself is never downloaded.")
                       : launcher::os::kMac
                           ? tr("The game is built on this computer with free tools. The game itself is never downloaded.")
                           : tr("The game is built on this computer with free tools. The game itself is never downloaded."));
            if (!app.doctorDone)
            {
                checking(body, y);
                return y;
            }
            if (app.doctorFailed())
            {
                checkFailed(app, body, y);
                return y;
            }
            if (cpuUnsupported(app) && !cached)
                callout(body, y, theme::kRed, tr(launcher::errorHelp("cpu_unsupported").title),
                        trf("{0}. {1}", {cpu["message"].str(), tr(launcher::errorHelp("cpu_unsupported").fix)}));
            if (needCompiler && launcher::os::kWindows)
                callout(body, y, theme::kAmber, tr(launcher::errorHelp(code).title),
                        trf("{0}. Run Microsoft's installer below. Windows asks permission first.", {c["message"].str()}));
            else if (needCompiler && launcher::os::kMac)
                callout(body, y, theme::kAmber, tr(launcher::errorHelp(code).title),
                        trf("{0}. Open Apple's installer below, then check again.",
                            {c["message"].str()}));
            else if (needCompiler)
                callout(body, y, theme::kAmber, tr(launcher::errorHelp(code).title),
                        trf("{0}. Install them below; you'll be asked for your password. Command: {1}", {c["message"].str(), c["command"].str()}));
            auto status = [&](bool good, bool bad) {
                return cached ? (good ? ui::Status::Good : ui::Status::Checking) : good ? ui::Status::Good : bad ? ui::Status::Failed : ui::Status::Warning;
            };
            if (cpu.isObject())
                checkRow(body, y, "#cpu", status(cpu["ok"].boolean(), true), tr("Processor"), cpu["message"].str());
            checkRow(body, y, "#compiler", app.busy() && app.task->kind == "tools" ? ui::Status::Running : status(c["ok"].boolean(), true),
                     tr("Compiler"), c["ok"].boolean() ? c["message"].str() : tr("Missing"));
            checkRow(body, y, "#libraries", status(dl["ok"].boolean(), true), tr("Libraries"),
                     dl["bundled"].boolean() ? tr("Bundled with this release") : dl["message"].str());
            checkRow(body, y, "#python", ui::Status::Good, "Python",
                     d["python"]["version"].str() + (d["python"]["bundled"].boolean() ? "  (" + tr("bundled") + ")" : "  (" + app.pythonText + ")"));
            checkRow(body, y, "#memory", status(d["memory"]["ok"].boolean(), false), tr("Memory"), d["memory"]["message"].str());
            y += px(12);
            if (!dl["ok"].boolean() && !cached && launcher::os::kWindows) // Linux: git is one of the packages
            {
                const std::string gitL = tr("Get Git");
                if (ui::button(gitL, {body.x, y, ui::buttonWidth(gitL, theme::icon::kOpen), px(38)}, ButtonStyle::Secondary, theme::icon::kOpen))
                    launcher::openUrl("https://git-scm.com/download/win");
                y += px(50);
            }
            {
                const std::string manual = tr("Downloads blocked? Install manually");
                if (ui::button(manual, {body.x, y, ui::buttonWidth(manual, theme::icon::kDownload), px(theme::tap(38))}, ButtonStyle::Ghost, theme::icon::kDownload))
                    offlineOpen(app);
                y += px(theme::tap(38) + 10);
            }
            return y;
        }

        float stepGame(App &app, Rect body, Rect &footer, bool footerPass)
        {
            const launcher::Json &b = app.doctor["build"];
            const bool built = b["built"].boolean(), current = b["current"].boolean();
            if (footerPass)
            {
                const char *label = current ? TR_NOOP("Build again") : built ? TR_NOOP("Update the build") : TR_NOOP("Build the game");
                if (current)
                    leaveButton(footer);
                if (footerButton(footer, tr(label), current ? ButtonStyle::Secondary : ButtonStyle::Primary, theme::icon::kRepair,
                                 !app.busy() && app.disc.ok && app.doctorDone && !app.doctorCached && !app.doctorFailed()))
                    app.startBuild();
                if (footerButton(footer, app.doctorRunning ? tr("Checking...") : tr("Check again"), ButtonStyle::Ghost, theme::icon::kRefresh, !app.doctorRunning, false))
                    app.refresh();
                return 0;
            }
            float y = body.y;
            y = header({body.x, y, body.w, 0}, trf("STEP {0} OF {1}", {"4", "4"}), theme::kPink, tr("Build the game"),
                       trf("Your disc's code is compiled into {0}.",
                           {app.homeMode() ? (app.gameBuild() / app.gameExe()).string() : std::string(launcher::os::kBuildGame)}));
            if (!app.doctorDone)
            {
                checking(body, y);
                return y;
            }
            if (app.doctorFailed())
            {
                checkFailed(app, body, y);
                return y;
            }
            const std::string tag = tr(current ? TR_NOOP("UP TO DATE") : built ? TR_NOOP("NEEDS AN UPDATE") : TR_NOOP("NOT BUILT YET"));
            ui::pill({body.x, y, ui::pillWidth(tag), px(22)}, tag, current ? theme::kTeal : built ? theme::kAmber : theme::kDim);
            y += px(34);
            if (current)
                stepNote(body, y, trf("Built from this version ({0}). Press Play.", {buildSummary(app)}), theme::kText);
            else if (built)
            {
                for (size_t i = 0; i < b["reasons"].size(); ++i)
                    stepNote(body, y, "\xE2\x80\xA2  " + b["reasons"][i].str());
                stepNote(body, y, tr("Updating takes a few minutes: only what changed is rebuilt."), theme::kText);
            }
            else
                stepNote(body, y, tr("The first build takes longest. A stopped build resumes."), theme::kText);
            y += px(14);

            // one build: the optimised one (ThinLTO). Developers choose others with tools/build.py --opt (docs/LAUNCHER.md)
            y += px(10);
            y += px(10);
            if (launcher::os::kWindows && launcher::caps().spawnsGame) // NVIDIA DLSS, optional (graphics_page.cpp)
            {
                drawDlssSetupRow(app, body, y);
                y += px(4);
            }
            if (!current)
            {
                const std::string manual = tr("Downloads blocked? Install manually");
                if (ui::button(manual, {body.x, y, ui::buttonWidth(manual, theme::icon::kDownload), px(theme::tap(38))}, ButtonStyle::Ghost, theme::icon::kDownload))
                    offlineOpen(app);
                y += px(theme::tap(38) + 10);
            }
            return y;
        }

        // ---- the same step, building the pack on the phone itself (model/phone_build.h) ---------------------------------
        namespace pb = launcher::phonebuild;
        bool g_buildView = false;
        pb::Status g_build;
        double g_buildRead = -1;
        // [launcher] the real clock: ui::state.time advances one refresh per frame after a sleep (the frame a wake asks for), so
        // with nothing touched the status was read every 30 s or so and the card showed old numbers until a touch (ui::state.time
        // stays for the fixed-clock screenshots, where wall is 0)
        double buildClock() { return ui::state.wall > 0 ? ui::state.wall : ui::state.time; }

        bool buildDemo() { return shell.options.demo.rfind("build:", 0) == 0; }
        bool canBuild() { return buildDemo() || pb::control() != nullptr; }

        // --demo build:<state> (screenshots)
        const pb::Status &demoBuild(const std::string &which)
        {
            g_build = {};
            if (which == "new" || which == "ready")
            {
                g_build.tools = which == "ready";
                return g_build;
            }
            const bool tools = which == "download" || which == "unpack" || which == "offline";
            g_build.tools = !tools;
            g_build.state = which == "stopped" || which == "closed" ? "stopped"
                            : which == "offline" || which == "space" || which == "failed" ? "failed"
                            : tools ? "tools" : "building";
            g_build.stage = which == "download" || which == "offline" ? "download" : which == "unpack" || which == "link" ? which
                            : which == "disc" ? "disc" : which == "translate" ? "recompile" : "compile";
            if (which == "download" || which == "offline")
                g_build.done = 31000000, g_build.total = 90500000;
            else if (which == "unpack")
                g_build.done = 7, g_build.total = 24;
            else if (g_build.stage == "compile")
                g_build.done = which == "early" ? 12 : 128, g_build.total = 426;
            g_build.hot = which == "hot";
            g_build.code = which == "stopped" ? "user" : which == "offline" ? "network" : which == "space" ? "space" : which == "failed" ? "build" : "";
            g_build.detail = which == "failed" ? "device_pack: compile failed: u0012 (exit 1)" : "";
            g_build.elapsed = tools ? 40 : 1260;
            g_build.left = which == "run" ? 2300 : -1;
            return g_build;
        }

        // status.txt is read twice a second at most
        const pb::Status &buildStatus()
        {
            if (buildDemo())
                return demoBuild(shell.options.demo.substr(6));
            if (pb::control() && (g_buildRead < 0 || buildClock() - g_buildRead > 0.5))
            {
                g_build = pb::buildState(pb::control()->root(), pb::control()->running());
                g_buildRead = buildClock();
            }
            return g_build;
        }

        // the stages in the order of pb::stageIndex
        const char *const kStageNames[pb::kStages] = {TR_NOOP("Build tools"), TR_NOOP("Your disc"), TR_NOOP("Translate the game"),
                                                      TR_NOOP("Compile"), TR_NOOP("Make the pack")};

        void startBuild(const App &app)
        {
            if (!pb::control())
                return;
            // disc, title, done, failed; then the notification's line while the phone is hot and the stage names (the app
            // shows the stage and its percent: android/app/src/main/java/io/github/batinium/sarecomp/BuildService.java)
            std::string request = launcher::pathText(app.iso) + "\n" + tr("Building the game pack") + "\n" +
                                  tr("Game pack built. Open the app.") + "\n" + tr("Game pack build stopped") + "\n" +
                                  tr("Paused: the phone is hot. It goes on by itself once it cools.");
            for (const char *name : kStageNames)
                request += "\n" + tr(name);
            pb::control()->start(request);
            // the service takes a moment to appear
            g_build.state = g_build.tools ? "building" : "tools";
            g_build.stage = g_build.tools ? "disc" : "download";
            g_build.done = g_build.total = 0;
            g_build.code.clear();
            g_build.left = -1;
            g_buildRead = buildClock() + 3;
        }

        std::string wholeMb(long long bytes) { return std::to_string((bytes + 500000) / 1000000); }

        // one sentence on what the current stage does
        std::string stageWhat(const pb::Status &s)
        {
            if (s.stage == "download")
                return tr("Downloading the programs that build the game.");
            if (s.stage == "unpack")
                return tr("Unpacking those programs.");
            if (s.stage == "recompile")
                return tr("Rewriting the game's PS2 code so this phone can build it.");
            if (s.stage == "headers")
                return tr("Getting the compiler ready.");
            if (s.stage == "compile")
                return tr("Building the game piece by piece. This is the long part.");
            if (s.stage == "link")
                return tr("Joining the pieces into your game pack.");
            return tr("Checking your disc.");
        }

        std::string stageCount(const pb::Status &s)
        {
            if (s.total <= 0)
                return {};
            if (s.stage == "download")
                return trf("{0} of {1} MB", {wholeMb(s.done), wholeMb(s.total)});
            return trf("{0} of {1}", {std::to_string(s.done), std::to_string(s.total)});
        }

        std::string roughTime(long long seconds)
        {
            const long long minutes = (seconds + 30) / 60;
            if (minutes < 1)
                return tr("under a minute");
            if (minutes < 60)
                return trf("{0} min", {std::to_string(minutes)});
            return trf("{0} h {1} min", {std::to_string(minutes / 60), std::to_string(minutes % 60)});
        }

        std::string timeLine(const pb::Status &s)
        {
            if (s.elapsed < 0)
                return {};
            std::string line = trf("Time so far: {0}", {roughTime(s.elapsed)});
            if (s.left >= 0) // rough: to five minutes while there is a while to go
            {
                const long long rounded = s.left > 600 ? (s.left + 150) / 300 * 300 : s.left;
                line += "  \xC2\xB7  " + trf("about {0} left", {roughTime(rounded)});
            }
            return line;
        }

        // why it is not going, and what happens next
        std::string buildProblem(const pb::Status &s)
        {
            if (s.hot)
                return tr("Paused: the phone is hot. It goes on by itself once it cools.");
            if (s.state == "stopped")
                return s.code == "user" ? tr("Stopped by you. Continue picks up where it was.")
                                        : tr("The phone closed the build. Continue picks up where it was.");
            if (s.code == "space")
                return trf("Not enough space: free {0} GB, then press Continue.", {"2.5"});
            if (s.code == "network")
                return tr("No internet. Check it, then press Continue: what arrived is kept.");
            if (s.code == "updating")
                return tr("The compiler is being updated on the server. Press Continue later.");
            if (s.code == "index" || s.code == "download" || s.code == "unpack")
                return tr("The build tools did not arrive in one piece. Press Continue to try again.");
            return tr("The build did not finish. Continue tries again from this step.") +
                   (s.detail.empty() ? std::string() : "\n" + s.detail.substr(0, 160));
        }

        // the stages, each done, current or waiting
        void stageList(const pb::Status &s, Rect body, float &y)
        {
            const int now = pb::stageIndex(s);
            const bool paused = s.hot || s.state == "stopped" || s.state == "failed";
            const Color mark = s.state == "failed" ? theme::kRed : paused ? theme::kAmber : theme::kPink;
            const float rowH = px(22), w = std::min(body.w, px(420));
            for (int i = 0; i < pb::kStages; ++i, y += rowH)
            {
                const float cx = body.x + px(8), cy = y + rowH * 0.5f;
                if (i < now)
                    ui::checkMark(cx, cy, px(13), theme::kTeal, px(2), 1.0f);
                else if (i == now && paused) // two bars: waiting on something
                {
                    rect({cx - px(4), cy - px(5), px(3), px(10)}, mark, px(1));
                    rect({cx + px(1), cy - px(5), px(3), px(10)}, mark, px(1));
                }
                else
                    circle(cx, cy, px(i == now ? 5.0f : 3.0f), i == now ? mark : theme::ink(0.22f));
                const std::string count = i == now ? stageCount(s) : std::string();
                const float countW = count.empty() ? 0 : std::ceil(measure(kFontBody, px(12.5f), count)) + px(2);
                ui::label(i == now ? kFontSemibold : kFontBody, px(13.5f), {body.x + px(26), y, w - px(32) - countW, rowH},
                          i == now ? theme::kText : i < now ? theme::kDim : theme::kFaint, tr(kStageNames[i]));
                if (!count.empty())
                    ui::label(kFontBody, px(12.5f), {body.x + w - countW, y, countW, rowH}, theme::kDim, count, ui::Align::Right);
            }
            y += px(8);
        }

        float stepBuild(App &app, Rect body, Rect &footer, bool footerPass)
        {
            const pb::Status &s = buildStatus();
            const bool running = s.state == "tools" || s.state == "building";
            const bool again = s.state == "failed" || s.state == "stopped";
            if (footerPass)
            {
                if (running)
                {
                    if (footerButton(footer, tr("Stop"), ButtonStyle::Secondary) && pb::control())
                    {
                        pb::markStopped(pb::control()->root());
                        pb::control()->stop();
                        g_build.state = "stopped";
                        g_build.code = "user";
                        g_build.hot = false;
                        g_buildRead = buildClock() + 2;
                    }
                }
                else if (footerButton(footer, again ? tr("Continue") : s.tools ? tr("Start building") : tr("Download and build"),
                                      ButtonStyle::Primary, theme::icon::kDownload, app.disc.ok))
                    startBuild(app);
                if (!running && footerButton(footer, tr("Back"), ButtonStyle::Ghost, 0, true, false))
                    g_buildView = false;
                return 0;
            }
            float y = header({body.x, body.y, body.w, 0}, trf("STEP {0} OF {1}", {"2", "2"}), theme::kPink, tr("Build on this phone"),
                             running || again ? std::string() : tr("Your disc stays on the phone. Takes about an hour: keep the charger in."));
            if (running || again)
            {
                if (running)
                    ui::wakeAt(ui::state.wall + 1.0); // the next progress, with nothing touched
                // a wide, short screen (a phone on its side): the list on the left, what is going on beside it
                const bool beside = body.w >= px(560);
                const float top = y;
                stageList(s, beside ? Rect{body.x, y, px(260), body.h} : body, y);
                const float listEnd = y;
                if (beside)
                {
                    core::cutLeft(body, px(280));
                    y = top;
                }
                if (s.total > 0)
                {
                    ui::progressBar(ui::id("#buildbar"), {body.x, y + px(beside ? 8 : 0), std::min(body.w, px(420)), px(6)},
                                    float(double(s.done) / double(s.total)), theme::kPink, theme::kTeal);
                    y += px(beside ? 24 : 16);
                }
                if (s.hot || again)
                    stepNote(body, y, buildProblem(s), s.state == "failed" ? theme::kRed : theme::kAmber);
                else
                    stepNote(body, y, stageWhat(s), theme::kText);
                if (const std::string time = timeLine(s); !time.empty())
                    stepNote(body, y, time);
                if (running)
                    stepNote(body, y, tr("You can leave the app or turn the screen off."), theme::kFaint);
                else if (!app.disc.ok)
                    stepNote(body, y, tr("Choose your disc first."), theme::kAmber);
                y = std::max(y, listEnd);
            }
            else
            {
                if (!app.disc.ok)
                    stepNote(body, y, tr("Choose your disc first."), theme::kAmber);
                if (!s.tools)
                    stepNote(body, y, trf("First it downloads the build tools: about {0} MB from {1} (Termux, a free software project). Mobile data may cost money.",
                                          {std::to_string(pb::kAboutDownloadMb), pb::kSourceName}), theme::kText);
                stepNote(body, y, tr("Rather use a computer? Make the pack there and choose the file."));
            }
            return y;
        }

        // ---- the phone's second step: the game pack --------------------------------------------------------------------
        // The game's code is made from the disc on a computer and comes as one file. Like the disc step, a zone that shows
        // what is there and is the button; under it what to do about it.
        float stepPack(App &app, Rect body, Rect &footer, bool footerPass)
        {
            const launcher::pack::Status &st = app.packStatus;
            if (canBuild())
            {
                const std::string &state = buildStatus().state;
                if (g_buildView || buildDemo() || state == "tools" || state == "building")
                    return stepBuild(app, body, footer, footerPass);
            }
            if (footerPass)
            {
                if (st.ready())
                {
                    leaveButton(footer);
                    if (footerButton(footer, tr("Choose another"), ButtonStyle::Secondary))
                        choosePack();
                }
                else if (footerButton(footer, tr("Choose the pack"), ButtonStyle::Primary, theme::icon::kOpenFile))
                    choosePack();
                if (canBuild() && footerButton(footer, tr("Build on this phone"), ButtonStyle::Secondary))
                    g_buildView = true;
                if (footerButton(footer, tr("Back to the disc"), ButtonStyle::Ghost, 0, true, false))
                    shell.pinnedStep = kStepDisc;
                return 0;
            }
            float y = body.y;
            y = header({body.x, y, body.w, 0}, trf("STEP {0} OF {1}", {"2", "2"}), theme::kPink, tr("Game pack"),
                       tr("Bring the game pack from your computer and choose it here."));

            using launcher::pack::State;
            const bool none = st.state == State::None;
            const Color tone = st.ready() ? theme::kTeal : none ? theme::kDim : st.state == State::Old ? theme::kAmber : theme::kRed;
            const std::string status = launcher::pack::line(st);
            const float textX = px(120);
            const std::string made = st.source.empty() ? std::string() : trf("Prepared with {0}", {st.source});
            const float paraH = none ? 0 : ui::paragraphHeight(kFontBody, px(theme::smallText()), body.w - textX - px(24), status);
            // "Prepared with 0.1.0 (commit)" wraps on a phone instead of ending in "..."
            const float madeH = none || made.empty() ? 0 : ui::paragraphHeight(kFontBody, px(theme::smallText()), body.w - textX - px(24), made, 1.3f);
            const float statusY = made.empty() ? px(82) : px(84) + madeH;
            const Rect zone{body.x, y, body.w, std::max(px(132), statusY + paraH + px(18))};
            const ui::Interaction in = ui::interact(ui::id("#packzone"), zone, true);
            ui::Widget &w = *in.w;
            const Rect box = zone;
            rectEx(box, theme::kWell, theme::kWellBottom, px(14),
                   st.ready() ? withAlpha(theme::kTeal, 0.35f) : theme::ink(0.10f + 0.06f * w.hover), px(1.5f));
            circle(box.x + px(64), box.y + px(66), px(34), withAlpha(tone, 0.10f));
            drawIcon(kFontIcons, px(30), box.x + px(64), box.y + px(66), tone, theme::icon::kDownload);
            const float tx = box.x + textX, tw = box.right() - tx - px(24);
            if (none)
                ui::label(kFontSemibold, px(17), {tx, box.y, tw, box.h}, theme::kText, tr("Choose a game pack"));
            else
            {
                // the name, under it what it is (a pill: the longest word in a longer language needs its own line), then
                // what it was made with, then the status in words
                const std::string tag = tr(st.ready() ? TR_NOOP("VERIFIED") : st.state == State::Old ? TR_NOOP("OLD PACK") : TR_NOOP("NOT USABLE"));
                ui::label(kFontSemibold, px(16), {tx, box.y + px(20), tw, px(24)}, theme::kText, tr("Game pack"));
                ui::pill({tx, box.y + px(50), ui::pillWidth(tag), px(22)}, tag, tone);
                if (!made.empty())
                    ui::paragraph(kFontBody, px(theme::smallText()), {tx, box.y + px(80), tw, 0}, theme::kFaint, made, 1.3f);
                ui::paragraph(kFontBody, px(theme::smallText()), {tx, box.y + statusY, tw, 0}, st.ready() ? theme::kDim : tone, status);
            }
            if (in.clicked)
                choosePack();
            ui::tooltip(ui::id("#packzone"), zone, tr("Choose a game pack"));
            y += zone.h + px(18);
            stepNote(body, y, launcher::pack::help(st), st.ready() ? theme::kFaint : theme::kDim);
            return y;
        }

        void drawStep(App &app, int step, Rect card)
        {
            const Rect inner = card.inset(px(theme::touchFirst ? 20 : 36), 0);
            Rect body = inner;
            core::cutTop(body, px(30));
            using StepFn = float (*)(App &, Rect, Rect &, bool);
            const StepFn fn = step == kStepPack ? stepPack : step == kStepFolder ? stepFolder : step == kStepDisc ? stepDisc
                              : step == kStepTools ? stepTools : stepGame;
            float footerH = px(theme::touchFirst ? 80 : 72);
            g_footer = FooterMode();
            if (phoneUpright())
            {
                // count the buttons the footer will have: that many rows under the body
                g_footer.dry = true;
                Rect probe = body;
                fn(app, body, probe, true);
                int n = g_footer.count + (shell.setupOpen && !setupNeeded(app) && !g_footer.leaves ? 1 : 0);
                g_footer.dry = false;
                g_footer.stacked = true;
                footerH = px(12 + 12) + float(std::max(n, 1)) * px(theme::minTap() + 8) - px(8);
            }
            const Rect footer = core::cutBottom(body, footerH);
            rect({card.x, footer.y, card.w, 1}, theme::ink(0.05f));
            const ui::Id scrollId = ui::id("#setup-scroll", step);
            ui::beginScroll(scrollId, {card.x, body.y, card.w, body.h - px(6)});
            Rect unused = footer;
            const float bottom = fn(app, body, unused, false);
            ui::endScroll(scrollId, bottom + px(16));
            // the step's state, in the card's top right corner (it stays put while the card scrolls)
            ui::statusBadge(ui::id("#stepbadge", step), card.right() - px(40), card.y + px(40), px(15),
                            step == kStepPack ? packStatus(app) : stepStatus(app, step),
                            launcher::caps().hasSetupPipeline ? step + 1 : step == kStepPack ? 2 : 1);
            Rect row = footer.inset(0, px(g_footer.stacked ? 12 : 14));
            fn(app, body, row, true);
            // everything ready and Setup opened from Home: a way back, beside the step's own buttons
            if (shell.setupOpen && !setupNeeded(app) && !g_footer.leaves && footerButton(row, tr("Close") + "##setup", ButtonStyle::Secondary))
            {
                shell.setupOpen = false;
                shell.pinnedStep = -1;
            }
        }

        // The rail: the four steps' titles (the brand font when the player has one) on a line that fills in green as
        // they are done, and a solid box behind the step shown: each step has a box of its own
        // shape (four corners set off its text a little, each differently), and moving to another step carries the
        // box there while its corners travel from the old shape into the new one. The step's state is a badge on its
        // card, not here.
        void drawRail(App &app, Rect r, int shown)
        {
            const int n = kStepCount;
            const float x0 = r.x + px(40), x1 = r.right() - px(40);
            const float gap = (x1 - x0) / float(n - 1);
            const bool brand = fontFound(kFontBrand);
            const Font titleFont = brand ? kFontBrand : kFontSemibold;
            const float titleSize = brand ? px(23) : px(15.5f), lineSize = px(12);
            const float titleY = r.y + px(6), lineY = r.y + px(34);
            const float titleMid = titleY + px(13);

            // done steps fill the line in teal, on a spring
            int done = 0;
            while (done < n && stepStatus(app, done) == ui::Status::Good)
                ++done;
            ui::Widget &w = ui::widget(ui::id("#rail"));
            if (w.fresh)
                w.spring.snap(float(std::max(done - 1, 0)));
            ui::spring(w.spring, float(std::max(done - 1, 0)), 120, 0.9f);

            // each step's box: around its title and line, then its corners pushed in or out (logical units:
            // x, y of top-left, top-right, bottom-right, bottom-left; + is right / down)
            static const float kShapes[kStepCount][8] = {
                {-6, 3, 8, -4, 4, 5, -9, -2},
                {7, -5, -5, 3, 9, -3, -3, 6},
                {-8, -3, 5, 6, -4, -4, 8, 3},
                {4, 5, -9, -2, 6, 4, -5, -5},
            };
            std::string lines[kStepCount];
            Rect boxes[kStepCount];
            float textW[kStepCount];
            float shapes[kStepCount][8];
            for (int i = 0; i < n; ++i)
            {
                lines[i] = stepLine(app, i);
                textW[i] = std::max(measure(titleFont, titleSize, stepName(i)), measure(kFontBody, lineSize, lines[i]));
                const float bw = std::min(textW[i] + px(44), gap * 0.9f);
                boxes[i] = {x0 + gap * float(i) - bw * 0.5f, r.y - px(6), bw, px(66)};
                const Rect &b = boxes[i];
                const float corners[8] = {b.x, b.y, b.right(), b.y, b.right(), b.bottom(), b.x, b.bottom()};
                for (int k = 0; k < 8; ++k)
                    shapes[i][k] = corners[k] + px(kShapes[i][k]);
            }

            // the line, in pieces between the steps' text, at the titles' height
            const float lineH = px(2);
            const float fillTo = x0 + gap * w.spring.value;
            for (int i = 0; i + 1 < n; ++i)
            {
                const float a = x0 + gap * float(i) + textW[i] * 0.5f + px(18);
                const float b = x0 + gap * float(i + 1) - textW[i + 1] * 0.5f - px(18);
                if (b <= a)
                    continue;
                rect({a, titleMid - lineH * 0.5f, b - a, lineH}, theme::ink(0.08f), lineH * 0.5f);
                if (done > 0 && fillTo > a)
                    gradient({a, titleMid - lineH * 0.5f, std::min(b, fillTo) - a, lineH}, theme::kTeal,
                             mix(theme::kTeal, rgb(0xFFFFFF), 0.2f), lineH * 0.5f, Gradient::Horizontal);
            }

            // the box: where it is along the rail (a spring, no overshoot past a step), its corners blended between
            // the shapes of the two steps it is between
            ui::Widget &box = ui::widget(ui::id("#railbox"));
            const int target = std::clamp(shown, 0, n - 1);
            if (box.fresh)
                box.spring.snap(float(target));
            ui::spring(box.spring, float(target), 600, 1.0f); // there in about a quarter of a second
            const float pos = std::clamp(box.spring.value, 0.0f, float(n - 1));
            const int from = std::min(int(pos), n - 2);
            const float t = pos - float(from);
            float corners[8];
            for (int k = 0; k < 8; ++k)
                corners[k] = core::lerp(shapes[from][k], shapes[from + 1][k], t);
            quad(corners, theme::kPink);
            const float boxCx = (corners[0] + corners[2] + corners[4] + corners[6]) * 0.25f;

            for (int i = 0; i < n; ++i)
            {
                const float cx = x0 + gap * float(i);
                // the step's own box is where it takes clicks: nothing beside the rail is covered
                const Rect hit = boxes[i];
                const ui::Interaction in = ui::interact(ui::id("#railstep", i), hit, true);
                if (in.clicked)
                {
                    shell.pinnedStep = i;
                }
                // how far inside the moving box this step is: on the box its text turns white
                const float inside = core::clamp01(1.0f - std::fabs(boxCx - cx) / (gap * 0.5f));
                if (i != target && in.w->hover > 0.01f)
                    quad(shapes[i], theme::ink(0.05f * in.w->hover * (1 - inside)));
                const ui::Status status = stepStatus(app, i);
                const Color titleColor = mix(mix(theme::kDim, theme::kText, in.w->hover), theme::kOnPink, inside);
                ui::label(titleFont, titleSize, {cx - gap * 0.5f, titleY, gap, px(26)}, titleColor, stepName(i), ui::Align::Centre);
                const Color lineColor = mix(status == ui::Status::Warning ? theme::kAmber : theme::kFaint, withAlpha(theme::kOnPink, 0.88f), inside);
                ui::label(kFontBody, lineSize, {cx - gap * 0.5f, lineY, gap, px(18)}, lineColor, lines[i], ui::Align::Centre);
                if (in.w->focus > 0.01f)
                    outline(hit.inset(-px(4)), withAlpha(theme::kText, in.w->focus), px(2), px(6));
            }
        }
    }

    namespace
    {
        // the folder block's head: its name, CHOSEN or DEFAULT, what it holds, where it is and the free space there
        void folderHead(App &app, Rect body, float &y, std::string_view title, bool chosen, std::string_view holds)
        {
            const std::string tag = tr(chosen ? TR_NOOP("CHOSEN") : TR_NOOP("DEFAULT"));
            ui::label(kFontSemibold, px(15.5f), {body.x, y, body.w, px(24)}, theme::kText, title);
            ui::pill({body.right() - ui::pillWidth(tag), y + px(1), ui::pillWidth(tag), px(22)}, tag, chosen ? theme::kPink : theme::kFaint);
            y += px(28);
            stepNote(body, y, holds, theme::kFaint);
            y += row({body.x, y, body.w, 0}, tr("Location"), launcher::pathText(app.build));
            if (app.doctor.isObject())
                y += row({body.x, y, body.w, 0}, tr("Free space"),
                         trf("{0} free on that drive  (a build needs about {1})",
                             {gigabytes(app.doctor["folder"]["free_bytes"].num()), gigabytes(app.doctor["folder"]["need_bytes"].num())}));
            y += px(6);
        }
    }

    void drawFolderBody(Rect body, float &y)
    {
        App &app = *shell.app;
        const bool locked = app.busy() || app.gameRunning;
        // the data home (src/util/sa_home.h): one folder for the game, its settings, saves, mods and logs
        if (app.homeMode())
        {
            const bool chosen = app.paths.mode == "setting" || app.paths.mode == "env";
            folderHead(app, body, y, tr("Data folder"), chosen,
                       tr("Your built game, settings, saves, mods and logs. Your disc stays where it is."));
            float bx = body.x;
            const std::string otherL = tr("Change folder");
            const float w1 = ui::buttonWidth(otherL, theme::icon::kFolder);
            if (ui::button(otherL, {bx, y, w1, px(38)}, ButtonStyle::Secondary, theme::icon::kFolder,
                           !locked && app.paths.mode != "env"))
            {
                const std::filesystem::path start = app.paths.home.parent_path();
                shell.pending = [start] {
                    std::filesystem::path picked;
                    if (platform::openFolderDialog(picked, tr("Choose the data folder").c_str(), start))
                        shell.app->startHomeSet(picked);
                };
            }
            bx += w1 + px(8);
            if (app.paths.mode == "setting")
            {
                const std::string defL = tr("Use the default");
                const float w2 = ui::buttonWidth(defL);
                if (ui::button(defL, {bx, y, w2, px(38)}, ButtonStyle::Ghost, 0, !locked))
                    app.startHomeReset();
                bx += w2 + px(8);
            }
            if (ui::button(tr("Open") + "##home", {bx, y, ui::buttonWidth(tr("Open")), px(38)}, ButtonStyle::Ghost))
                launcher::openFolder(app.build);
            y += px(48);
        }
        // the build folder of a clone set up before the data home: the launcher knows it without the check
        else
        {
            const bool custom = app.buildCustom();
            folderHead(app, body, y, tr("Build folder"), custom, tr("Needs about 1 to 3 GB."));
            float bx = body.x;
            const std::string otherL = tr("Change folder");
            const float w1 = ui::buttonWidth(otherL, theme::icon::kFolder);
            if (ui::button(otherL, {bx, y, w1, px(38)}, ButtonStyle::Secondary, theme::icon::kFolder, !locked))
                chooseBuildDir(app.build.parent_path());
            bx += w1 + px(8);
            if (custom)
            {
                const std::string defL = tr("Use the default");
                const float w2 = ui::buttonWidth(defL);
                if (ui::button(defL, {bx, y, w2, px(38)}, ButtonStyle::Ghost, 0, !locked))
                {
                    app.startBuildDirCheck(app.root / "build");
                    shell.awaitingBuildDir = true;
                }
                bx += w2 + px(8);
            }
            if (ui::button(tr("Open") + "##build", {bx, y, ui::buttonWidth(tr("Open")), px(38)}, ButtonStyle::Ghost))
                launcher::openFolder(app.build);
            y += px(48);
            if (app.gameRunning)
                stepNote(body, y, tr("Quit the game to change it."), theme::kAmber);
        }
        y += px(14);
        {
            ui::label(kFontSemibold, px(15.5f), {body.x, y, body.w, px(24)}, theme::kText, tr("Source folder"));
            y += px(28);
            stepNote(body, y, app.homeMode() ? tr("The launcher's scripts and the source code.")
                                       : tr("The launcher and recompiled code. Move the whole folder to move it."),
                 theme::kFaint);
            y += row({body.x, y, body.w, 0}, tr("Location"), launcher::pathText(app.root));
            if (app.doctor.isObject())
            {
                const launcher::Json &m = app.doctor["memory"];
                y += row({body.x, y, body.w, 0}, tr("PC memory"), m["message"].str(), m["ok"].boolean() ? theme::kText : theme::kAmber);
            }
            y += px(6);
            const std::string openLabel = tr(launcher::os::kWindows ? TR_NOOP("Open in Explorer") : launcher::os::kMac ? TR_NOOP("Show in Finder") : TR_NOOP("Open the folder"));
            if (ui::button(openLabel, {body.x, y, ui::buttonWidth(openLabel, theme::icon::kOpen), px(38)}, ButtonStyle::Ghost, theme::icon::kOpen))
                launcher::openFolder(app.root);
            y += px(52);
        }
        if (!app.doctorDone || app.doctorCached)
        {
            if (!app.doctorDone)
                checking(body, y);
            return;
        }
        if (app.doctorFailed())
        {
            checkFailed(app, body, y);
            return;
        }
        const launcher::Json &f = app.doctor["folder"];
        // "Worth fixing" asks for something; "Heads up" (the doctor's level "info") works as it is
        for (int pass = 0; pass < 2; ++pass)
            for (size_t i = 0; i < f["warnings"].size(); ++i)
            {
                const bool info = f["warnings"][i]["level"].str() == "info";
                if (info == (pass == 1))
                    callout(body, y, info ? theme::kTeal : theme::kAmber, tr(info ? TR_NOOP("Heads up") : TR_NOOP("Worth fixing")),
                            f["warnings"][i]["message"].str());
            }
    }

    ui::Status packStatus(const App &app)
    {
        using launcher::pack::State;
        switch (app.packStatus.state)
        {
        case State::Ready: return ui::Status::Good;
        case State::Old: return ui::Status::Warning;
        case State::Bad: return ui::Status::Failed;
        default: return ui::Status::Missing;
        }
    }

    void pollPhoneBuild()
    {
        if (!pb::control() || buildStatus().state != "done" || shell.pending)
            return;
        g_build.state.clear();
        shell.pending = [] {
            const fs::path root = pb::control()->root();
            launcher::pack::PackSource source;
            source.path = pb::packFile(root);
            source.name = launcher::pathText(source.path.filename());
            std::string message;
            const bool ok = shell.app->importPack(source, message);
            std::error_code ec;
            if (ok)
                pb::clearWork(root);
            else
                fs::remove(root / "status.txt", ec); // not tried again by itself; the pack file stays
            g_buildView = false;
            g_buildRead = -1;
            toast(message, ok ? theme::kTeal : theme::kRed);
        };
    }

    // The file dialog for the pack, between frames. SA_LAUNCHER_PICK_PACK names the file instead and nothing opens (tests):
    // a screenshot run has no between-frames, so the pick is imported at once; without the variable it never opens a dialog.
    void choosePack()
    {
        auto importPicked = [](const fs::path &picked) {
            launcher::pack::PackSource source;
            source.path = picked;
            source.name = launcher::pathText(picked.filename());
            std::string message;
            const bool ok = shell.app->importPack(source, message);
            toast(message, ok ? theme::kTeal : theme::kRed);
        };
        const char *scripted = std::getenv("SA_LAUNCHER_PICK_PACK");
        if (scripted && *scripted)
        {
            if (shell.options.screenshot)
                importPicked(launcher::pathFrom(scripted));
            else
                shell.pending = [importPicked, path = launcher::pathFrom(scripted)] { importPicked(path); };
            return;
        }
        if (shell.options.screenshot)
            return;
        shell.pending = [importPicked] {
            fs::path picked;
            if (platform::openFileDialog(picked, tr("Choose the game pack").c_str(),
                                         {{tr("Game pack (*.sapack)").c_str(), "*.sapack"}, {tr("All files").c_str(), "*"}}))
                importPicked(picked);
        };
    }

    // --demo pack:none|ok|old|bad (screenshots): the pack's status as given and the disc as verified, so Home and Setup show
    // what a phone with that pack shows. Nothing is read from disk.
    void applyPackDemo(App &app)
    {
        if (app.packDemo || shell.options.demo.rfind("pack:", 0) != 0)
            return;
        launcher::pack::Status status;
        if (!launcher::pack::demoStatus(shell.options.demo.substr(5), status))
            return;
        app.packStatus = status;
        app.packDemo = true;
        app.disc.ok = true;
        app.disc.code = "ok";
        app.discChecked = true;
        app.iso = "GTA_SA.iso";
    }

    void drawSetup(Rect r)
    {
        App &app = *shell.app;
        applyPackDemo(app);
        const bool firstFrame = g_lastFrame + 1 < ui::state.frame;
        g_lastFrame = ui::state.frame;

        // which step: the one a button or the rail asked for, else where the walk is. Nothing here moves it on by itself.
        const int target = shell.pinnedStep >= 0 ? shell.pinnedStep : shell.walkStep >= 0 ? shell.walkStep : firstStep();
        shell.walkStep = target;
        if (firstFrame)
        {
            shell.step = target;
            shell.previousStep = -1;
        }
        if (target != shell.step)
        {
            g_direction = target > shell.step ? 1 : -1;
            shell.previousStep = shell.step;
            shell.step = target;
            shell.stepSince = ui::state.time;
            shell.showDrives = false;
        }

        const double since = shell.mode == Mode::Setup ? shell.modeSince : ui::state.time;
        Rect area = r.inset(px(theme::touchFirst ? 12 : 40), 0);
        core::cutTop(area, px(theme::touchFirst ? 12 : 26));
        core::cutBottom(area, px(theme::touchFirst ? 12 : 28));
        const float width = std::min(area.w, px(800));
        area = {area.cx() - width * 0.5f, area.y, width, area.h};

        if (launcher::caps().hasSetupPipeline && !phoneUpright()) // upright, the step's own "STEP 2 OF 4" says where you are
        {
            pushReveal(since, 0, 10);
            drawRail(app, core::cutTop(area, px(64)), shell.step);
            popReveal();
            core::cutTop(area, px(14));
        }

        // the card; the step inside slides in from the side it comes from
        pushReveal(since, 2, 18);
        ui::card(area);
        render::pushClip(area);
        const float t = ui::state.motion > 0 ? float((ui::state.time - shell.stepSince) / 0.42) : 1.0f;
        if (t < 1 && shell.previousStep >= 0 && shell.previousStep != shell.step)
        {
            const float e = core::easeOutCubic(t);
            ui::keepAnimating();
            ui::pushDisabled();
            render::pushOpacity(1 - core::clamp01(t * 2.2f));
            render::pushOffset(-g_direction * e * px(60), 0);
            drawStep(app, shell.previousStep, area);
            render::popOffset();
            render::popOpacity();
            ui::popDisabled();
            render::pushOpacity(core::clamp01((t - 0.15f) / 0.6f));
            render::pushOffset(g_direction * (1 - e) * px(60), 0);
            drawStep(app, shell.step, area);
            render::popOffset();
            render::popOpacity();
        }
        else
            drawStep(app, shell.step, area);
        render::popClip();
        popReveal();
    }
}
