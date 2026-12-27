// Report a problem: one page (a tab on a phone, a button in Logs on a computer) that says what a report is, lets the person
// choose what goes in (with sizes, thumbnails of their newest screenshots, their newest recordings, a box for their own
// words), makes the zip on this device, and hands it over: the share sheet on a phone, the folder on a computer, a link to
// the project's issue page and a one-line summary to paste. Nothing is uploaded by the launcher: the zip is a file the person
// sends. The model is model/report_plan.h; docs/LAUNCHER.md "Report a problem", docs/REPORTING.md.
#include "shell.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "core/i18n.h"
#include "core/input/tool_keys_core.h"
#include "core/png.h"
#include "core/text.h"
#include "model/report_plan.h"
#include "model/report_share.h"
#include "model/system.h"
#include "platform/platform.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>

namespace screens
{
    using namespace render;
    using core::alphaOf;
    using core::mix;
    using core::withAlpha;
    using ui::ButtonStyle;
    namespace rp = launcher::report;

    namespace
    {
        constexpr size_t kNotesMax = 4000;

        struct Thumb
        {
            bool tried = false, ok = false;
            int cols = 0, rows = 0;
            std::vector<uint32_t> cells; // the picture reduced to coloured cells (no image drawing in the renderer: a mosaic)
        };

        struct State
        {
            bool asked = false;
            double scannedAt = -100;
            rp::Folders folders;
            rp::Plan plan;
            rp::Job job;
            bool notesFocus = false;
            int revealFrames = 0;
            bool waitingForTool = false; // report.py runs as the task "report"
            bool made = false;
            launcher::Json json;         // the made report, as report.py / resultJson answer
            std::string error;           // why the last try failed
            std::vector<std::string> separate; // files shared next to the zip (a recording of its own)
            std::string demo;            // --screen sheet:report-made | report-notes (screenshots)
            std::map<std::string, Thumb> thumbs;
        };
        State g_st;

        bool useNative()
        {
            return !launcher::caps().runsTools || sa_env::flagExact("SA_REPORT_NATIVE", false);
        }

        std::string lowerExt(const std::string &name)
        {
            const size_t dot = name.rfind('.');
            std::string e = dot == std::string::npos ? "" : name.substr(dot);
            for (char &c : e)
                c = char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
            return e;
        }

        // buttons in a flow: they wrap when the line is full; a phone's column gives each its own line
        struct Flow
        {
            Rect r;
            float &y;
            float x;
            float lineH;
            bool stack;
            Flow(Rect r_, float &y_) : r(r_), y(y_), x(r_.x), lineH(px(theme::tap(38))), stack(phoneLike()) {}
            bool button(const std::string &label, ButtonStyle style, char32_t icon, bool enabled = true)
            {
                const float w = stack ? r.w : ui::buttonWidth(label, icon);
                if (x > r.x && x + w > r.right())
                {
                    x = r.x;
                    y += lineH + px(8);
                }
                const bool clicked = ui::button(label, {x, y, w, lineH}, style, icon, enabled);
                x += w + px(8);
                if (stack)
                {
                    x = r.x;
                    y += lineH + px(8);
                }
                return clicked;
            }
            void end()
            {
                if (!stack && x > r.x)
                    y += lineH + px(10);
                x = r.x;
            }
        };

        // ---- the screenshots' thumbnails: the picture reduced to a mosaic of 32 x 18 cells -------------------------------
        const Thumb &thumbOf(const rp::File &f)
        {
            Thumb &t = g_st.thumbs[launcher::pathText(f.path) + "|" + std::to_string(f.bytes)];
            return t;
        }

        // one picture per frame is read (a 1080p PNG takes a moment to inflate)
        void readThumbs()
        {
            for (const rp::File &f : g_st.plan.screenshots)
            {
                Thumb &t = g_st.thumbs[launcher::pathText(f.path) + "|" + std::to_string(f.bytes)];
                if (t.tried)
                    continue;
                t.tried = true;
                int w = 0, h = 0;
                std::vector<uint8_t> px8;
                if (lowerExt(f.name) == ".png" && core::readPng(f.path, w, h, px8) && w > 0 && h > 0)
                {
                    t.cols = 32;
                    t.rows = 18;
                    t.cells.assign(size_t(t.cols * t.rows), 0);
                    for (int cy = 0; cy < t.rows; ++cy)
                        for (int cx = 0; cx < t.cols; ++cx)
                        {
                            unsigned r = 0, g = 0, b = 0, n = 0;
                            for (int sy = 0; sy < 3; ++sy)
                                for (int sx = 0; sx < 3; ++sx)
                                {
                                    const int x = std::min(w - 1, int((double(cx) + (sx + 0.5) / 3.0) * w / t.cols));
                                    const int y = std::min(h - 1, int((double(cy) + (sy + 0.5) / 3.0) * h / t.rows));
                                    const uint8_t *p = &px8[(size_t(y) * size_t(w) + size_t(x)) * 4];
                                    r += p[0];
                                    g += p[1];
                                    b += p[2];
                                    ++n;
                                }
                            t.cells[size_t(cy * t.cols + cx)] = core::rgb((r / n << 16) | (g / n << 8) | (b / n));
                        }
                    t.ok = true;
                }
                ui::keepAnimating();
                return;
            }
        }

        void drawThumb(Rect r, const rp::File &f, bool on, int index)
        {
            const ui::Interaction in = ui::interact(ui::id("#shot", index), r, true);
            const Thumb &t = thumbOf(f);
            rect(r, theme::kWell, px(8));
            if (t.ok)
            {
                pushClip(r);
                const float cw = r.w / float(t.cols), ch = r.h / float(t.rows);
                for (int cy = 0; cy < t.rows; ++cy)
                    for (int cx = 0; cx < t.cols; ++cx)
                        rect({r.x + cx * cw, r.y + cy * ch, cw + 0.5f, ch + 0.5f}, t.cells[size_t(cy * t.cols + cx)]);
                popClip();
            }
            else
            {
                drawIcon(kFontIcons, px(22), r.cx(), r.cy() - px(8), theme::kFaint, theme::icon::kOpenFile);
                ui::label(kFontBody, px(11), {r.x + px(4), r.cy() + px(6), r.w - px(8), px(16)}, theme::kFaint, f.name, ui::Align::Centre);
            }
            if (!on)
                rect(r, withAlpha(theme::kBase, 0.35f), px(8)); // not chosen: dimmed
            outline(r, on ? theme::kPink : theme::ink(0.12f), on ? px(2.2f) : px(1), px(8));
            if (in.hovered)
                rect(r, theme::ink(0.06f), px(8));
            const float badge = px(22);
            const Rect b{r.right() - badge - px(6), r.y + px(6), badge, badge};
            circle(b.cx(), b.cy(), badge * 0.5f, on ? theme::kPink : withAlpha(theme::kBase, 0.7f));
            if (on)
                ui::checkMark(b.cx(), b.cy(), badge * 0.5f, theme::kBase, px(2));
            else
                outline({b.x, b.y, b.w, b.h}, theme::ink(0.35f), px(1.2f), badge * 0.5f);
        }

        // ---- the box for the person's own words ------------------------------------------------------------------------------
        // A wrapped text area: a tap focuses it, typing fills it, Backspace removes, Enter starts a new line. The caret is at
        // the end (a short note needs no more). A phone raises its keyboard and the page makes room for it (layout.keyboard).
        float notesBox(Rect r, std::string &text, bool &focus, ui::Id scroll, int &reveal)
        {
            const platform::Input &in = platform::input;
            const float inner = r.w - px(28);
            const float fontSize = px(theme::bodyText());
            const float textH = ui::paragraphHeight(kFontBody, fontSize, inner, text.empty() ? std::string("x") : text + "|");
            const float h = std::max(px(theme::tap(110)), std::min(textH + px(28), px(240)));
            const Rect box{r.x, r.y, r.w, h};
            const bool over = ui::mouseOver(box);
            const bool wasFocus = focus;
            // a finger: focus on a tap, as ui::textField (a drag that starts on the box scrolls the page and opens no keyboard)
            const bool tapped = ui::state.touch && ui::interact(ui::id("notesbox"), box, false).clicked;
            if (in.pressed[platform::kMouseLeft] && !(ui::state.touch && over))
                focus = over;
            if (tapped)
                focus = true;
            if (focus && ui::inputAllowed())
            {
                for (char32_t c : in.text)
                    if (c >= 32 && c != 127 && text.size() < kNotesMax)
                        core::appendUtf8(text, c);
                if (in.key(platform::kKeyEnter) && text.size() < kNotesMax)
                    text += '\n';
                if (in.key(platform::kKeyBackspace) && !text.empty())
                {
                    size_t n = text.size() - 1;
                    while (n > 0 && (text[n] & 0xC0) == 0x80)
                        --n;
                    text.erase(n);
                }
            }
            rectEx(box, theme::kWell, theme::kWellBottom, px(10), focus ? theme::kPink : theme::ink(0.10f), px(1.2f));
            if (over)
                ui::setCursor(platform::Cursor::Text);
            if (focus)
            {
                platform::wantTextInput(true);
                ui::wakeAt(ui::state.wall + 0.3);
            }
            if (text.empty())
                ui::paragraph(kFontBody, fontSize, {box.x + px(14), box.y + px(12), inner, 0}, theme::kFaint,
                              tr("What did you do, and what happened?"));
            else
            {
                const bool caret = focus && std::fmod(ui::state.wall, 1.0) < 0.55;
                ui::paragraph(kFontBody, fontSize, {box.x + px(14), box.y + px(12), inner, 0}, theme::kText, caret ? text + "|" : text + " ");
            }
            if (focus && (!wasFocus || layout.keyboard > px(1)))
                reveal = 40; // the keyboard comes up over a few frames: keep the box in view until it has
            if (reveal > 0 && focus)
            {
                --reveal;
                ui::scrollIntoView(scroll, box.y, box.bottom());
            }
            return h;
        }

        // ---- the checklist ----------------------------------------------------------------------------------------------------
        // a switch, a name, what it holds and how big; `detail` says more under it
        void checkRow(Rect r, float &y, const char *id, const std::string &label, const std::string &size, bool &value, const std::string &detail,
                      bool enabled = true)
        {
            const float h = px(theme::tap(34));
            const float switchW = px(44);
            const float sizeW = size.empty() ? 0 : measure(kFontBody, px(theme::smallText()), size) + px(12);
            ui::label(kFontBody, px(theme::bodyText()), {r.x, y, r.w - switchW - sizeW - px(14), h}, enabled ? theme::kText : theme::kFaint, label);
            if (!size.empty())
                ui::label(kFontBody, px(theme::smallText()), {r.right() - switchW - sizeW - px(8), y, sizeW, h}, theme::kFaint, size, ui::Align::Right);
            ui::toggle(id, {r.right() - switchW, y, switchW, h}, value, enabled);
            y += h + px(2);
            if (!detail.empty())
                y += ui::paragraph(kFontBody, px(theme::smallText()), {r.x, y, r.w - switchW - px(10), 0}, theme::kFaint, detail) + px(8);
            else
                y += px(6);
        }

        std::string countText(int n, const char *one, const char *many)
        {
            return n == 1 ? tr(one) : trf(many, {std::to_string(n)});
        }

        void startMaking(App &app)
        {
            State &s = g_st;
            s.error.clear();
            s.made = false;
            s.separate.clear();
            if (const rp::File *rec = s.plan.chosenRecording(); rec && s.plan.recordingSeparate)
                s.separate.push_back(launcher::pathText(rec->path));
            if (useNative())
            {
                s.job.start(s.plan, s.folders);
                return;
            }
            const std::filesystem::path notes = rp::writeNotes(s.plan, s.folders);
            s.waitingForTool = true;
            app.startReport(s.plan.saves, rp::pythonArgs(s.plan, notes, {}));
            if (!app.busy())
            {
                s.waitingForTool = false;
                s.error = tr("Couldn't start the report.");
            }
        }

        // what the made report says it holds: (name, bytes)
        std::vector<std::pair<std::string, uint64_t>> madeEntries(const launcher::Json &j)
        {
            std::vector<std::pair<std::string, uint64_t>> out;
            const launcher::Json &entries = j["entries"];
            for (size_t i = 0; i < entries.size(); ++i)
                out.emplace_back(entries[i][size_t(0)].str(), uint64_t(entries[i][size_t(1)].num()));
            if (out.empty())
                for (size_t i = 0; i < j["contents"].size(); ++i)
                    out.emplace_back(j["contents"][i].str(), 0);
            return out;
        }

        void pollMaking(App &app)
        {
            State &s = g_st;
            if (s.job.finished())
            {
                const rp::Result r = s.job.take();
                if (r.ok)
                {
                    bool ok = false;
                    s.json = launcher::Json::parse(rp::resultJson(r), &ok);
                    s.made = ok;
                    app.reportResult = s.json;
                    app.reportPath = launcher::pathText(r.path);
                    for (const std::filesystem::path &p : r.separate)
                        s.separate.push_back(launcher::pathText(p));
                    app.say(trf("Report made: {0}", {app.reportPath}));
                }
                else
                    s.error = r.error.empty() ? tr("Couldn't make the report.") : trf("Couldn't make the report: {0}", {r.error});
            }
            if (s.waitingForTool)
            {
                if (app.reportReady)
                {
                    app.reportReady = false; // this page shows it: no dialog on top
                    s.json = app.reportResult;
                    s.made = true;
                    s.waitingForTool = false;
                }
                else if (!app.busy() && app.task && app.task->kind == "report" && app.task->finished && !app.task->ok())
                {
                    s.waitingForTool = false;
                    s.error = app.task->errorMessage.empty() ? tr("Couldn't make the report. See the task log.")
                                                             : app.task->errorMessage;
                }
                else if (!app.busy() && !app.reportReady && !app.task)
                    s.waitingForTool = false; // the task went away without an answer
            }
        }

        // the demo's made report (screenshots: --screen sheet:report-made): a report as report.py prints it
        void demoMade()
        {
            bool ok = false;
            g_st.json = launcher::Json::parse(
                "{\"path\": \"~/Library/Application Support/GTASARecompiled/reports/report-20261124-141203.zip\", \"size\": 1843200, \"files\": 12, "
                "\"entries\": [[\"MANIFEST.txt\", 2410], [\"logs/game-20261124-135002.log\", 412000], [\"logs/game-20261124-131544.log\", 88000], "
                "[\"report/crash.txt\", 6200], [\"report/state.txt\", 5100], [\"sa.ini\", 1900], [\"device.json\", 38000], "
                "[\"logs/launcher/task-build-20261124-120000.log\", 52000], [\"mods-files.txt\", 900], [\"notes.txt\", 140], "
                "[\"screenshots/sa_20261124-134901.png\", 1480000], [\"system.json\", 600]], "
                "\"in_it\": [], \"not_in_it\": [], \"with_saves\": false, \"summary\": \"GTA SA Recompiled 0.1.0 (4c0f1a2b3c) | macOS 15.4 | CPU Apple M3 | GPU Apple M3 | last run: ended normally | report: no crash or capture\", \"notes\": []}",
                &ok);
            g_st.made = ok;
        }

        void madeCard(App &app, Rect r, float &y)
        {
            State &s = g_st;
            const launcher::Json &j = s.json;
            const std::string path = j["path"].str();
            const auto entries = madeEntries(j);
            const float cardH0 = y;
            const float pad = px(16);
            // measured first: the card's height follows its text
            const Rect inner{r.x + pad, y + pad, r.w - 2 * pad, 0};
            float h = pad;
            h += px(26);
            h += ui::paragraphHeight(kFontBody, px(theme::bodyText()), inner.w, path) + px(6);
            h += px(22) + px(10);
            const size_t shown = std::min<size_t>(entries.size(), 12);
            h += float(shown) * px(22) + (entries.size() > shown ? px(22) : 0.0f) + px(10);
            const float cardH = h + pad;
            ui::card({r.x, cardH0, r.w, cardH}, theme::kDoneFill, theme::kTeal);
            float yy = y + pad;
            drawIcon(kFontIcons, px(16), inner.x + px(8) + px(12), yy + px(11), theme::kTeal, theme::icon::kCheck);
            ui::label(kFontSemibold, px(17), {inner.x + px(38), yy, inner.w - px(38), px(26)}, theme::kText, tr("Your report is ready"));
            yy += px(30);
            yy += ui::paragraph(kFontBody, px(theme::bodyText()), {inner.x, yy, inner.w, 0}, theme::kDim, path) + px(6);
            const std::string line = trf("{0} · {1} files", {rp::sizeText(uint64_t(j["size"].num())), std::to_string(int(j["files"].num()))});
            ui::label(kFontBody, px(theme::smallText()), {inner.x, yy, inner.w, px(22)}, theme::kFaint, line);
            yy += px(32);
            for (size_t i = 0; i < shown; ++i)
            {
                ui::label(kFontBody, px(theme::smallText()), {inner.x + px(8), yy, inner.w - px(100), px(22)}, theme::kDim, entries[i].first);
                if (entries[i].second)
                    ui::label(kFontBody, px(theme::smallText()), {inner.right() - px(90), yy, px(90), px(22)}, theme::kFaint, rp::sizeText(entries[i].second), ui::Align::Right);
                yy += px(22);
            }
            if (entries.size() > shown)
                ui::label(kFontBody, px(theme::smallText()), {inner.x + px(8), yy, inner.w, px(22)}, theme::kFaint,
                          trf("and {0} more (MANIFEST.txt lists them all)", {std::to_string(entries.size() - shown)}));
            y += cardH + px(16);
            (void)app;
        }
    }

    // the page's content; `r` is the sheet's column (sheets.cpp)
    float drawReportBody(App &app, Rect r)
    {
        State &s = g_st;
        float y = r.y;
        const ui::Id scroll = ui::id("#sheet-scroll", int(Sheet::Report));
        if (!s.asked)
        {
            s.asked = true;
            s.folders = rp::foldersOf(app);
            s.plan = rp::scan(s.folders);
            s.scannedAt = ui::state.wall;
            if (s.demo == "made")
                demoMade();
            if (s.demo == "notes")
            {
                s.plan.notes = "After the second mission the car had no wheels, then the game closed.";
                s.notesFocus = true;
            }
            if (s.demo == "ticked" && !s.plan.screenshots.empty())
            {
                s.plan.screenshots[0].on = true;
                if (s.plan.screenshots.size() > 2)
                    s.plan.screenshots[2].on = true;
                if (!s.plan.recordings.empty())
                    s.plan.recording = int(s.plan.recordings.size()) - 1;
            }
        }
        else if (!s.job.running() && !app.busy() && ui::state.wall - s.scannedAt > 4.0 && !s.notesFocus && s.demo.empty())
        {
            rp::rescan(s.plan, s.folders);
            s.scannedAt = ui::state.wall;
        }
        pollMaking(app);
        readThumbs();
        rp::Plan &plan = s.plan;
        const bool making = s.job.running() || s.waitingForTool || (app.busy() && app.task->kind == "report");

        // ---- what this is ------------------------------------------------------------------------------------------------
        {
            const std::string promise = tr("Your name, folders and device ids are removed from the text. Check screenshots yourself. Your disc and mod files are never included.");
            const std::string head = tr("Nothing leaves this device unless you send it");
            const float headH = ui::paragraphHeight(kFontSemibold, px(theme::smallText()), r.w - px(36), head);
            const float h = headH + ui::paragraphHeight(kFontBody, px(theme::smallText()), r.w - px(36), promise) + px(28);
            ui::card({r.x, y, r.w, h}, 0, theme::kTeal);
            ui::paragraph(kFontSemibold, px(theme::smallText()), {r.x + px(18), y + px(10), r.w - px(36), 0}, theme::kText, head);
            ui::paragraph(kFontBody, px(theme::smallText()), {r.x + px(18), y + px(14) + headH, r.w - px(36), 0}, theme::kDim, promise);
            y += h + px(18);
        }

        // ---- what happened -----------------------------------------------------------------------------------------------
        eyebrowRow(r, y, tr("WHAT HAPPENED?"));
        y += notesBox({r.x, y, r.w, 0}, plan.notes, s.notesFocus, scroll, s.revealFrames) + px(6);
        divider(r, y);

        // ---- the checklist -----------------------------------------------------------------------------------------------
        eyebrowRow(r, y, tr("WHAT TO INCLUDE"));
        checkRow(r, y, "#rp-logs", tr("Game logs"), plan.nGameLogs ? rp::sizeText(plan.bGameLogs) : "", plan.gameLogs,
                 plan.nGameLogs ? countText(plan.nGameLogs, TR_NOOP("The newest game run"),
                                                    TR_NOOP("The newest {0} game runs"))
                                : tr("No game run is saved on this device yet."), plan.nGameLogs > 0);
        checkRow(r, y, "#rp-tasks", tr("Task logs"), plan.nTaskLogs ? rp::sizeText(plan.bTaskLogs) : "", plan.taskLogs,
                 plan.nTaskLogs ? countText(plan.nTaskLogs, TR_NOOP("The newest launcher task"),
                                                    TR_NOOP("The newest {0} launcher tasks"))
                                : tr("Nothing has run in the launcher yet."), plan.nTaskLogs > 0);
        checkRow(r, y, "#rp-crash", tr("Crash or freeze report"), plan.crashName.empty() ? "" : rp::sizeText(plan.bCrash), plan.crashes,
                 plan.crashName.empty() ? tr("No crash, freeze or bug capture is saved.") : trf("The newest: {0}", {plan.crashName}), !plan.crashName.empty());
        checkRow(r, y, "#rp-device", tr("Device and system"), rp::sizeText(plan.bDevice), plan.device,
                 tr("Computer model, system and graphics card. No serial numbers."));
        checkRow(r, y, "#rp-settings", tr("Settings"), rp::sizeText(plan.bSettings), plan.settings,
                 trf("{0} and launcher.ini, without the disc's path.", {core::kGame.settingsFile}));
        if (launcher::caps().hasModsPage)
            checkRow(r, y, "#rp-mods", tr("Mods list"), plan.bMods ? rp::sizeText(plan.bMods) : "", plan.mods,
                 tr("The names of your mods only, never their files."));
        checkRow(r, y, "#rp-saves", tr("My saves (memory card)"), plan.bSaves ? rp::sizeText(plan.bSaves) : "", plan.saves,
                 tr("Only for save problems. It holds your progress."), plan.bSaves > 0);
        divider(r, y);

        // ---- screenshots ------------------------------------------------------------------------------------------------
        eyebrowRow(r, y, tr("SCREENSHOTS"));
        if (plan.screenshots.empty())
            para(r, y, trf("No screenshots yet. In the game, {0} takes one.", {app.toolKeyOrTrainer(int(core::toolkeys::Tool::Screenshot))}), theme::kFaint);
        else
        {
            para(r, y, tr("Tap the ones that show the problem."), theme::kDim);
            const int cols = phoneLike() ? 3 : (r.w > px(640) ? 6 : 3);
            const float gap = px(10);
            const float cw = (r.w - gap * float(cols - 1)) / float(cols), chh = cw * 9.0f / 16.0f;
            for (size_t i = 0; i < plan.screenshots.size(); ++i)
            {
                const int col = int(i) % cols, row = int(i) / cols;
                const Rect cell{r.x + float(col) * (cw + gap), y + float(row) * (chh + gap), cw, chh};
                const ui::Interaction in = ui::interact(ui::id("#shotcell", int(i)), cell, false);
                drawThumb(cell, plan.screenshots[i], plan.screenshots[i].on, int(i));
                if (in.clicked)
                    plan.screenshots[i].on = !plan.screenshots[i].on;
            }
            const int rows = (int(plan.screenshots.size()) + cols - 1) / cols;
            y += float(rows) * (chh + gap) + px(2);
            const int n = plan.selectedShots();
            para(r, y, n ? trf("{0} chosen ({1})", {std::to_string(n), rp::sizeText(plan.shotBytes())}) : tr("None chosen."), theme::kFaint);
        }
        divider(r, y);

        // ---- recordings ------------------------------------------------------------------------------------------------
        eyebrowRow(r, y, tr("RECORDINGS"));
        if (plan.recordings.empty())
            para(r, y, trf("No recordings yet. In the game, {0} records the screen and the sound.", {app.toolKeyOrTrainer(int(core::toolkeys::Tool::Record))}), theme::kFaint);
        else
        {
            para(r, y, tr("Add one only if the problem is easier to see than describe."), theme::kDim);
            const float rowH = px(theme::tap(52));
            if (ui::choiceRow("#rec-none", {r.x - px(6), y, r.w + px(12), px(theme::tap(40))}, tr("No recording"), "", plan.recording < 0))
                plan.recording = -1;
            y += px(theme::tap(40)) + px(2);
            for (size_t i = 0; i < plan.recordings.size(); ++i)
            {
                const rp::File &f = plan.recordings[i];
                if (ui::choiceRow("#rec" + std::to_string(i), {r.x - px(6), y, r.w + px(12), rowH}, f.name,
                                  rp::sizeText(f.bytes) + "  ·  " + rp::whenText(f.when), plan.recording == int(i)))
                    plan.recording = int(i);
                y += rowH + px(2);
            }
            if (const rp::File *rec = plan.chosenRecording())
            {
                const bool big = rec->bytes > rp::kBigRecording;
                if (big)
                    para(r, y, trf("This is large ({0}). Share the recording on its own.", {rp::sizeText(rec->bytes)}), theme::kAmber);
                if (rec->bytes > rp::kInZipRecording)
                    plan.recordingSeparate = true;
                bool inReport = !plan.recordingSeparate;
                const float h = px(theme::tap(40));
                if (ui::choiceRow("#rec-in", {r.x - px(6), y, r.w + px(12), h}, tr("Put it in the report"), "", inReport, rec->bytes <= rp::kInZipRecording))
                    plan.recordingSeparate = false;
                y += h + px(2);
                if (ui::choiceRow("#rec-apart", {r.x - px(6), y, r.w + px(12), h}, tr("Share it by itself, next to the report"), "", plan.recordingSeparate))
                    plan.recordingSeparate = true;
                y += h + px(6);
            }
        }
        divider(r, y);

        // ---- make it ------------------------------------------------------------------------------------------------------
        eyebrowRow(r, y, tr("THE REPORT"));
        para(r, y, trf("It will be about {0}.", {rp::sizeText(plan.estimate())}), theme::kDim);
        {
            Flow flow(r, y);
            const std::string label = making ? tr("Making the report...") : s.made ? tr("Make it again") : tr("Make the report");
            if (flow.button(label, ButtonStyle::Primary, theme::icon::kBug, !making))
                startMaking(app);
            flow.end();
        }
        if (making)
        {
            busyLine(r, y - px(3), tr("Collecting and scrubbing the files..."));
            y += px(30);
        }
        if (!s.error.empty())
            para(r, y, s.error, theme::kRed);
        if (s.made)
            madeCard(app, r, y);

        // ---- hand it on --------------------------------------------------------------------------------------------------
        eyebrowRow(r, y, tr("SEND IT"));
        {
            const std::string zip = s.made ? s.json["path"].str() : std::string();
            Flow flow(r, y);
            const std::string &shareLabel = launcher::share::isSheet() ? tr("Share") : tr("Show in folder");
            if (flow.button(shareLabel + "##rp-share", ButtonStyle::Primary, launcher::share::isSheet() ? theme::icon::kOpen : theme::icon::kFolder, s.made && !zip.empty()))
            {
                std::vector<std::string> paths = {zip};
                for (const std::string &p : s.separate)
                    paths.push_back(p);
                const launcher::share::Result res = launcher::share::shareFiles(paths, paths.size() > 1 ? "*/*" : "application/zip", trf("{0}: problem report", {core::kGame.name}));
                toast(res.message, res.how == launcher::share::Result::None ? theme::kAmber : 0);
            }
            if (!launcher::share::isSheet() && flow.button(tr("Copy the path") + "##rp", ButtonStyle::Secondary, theme::icon::kLink, s.made && !zip.empty()))
                toast(launcher::copyText(zip) ? tr("The path is copied.") : tr("Couldn't reach the clipboard."), 0);
            if (flow.button(tr("Open the issue page") + "##rp", ButtonStyle::Secondary, theme::icon::kOpen, !rp::issueUrl(app).empty()))
            {
                const std::string url = rp::issueUrl(app);
                if (rp::urlAllowed(url))
                    launcher::openUrl(url);
                else
                    toast(tr("The launcher can't open that page."), theme::kAmber);
            }
            if (flow.button(tr("Copy a short summary") + "##rp", ButtonStyle::Secondary, theme::icon::kDocument))
                toast(launcher::copyText(rp::summary(s.folders)) ? tr("Copied: version, system, GPU and the last error. No names.") : tr("Couldn't reach the clipboard."), 0);
            flow.end();
        }
        if (!s.separate.empty())
            para(r, y, tr("The recording is a separate file."), theme::kFaint);
        if (!rp::issueUrl(app).empty())
            para(r, y, tr("Describe the problem and drag the zip into the issue. You need a GitHub account."), theme::kFaint);
        return y;
    }

    // the Report page was opened for a failed task (its log is the newest task log: it goes in by default)
    void reportOpenFor(App &app, const std::string &taskKind)
    {
        (void)taskKind;
        g_st.asked = false; // read the folders again (the failure just wrote its log)
        g_st.scannedAt = -100;
        g_st.made = false;
        g_st.error.clear();
        g_st.demo.clear();
        (void)app;
        openSheet(Sheet::Report);
    }

    void reportDemo(const std::string &which)
    {
        g_st.asked = false;
        g_st.demo = which;
    }

    // a reason to look at the report page from Home on a computer: the last run ended badly, or the last task failed
    bool reportAttention(const App &app)
    {
        if (!app.abnormalReason.empty())
            return true;
        return app.task && app.task->finished && !app.task->ok() && !app.task->cancelled;
    }
}
