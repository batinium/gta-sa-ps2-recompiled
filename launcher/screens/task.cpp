// Task: a build, the installer, a disc copy or a restore takes the window. A large percentage
// whose digits roll, a bar with a sheen, the time so far and left, the stages as a timeline whose spinners turn into
// checks, and the log in a drawer that rises from the bottom. A failure slides in a card with what went wrong and what
// to do; success says so and offers what's next.
#include "shell.h"
#include "library_wave.h"

#include "core/i18n.h"
#include "model/system.h"
#include "platform/platform.h"

#include <cmath>

namespace screens
{
    using namespace render;
    using core::mix;
    using core::withAlpha;
    using core::rgb;
    using ui::ButtonStyle;

    namespace
    {
        core::Spring g_drawer;
        double g_finishedAt = -1;
        const launcher::Task *g_seenTask = nullptr;

        // what a finished job says, by its kind; the others are in doneMessage()
        constexpr const char *kDone[][2] = {
            {"self_update", TR_NOOP("Updated. The launcher restarts, then rebuild the game from Home.")},
            {"report", TR_NOOP("The report is ready.")},
            {"android_pack", TR_NOOP("The pack is ready. Copy it to your phone and import it in the app. Don't share it.")},
            {"restore", TR_NOOP("Saves restored. Your previous saves are in a backup too.")},
            {"android_apk", TR_NOOP("The Android app is built. It has no game code, so you can share it.")},
            {"android_sdk", TR_NOOP("The Android build tools are installed.")},
            {"home_migrate", TR_NOOP("Your data is copied. The old folders are untouched.")},
            {"home_disc", TR_NOOP("The disc is copied to the data folder.")},
            {"disc_shrink", TR_NOOP("The game now uses the smaller copy. Your .iso is still there: delete it yourself if you want the space.")},
            {"ios_build", TR_NOOP("Built. It contains your game code, so don't share it.")},
            {"ios_file", TR_NOOP("Your iPhone app is ready. Don't share it: your game is in it.")},
            {"ios_run", TR_NOOP("Started. If it doesn't open, trust your Apple ID in Settings > General > VPN & Device Management.")},
            {"ios_disc", TR_NOOP("The disc is on the device.")},
            {"phone_install", TR_NOOP("Installed. Open the app on your phone.")},
        };

        std::string doneMessage(const launcher::Task &t, double elapsed)
        {
            if (t.kind == "tools")
                return t.result["message"].str().empty() ? tr("The build tools are installed.") : t.result["message"].str();
            if (t.kind == "rip")
                return trf("Copied to {0}.", {t.result["iso"].str()});
            for (const auto &[kind, text] : kDone)
                if (t.kind == kind)
                    return tr(text);
            return trf(t.kind == "build" ? "Done in {0}. The game is ready." : "Done in {0}.", {duration(elapsed)});
        }

        // one row of the timeline
        float stageRow(const launcher::Task &t, size_t i, Rect r, double now, bool failed)
        {
            const launcher::Task::Stage &s = t.stages[i];
            const bool last = i + 1 == t.stages.size();
            const bool running = !t.finished && last;
            const bool broke = failed && last;
            ui::Status status = ui::Status::Good;
            if (running)
                status = ui::Status::Running;
            else if (broke)
                status = ui::Status::Failed;
            else if (t.cancelled && last)
                status = ui::Status::Missing;
            const float h = px(36);
            // a line joins the badges
            if (i > 0)
                rect({r.x + px(12) - px(1), r.y - px(12), px(2), px(12) + px(2)}, theme::ink(0.07f));
            ui::statusBadge(ui::id("#stage", int(i)), r.x + px(12), r.y + h * 0.5f, px(10), status);
            const Color c = running ? theme::kText : broke ? theme::kRed : theme::kDim;
            ui::label(running ? kFontSemibold : kFontBody, px(theme::bodyText()), {r.x + px(36), r.y, r.w - px(120), h}, c, s.title);
            if (s.end != 0 || running)
                ui::label(kFontBody, px(theme::smallText()), {r.right() - px(90), r.y, px(90), h}, theme::kFaint,
                          duration(std::max(0.0, (s.end != 0 ? s.end : now) - s.start)), ui::Align::Right);
            return h + px(12);
        }
    }

    void drawTask(Rect r)
    {
        App &app = *shell.app;
        if (!app.task)
            return;
        launcher::Task &t = *app.task;
        const auto colors = libraryColors(app.settings.libraryPalette);
        const double since = shell.mode == Mode::Task ? shell.modeSince : ui::state.time;
        const double now = ui::state.wall;
        const bool failed = t.finished && !t.ok() && !t.cancelled;
        if (g_seenTask != &t)
        {
            g_seenTask = &t;
            g_finishedAt = t.finished ? ui::state.time - 10 : -1;
        }
        if (t.finished && g_finishedAt < 0)
            g_finishedAt = ui::state.time;
        const double elapsed = (t.finished ? t.endTime : now) - t.startTime;

        // the log drawer takes the bottom of the window when it's open
        // (a failure's card needs the room: the drawer is smaller beside it, and on a narrow window - a phone - closed until asked)
        const bool narrow = r.w < px(600);
        const bool shortWindow = r.h < px(560);
        const bool scrollFailure = failed;
        const bool autoLog = failed && !narrow && !shortWindow;
        const bool drawerOpen = shell.showLog || autoLog;
        ui::spring(g_drawer, drawerOpen ? 1.0f : 0.0f, 220, 0.86f);
        const float drawerH = shortWindow ? std::min(r.h * .28f, px(120))
                            : failed ? std::min(r.h * 0.30f, px(220)) : std::min(r.h * 0.42f, px(300));
        const float drawerY = r.bottom() - drawerH * core::clamp01(g_drawer.value);

        const float width = std::min(r.w - px(r.w < px(600) ? 32 : 80), px(820));
        Rect col{r.cx() - width * 0.5f, r.y + px(scrollFailure && (narrow || shortWindow) ? 8 : 34), width, drawerY - r.y - px(34)};
        // Reserve the action bar and log drawer. The header, error card and stages
        // scroll together when the card cannot fit above those controls.
        const ui::Id failureScroll = ui::id("#task-failure-scroll");
        if (scrollFailure)
            ui::beginScroll(failureScroll, {col.x, col.y, col.w, std::max(px(32), drawerY - px(74) - col.y)});
        float y = col.y;

        pushReveal(since, 0);
        const std::string &eyebrow = tr(!t.finished ? "IN PROGRESS" : t.cancelled ? "STOPPED" : failed ? "DIDN'T WORK" : "DONE");
        const std::string planNote;
        const Color eyebrowColor = !t.finished ? colors.accent : failed ? theme::kRed : t.cancelled ? theme::kDim : theme::kTeal;
        y = header({col.x, y, col.w, 0}, eyebrow, eyebrowColor, t.title, planNote);
        popReveal();
        y -= px(6);

        if (!t.finished)
        {
            pushReveal(since, 1);
            const std::string stageTitle = t.stages.empty() ? tr("Starting") : t.stages.back().title;
            if (t.total > 0)
            {
                const int pct = int(100.0 * t.done / t.total);
                const float size = fontFound(kFontBrand) ? px(80) : px(64);
                const FontMetrics m = metrics(kFontBrand, size); // the brand font when installed
                const float base = y + m.ascent;
                const float numW = ui::rollingNumber(ui::id("#pct"), kFontBrand, size, col.x - px(2), base, theme::kText, pct);
                drawText(kFontBrand, size * 0.5f, col.x + numW + px(4), base, theme::kDim, "%");
                const float tx = col.x + numW + px(44);
                ui::label(kFontSemibold, px(17), {tx, base - px(46), col.right() - tx, px(26)}, theme::kText, stageTitle);
                std::string line = trf("{0} so far", {duration(elapsed)});
                if (t.note == "compiling")
                    line += "  \xC2\xB7  " + trf("{0} of {1} steps", {std::to_string(t.done), std::to_string(t.total)});
                // the estimate is steps done against steps left: it says 0 while the last, biggest file compiles. When no step
                // finished for a while, say what is going on instead of a number that looks stuck
                const double stalled = t.lastStep > 0 ? now - t.lastStep : 0;
                if (t.note == "compiling" && stalled > 45)
                    line += "  \xC2\xB7  " + trf("{0} on one large file (that's normal)", {duration(stalled)});
                else if (t.eta >= 60)
                    line += "  \xC2\xB7  " + trf("about {0} left in this step", {duration(t.eta)});
                else if (t.eta >= 0)
                    line += "  \xC2\xB7  " + tr("less than a minute left in this step");
                else if (t.note == "linking") // the link's progress is its time against the last link's
                    line += "  \xC2\xB7  " + tr("taking longer than last time");
                ui::label(kFontBody, px(theme::smallText()), {tx, base - px(18), col.right() - tx, px(20)}, theme::kFaint, line);
                y = base + m.descent + px(14);
                ui::progressBar(ui::id("#bar"), {col.x, y, col.w, px(8)}, float(t.done) / float(t.total), colors.accent, mix(colors.accent, rgb(0xffffff), .20f));
            }
            else
            {
                ui::label(kFontSemibold, px(22), {col.x, y, col.w, px(34)}, theme::kText, stageTitle);
                y += px(42);
                std::string line = trf("{0} so far", {duration(elapsed)});
                if (t.note == "linking") // the first optimised link: nothing to estimate it from
                    line += "  \xC2\xB7  " + tr("one long step: optimising the whole game");
                ui::label(kFontBody, px(theme::smallText()), {col.x, y, col.w, px(20)}, theme::kFaint, line);
                y += px(30);
                ui::progressBar(ui::id("#bar"), {col.x, y, col.w, px(8)}, -1, colors.accent, mix(colors.accent, rgb(0xffffff), .20f));
            }
            y += px(36);
            popReveal();
            ui::wakeAt(std::floor(now) + 1.0); // the clocks
        }
        else if (failed)
        {
            // the card slides in and shakes once
            const launcher::ErrorHelp &help = launcher::errorHelp(t.errorCode);
            // the page this task was started from shows it again when it comes back (Mobile: on the step that started it)
            shell.outcome = {true, false, false, t.kind, help.title, std::string(help.fix) + (t.errorMessage.empty() ? "" : "\n" + t.errorMessage)};
            const float at = float(ui::state.time - g_finishedAt);
            const float shake = ui::state.motion > 0 && at < 0.5f ? std::sin(at * 46.0f) * (1 - at / 0.5f) * px(7) : 0.0f;
            if (ui::state.motion > 0 && at < 0.5f)
                ui::keepAnimating();
            const float textW = col.w - px(64);
            // the buttons, in order; they wrap to a second row when the window is narrow (a phone)
            const bool retry = t.kind == "build" || t.kind == "tools" || t.kind == "android_pack" || t.kind == "ios_build" || t.kind == "ios_file";
            enum Act { Again, Manual, OpenLog, CopyLog, ShowLogFile, Report, Close };
            struct Button
            {
                Act act;
                std::string text;
                char32_t icon;
                ButtonStyle style;
            };
            std::vector<Button> buttons;
            if (retry)
                buttons.push_back({Again, tr("Try again"), theme::icon::kRefresh, ButtonStyle::Primary});
            if (t.manualBlocked)
                buttons.push_back({Manual, tr("Install manually"), theme::icon::kDownload, retry ? ButtonStyle::Secondary : ButtonStyle::Primary});
            if (!t.errorLog.empty())
                buttons.push_back({OpenLog, tr("Open the log"), theme::icon::kDocument, ButtonStyle::Secondary});
            buttons.push_back({CopyLog, tr("Copy log"), theme::icon::kDocument, ButtonStyle::Secondary});
            if (launcher::caps().hasFileManager && t.logFile && t.logFile->isOpen())
                buttons.push_back({ShowLogFile, tr("Show the log file"), theme::icon::kFolder, ButtonStyle::Secondary});
            buttons.push_back({Report, launcher::caps().hasReportPanel ? tr("Report this problem") : tr("Make a report"), theme::icon::kBug, ButtonStyle::Ghost});
            buttons.push_back({Close, tr(retry ? "Close" : "OK"), 0, ButtonStyle::Ghost});
            const float rowW = col.w - px(72);
            std::vector<int> rowOf;
            int rows = 1;
            {
                float used = 0;
                for (const Button &b : buttons)
                {
                    const float w = std::min(ui::buttonWidth(b.text, b.icon), rowW);
                    if (used > 0 && used + px(8) + w > rowW)
                    {
                        ++rows;
                        used = 0;
                    }
                    used += (used > 0 ? px(8) : 0) + w;
                    rowOf.push_back(rows - 1);
                }
            }
            const std::string blockedNote = t.manualBlocked ? tr("A download was blocked. You can save the file by hand instead.") : std::string();
            const float h = px(26) + px(28) + (t.errorMessage.empty() ? 0 : ui::paragraphHeight(kFontBody, px(theme::bodyText()), textW - px(24), t.errorMessage) + px(8)) +
                            ui::paragraphHeight(kFontBody, px(15), textW - px(24), help.fix) +
                            (blockedNote.empty() ? 0 : ui::paragraphHeight(kFontBody, px(15), textW - px(24), blockedNote) + px(8)) + px(78) + float(rows - 1) * px(48);
            pushReveal(g_finishedAt, 0, 16);
            render::pushOffset(shake, 0);
            const Rect box{col.x, y, col.w, h};
            ui::card(box, theme::kErrorFill, theme::kRed);
            float by = box.y + px(24);
            drawIcon(kFontIcons, px(18), box.x + px(32), by + px(12), theme::kRed, theme::icon::kWarning);
            ui::label(kFontSemibold, px(18), {box.x + px(56), by, textW, px(26)}, theme::kText, help.title);
            by += px(34);
            if (!t.errorMessage.empty())
                by += ui::paragraph(kFontBody, px(theme::bodyText()), {box.x + px(56), by, textW - px(24), 0}, theme::kDim, t.errorMessage) + px(8);
            by += ui::paragraph(kFontBody, px(15), {box.x + px(56), by, textW - px(24), 0}, theme::kText, help.fix);
            if (!blockedNote.empty())
                by += px(8) + ui::paragraph(kFontBody, px(15), {box.x + px(56), by + px(8), textW - px(24), 0}, theme::kAmber, blockedNote);
            bool again = false, report = false, close = false, manual = false;
            float rowX = box.x + px(48);
            int currentRow = 0;
            for (size_t i = 0; i < buttons.size(); ++i)
            {
                const Button &b = buttons[i];
                if (rowOf[i] != currentRow)
                {
                    currentRow = rowOf[i];
                    rowX = box.x + px(48);
                }
                const float w = std::min(ui::buttonWidth(b.text, b.icon), rowW);
                const Rect at{rowX, box.bottom() - px(58) - float(rows - 1 - currentRow) * px(48), w, px(40)};
                rowX += w + px(8);
                const bool clicked = ui::button(b.text, at, b.style, b.icon);
                switch (b.act)
                {
                case Again:
                    again = clicked || (platform::input.key(platform::kKeyEnter) && !ui::state.focusVisible && ui::inputAllowed());
                    break;
                case Manual:
                    manual = clicked;
                    break;
                case OpenLog:
                    if (clicked)
                        launcher::openFile(app.root / launcher::pathFrom(t.errorLog));
                    break;
                case CopyLog:
                    if (clicked)
                        app.say(launcher::copyText(app.taskLogForCopy(t))
                                    ? tr("Log copied, without your name or device ids.")
                                    : tr("Couldn't reach the clipboard."));
                    break;
                case ShowLogFile:
                    if (clicked)
                        launcher::revealFile(t.logFile->path());
                    break;
                case Report:
                    report = clicked;
                    break;
                case Close:
                    close = clicked;
                    break;
                }
            }
            render::popOffset();
            popReveal();
            y += h + px(24);
            if (scrollFailure)
            {
                for (size_t i = 0; i < t.stages.size(); ++i)
                    y += stageRow(t, i, {col.x, y, col.w - px(14), 0}, now, failed);
                ui::endScroll(failureScroll, y + px(8));
            }
            if (t.manualBlocked)
            {
                shell.manualHint = true; // Home offers the page until the session ends
                shell.manualEntry = t.manualEntry;
            }
            if (again || report || close || manual)
            {
                const std::string kind = t.kind;
                const std::string entry = t.manualEntry;
                app.dismissTask();
                if (manual)
                {
                    offlineOpen(app, entry);
                    return; // the task is gone
                }
                if (again && kind == "build")
                    app.startBuildAgain();
                else if (again && kind == "tools")
                    app.startInstallTools();
                else if (again && kind == "android_pack")
                    app.startAndroidPack();
                else if (again && kind == "ios_build")
                    app.startIosBuild();
                else if (again && kind == "ios_file")
                    app.startIosFile();
                else if (report && launcher::caps().hasReportPanel)
                    reportOpenFor(app, kind); // the Report page, with this task's log among what goes in
                else if (report)
                    app.startReport();
                return; // the task is gone
            }
        }
        else if (!t.cancelled && t.kind == "build")
        {
            // Keep the next actions together, with full-width rows when a translation needs more room.
            pushReveal(g_finishedAt, 0, 12);
            const std::string message = doneMessage(t, elapsed);
            const float pad = px(18), innerW = col.w - 2 * pad;
            const bool badgeBeside = innerW >= px(300);
            const float textX = col.x + pad + (badgeBeside ? px(52) : 0);
            const float textW = innerW - (badgeBeside ? px(52) : 0);
            const float msgH = ui::paragraphHeight(kFontSemibold, px(17), textW, message);
            const float introH = std::max(msgH, badgeBeside ? px(40) : 0) + (badgeBeside ? 0 : px(46));
            struct DoneAction { const char *label; char32_t icon; ButtonStyle style; int action; };
            std::vector<DoneAction> actions;
            if (canPlay(app))
                actions.push_back({"Play", theme::icon::kPlay, ButtonStyle::Primary, 0});
            actions.push_back({"Manage game", theme::icon::kGame, ButtonStyle::Secondary, 1});
            actions.push_back({"Close", 0, ButtonStyle::Ghost, 2});
            const float gap = px(8), bh = px(theme::tap(40));
            std::vector<Rect> positions;
            float used = 0;
            int row = 0;
            for (const auto &a : actions)
            {
                const float w = std::min(innerW, ui::buttonWidth(tr(a.label), a.icon));
                if (used > 0 && used + gap + w > innerW)
                    ++row, used = 0;
                if (used > 0) used += gap;
                positions.push_back({col.x + pad + used, y + pad + introH + px(14) + row * (bh + gap), w, bh});
                used += w;
            }
            const Rect box{col.x, y, col.w, 2 * pad + introH + px(14) + (row + 1) * bh + row * gap};
            shadow(box.offset(0, px(4)), theme::shade(.32f), px(12), px(18));
            rectEx(box, colors.surface, mix(colors.surface, colors.top, .22f), px(18),
                   withAlpha(colors.accent, .24f), ui::hairline());
            ui::statusBadge(ui::id("#donebadge"), box.x + pad + px(20), box.y + pad + px(20), px(20), ui::Status::Good);
            ui::paragraph(kFontSemibold, px(17), {textX, box.y + pad + (badgeBeside ? 0 : px(46)), textW, 0}, theme::kText, message);
            shell.outcome = {true, true, false, t.kind, std::string(), message};
            int chosen = -1;
            for (size_t i = 0; i < actions.size(); ++i)
            {
                const auto &a = actions[i];
                if (ui::button(tr(a.label) + "##done", positions[i], a.style, a.icon))
                    chosen = a.action;
            }
            if (canPlay(app) && platform::input.key(platform::kKeyEnter) && !ui::state.focusVisible && ui::inputAllowed())
                chosen = 0;
            popReveal();
            y += box.h + px(24);
            if (chosen == 0)
            {
                play(app);
                return;
            }
            if (chosen == 1 || chosen == 2)
            {
                app.dismissTask();
                if (chosen == 1)
                    openSheet(Sheet::Settings);
                return;
            }
        }
        else
        {
            // done (or stopped): a check that draws itself, what happened, and what's next
            pushReveal(g_finishedAt, 0, 12);
            const std::string message = t.cancelled ? tr("Stopped. Start again to pick up where you left off.") : doneMessage(t, elapsed);
            // a narrow column (a phone) gives the text nearly all of the card; the card grows with the text
            const float msgW = std::max(px(160), col.w - (col.w < px(560) ? px(100) : px(300)));
            const float msgH = ui::paragraphHeight(kFontSemibold, px(16), msgW, message);
            const Rect box{col.x, y, col.w, std::max(px(116), px(24) + msgH + px(14) + px(38) + px(14))};
            ui::card(box, t.cancelled ? 0 : theme::kDoneFill);
            ui::statusBadge(ui::id("#donebadge"), box.x + px(46), box.cy(), px(20), t.cancelled ? ui::Status::Missing : ui::Status::Good);
            shell.outcome = {true, !t.cancelled, t.cancelled, t.kind, std::string(), message};
            float textY = box.y + px(24);
            ui::paragraph(kFontSemibold, px(16), {box.x + px(88), textY, msgW, 0}, theme::kText, message);
            Rect actions{box.x + px(88), box.bottom() - px(52), box.w - px(110), px(38)};
            bool ok = false;
            const bool enter = platform::input.key(platform::kKeyEnter) && !ui::state.focusVisible && ui::inputAllowed();
            ok = ui::button(tr("OK") + "##done", core::cutRight(actions, ui::buttonWidth(tr("OK")) + px(20)), ButtonStyle::Primary) || enter;
            core::cutRight(actions, px(8));
            if (t.kind == "report" && !t.cancelled &&
                ui::button(tr("Show the report"), core::cutRight(actions, ui::buttonWidth(tr("Show the report"), theme::icon::kFolder)),
                           ButtonStyle::Secondary, theme::icon::kFolder))
                launcher::revealFile(launcher::pathFrom(t.result["path"].str()));
            if (t.kind == "android_pack" && !t.cancelled &&
                ui::button(tr("Show the pack"), core::cutRight(actions, ui::buttonWidth(tr("Show the pack"), theme::icon::kFolder)),
                           ButtonStyle::Secondary, theme::icon::kFolder))
                launcher::revealFile(launcher::pathFrom(t.result["path"].str()));
            if (t.cancelled && (t.kind == "build" || t.kind == "tools"))
            {
                if (ui::button(tr("Start again"), core::cutRight(actions, ui::buttonWidth(tr("Start again"), theme::icon::kRefresh)),
                               ButtonStyle::Secondary, theme::icon::kRefresh))
                {
                    const std::string kind = t.kind;
                    app.dismissTask();
                    if (kind == "build")
                        app.startBuildAgain();
                    else
                        app.startInstallTools();
                    popReveal();
                    return;
                }
            }
            popReveal();
            y += box.h + px(24);
            if (ok)
            {
                app.dismissTask();
                return;
            }
        }

        // the stages as a timeline, scrolling if there are many
        if (!scrollFailure && !t.stages.empty())
        {
            pushReveal(since, 2);
            const float listBottom = drawerY - px(84);
            if (listBottom > y + px(40))
            {
                const Rect view{col.x, y, col.w, listBottom - y};
                const ui::Id scroll = ui::id("#stages");
                ui::beginScroll(scroll, view, !t.finished);
                float sy = view.y + px(4);
                for (size_t i = 0; i < t.stages.size(); ++i)
                    sy += stageRow(t, i, {view.x, sy, view.w - px(14), 0}, now, failed);
                ui::endScroll(scroll, sy);
            }
            popReveal();
        }

        // the bar of actions above the drawer
        pushReveal(since, 3);
        {
            Rect bar{col.x, drawerY - px(64), col.w, px(40)};
            const std::string &logLabel = tr(drawerOpen ? "Hide details" : "Show details");
            if (!autoLog && ui::button(logLabel, core::cutLeft(bar, ui::buttonWidth(logLabel, theme::icon::kList)), ButtonStyle::Ghost, theme::icon::kList))
                shell.showLog = !shell.showLog;
            if (!t.finished && t.kind != "install") // a few seconds, redone at the next start: nothing to cancel
            {
                const std::string &cancel = tr(t.cancelled ? "Stopping..." : "Cancel");
                if (ui::button(cancel, core::cutRight(bar, ui::buttonWidth(cancel, theme::icon::kStop)), ButtonStyle::Secondary, theme::icon::kStop, !t.cancelled))
                    openDialog(Dialog::CancelTask);
            }
        }
        popReveal();

        // the drawer
        if (g_drawer.value > 0.01f)
        {
            const Rect drawer{r.x, drawerY, r.w, r.bottom() - drawerY + px(20)};
            shadow(drawer.offset(0, -px(4)), theme::shade(0.7f * core::clamp01(g_drawer.value)), px(16), px(16));
            rectEx(drawer, theme::kBase, theme::kNight, {px(16), px(16), 0, 0}, theme::ink(0.06f), ui::hairline());
            rect({drawer.cx() - px(18), drawer.y + px(8), px(36), px(4)}, theme::ink(0.12f), px(2));
            const Rect inner{col.x - px(12), drawer.y + px(22), col.w + px(24), r.bottom() - drawer.y - px(36)};
            if (inner.h > px(40))
                ui::logView(ui::id("#log"), inner, t.log);
        }
    }
}
