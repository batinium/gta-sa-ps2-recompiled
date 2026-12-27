// On top of everything: dialogs (they scale up and fade in over a dim, and block the rest of the window) and toasts
// (short messages that rise at the bottom and leave on their own).
#include "shell.h"
#include "model/phone_hooks.h"

#include "model/documents.h"

#include "core/i18n.h"
#include "model/disc_check.h" // sizeLabel
#include "model/fixes.h"
#include "model/os.h"
#include "model/system.h"
#include "platform/platform.h"

#include <algorithm>
#include <cmath>

namespace fs = std::filesystem;

namespace screens
{
    using namespace render;
    using core::alphaOf;
    using core::mix;
    using core::withAlpha;
    using core::rgb;
    using ui::ButtonStyle;

    namespace
    {
        struct DialogButton
        {
            std::string label;
            ButtonStyle style;
            int result;
            bool onEnter = false;
        };

        // a dialog's frame and buttons; returns the result of the button pressed, or -1
        int dialogBox(Rect window, float t, std::string_view title, const std::vector<std::pair<std::string, Color>> &paragraphs,
                      const std::vector<DialogButton> &buttons)
        {
            const bool stacked = theme::touchFirst; // a phone: the buttons one above the other, each as wide as the box
            const float width = std::min(px(480), window.w - px(48));
            const float textW = width - px(64);
            float h = px(32) + px(32);
            for (const auto &p : paragraphs)
                h += ui::paragraphHeight(kFontBody, px(15), textW, p.first) + px(10);
            h += px(28) + px(40) + px(28);
            // a narrow window wraps a long title (a phone) instead of running it off the edge
            const float titleH = stacked ? ui::paragraphHeight(kFontSemibold, px(21), textW, title, 1.2f) : 0.0f;
            if (stacked)
                h += float(buttons.size() > 0 ? buttons.size() - 1 : 0) * px(theme::minTap() + 10) + px(theme::minTap() - 40) +
                     std::max(0.0f, titleH - px(26));
            const float e = core::easeOutCubic(t);
            h = std::min(h, window.h - px(16)); // never taller than the window
            const Rect box = core::centred(window, width, h).offset(0, (1 - e) * px(12)).scaled(0.96f + 0.04f * core::easeOutBack(t));
            render::pushOpacity(core::clamp01(t * 1.4f));
            dialogPanel(box);
            float y = box.y + px(30);
            if (stacked)
            {
                ui::paragraph(kFontSemibold, px(21), {box.x + px(32), y, textW, 0}, theme::kText, title, 1.2f);
                y += std::max(px(42), titleH + px(16));
            }
            else
            {
                drawText(kFontSemibold, px(21), box.x + px(32), y + metrics(kFontSemibold, px(21)).ascent, theme::kText,
                         render::ellipsize(kFontSemibold, px(21), title, textW));
                y += px(42);
            }
            for (const auto &p : paragraphs)
                y += ui::paragraph(kFontBody, px(15), {box.x + px(32), y, textW, 0}, p.second ? p.second : theme::kDim, p.first) + px(10);
            Rect row{box.x + px(32), box.bottom() - px(28) - px(40), textW, px(40)};
            int result = -1;
            if (stacked)
            {
                // the dialog's own action on top, the way out last, nearest the thumb
                const float bh = px(theme::minTap());
                float by = box.bottom() - px(28) - bh - float(buttons.size() - 1) * (bh + px(10));
                for (const DialogButton &b : buttons)
                {
                    if (ui::button(b.label + "##dialog", {row.x, by, row.w, bh}, b.style))
                        result = b.result;
                    by += bh + px(10);
                }
            }
            else
                for (const DialogButton &b : buttons)
                {
                    const float w = std::min(ui::buttonWidth(b.label), std::max(row.w, px(60)));
                    if (ui::button(b.label + "##dialog", core::cutRight(row, w), b.style))
                        result = b.result;
                    core::cutRight(row, px(10));
                }
            // Enter: the first button (the one on the right, the dialog's own action), or the one that says so
            if (result < 0 && !buttons.empty() && platform::input.key(platform::kKeyEnter) && !ui::state.focusVisible && t > 0.5f)
            {
                const auto own = std::find_if(buttons.begin(), buttons.end(), [](const DialogButton &b) { return b.onEnter; });
                result = own == buttons.end() ? buttons.front().result : own->result;
            }
            render::popOpacity();
            return result;
        }

        // The same on a phone: the text scrolls in the middle, four full-width buttons under it (the box never outgrows the window)
        void reportDialogTouch(App &app, Rect window, float t, const fs::path &zip, const std::vector<std::pair<std::string, Color>> &paras)
        {
            const float width = std::min(px(480), window.w - px(32));
            const float textW = width - px(48);
            const float bh = px(theme::minTap()), gap = px(8);
            const float e = core::easeOutCubic(t);
            const Rect box = core::centred(window, width, window.h - px(32)).offset(0, (1 - e) * px(12));
            // a short window (a phone on its side): the four buttons go two by two so the text keeps some room
            const bool grid = box.h - px(64) - (4 * bh + 3 * gap) - px(40) < px(120);
            const float buttonsH = grid ? 2 * bh + gap : 4 * bh + 3 * gap;
            render::pushOpacity(core::clamp01(t * 1.4f));
            dialogPanel(box);
            const float x = box.x + px(24);
            ui::paragraph(kFontSemibold, px(21), {x, box.y + px(22), textW, 0}, theme::kText, tr("Your report is ready"), 1.2f);
            const Rect view{box.x, box.y + px(64), box.w, std::max(px(40), box.h - px(64) - buttonsH - px(40))};
            const ui::Id scroll = ui::id("#report-text");
            ui::beginScroll(scroll, view);
            float y = view.y + px(4);
            for (const auto &p : paras)
                y += ui::paragraph(kFontBody, px(14), {x, y, textW, 0}, p.second ? p.second : theme::kDim, p.first) + px(8);
            ui::endScroll(scroll, y);
            float by = box.bottom() - px(20) - buttonsH;
            const std::string &reveal = tr(launcher::os::kMac ? "Show in Finder" : launcher::os::kWindows ? "Show in Explorer" : "Show the file");
            const float cellW = grid ? (textW - gap) * 0.5f : textW;
            auto next = [&](float &cx) {
                // the next button's rect: below the last one, or (a grid) beside it on the first of each pair
                const Rect at{cx, by, cellW, bh};
                if (grid && cx == x)
                    cx = x + cellW + gap;
                else
                {
                    cx = x;
                    by += bh + gap;
                }
                return at;
            };
            float cx = x;
            if (ui::button(reveal + "##report", next(cx), ButtonStyle::Primary, theme::icon::kFolder))
                launcher::revealFile(zip);
            if (ui::button(tr("Copy summary") + "##report", next(cx), ButtonStyle::Secondary, theme::icon::kDocument))
                app.say(launcher::copyText(app.reportResult["summary"].str()) ? tr("Summary copied: version, system, last run. No names.")
                                                                                 : tr("Couldn't copy: no clipboard."));
            if (ui::button(tr("Export to Desktop") + "##report", next(cx), ButtonStyle::Ghost, theme::icon::kSave))
            {
                std::string error;
                const fs::path copy = app.exportReport(launcher::knownFolder(launcher::Folder::Desktop), error);
                app.say(copy.empty() ? trf("Couldn't export: {0}", {error}) : trf("Exported to {0}", {launcher::pathText(copy)}));
            }
            const bool close = ui::button(tr("Close") + "##report", next(cx), ButtonStyle::Ghost);
            render::popOpacity();
            if (close)
                shell.dialog = Dialog::None;
        }

        // The report is made: where it is, what is in it and what is not, and ways to hand it on - nothing is uploaded
        void reportDialog(App &app, Rect window, float t)
        {
            const launcher::Json &r = app.reportResult;
            const fs::path zip = launcher::pathFrom(r["path"].str());
            const float width = std::min(px(640), window.w - px(48));
            const float textW = width - px(64);
            std::string inIt, notInIt;
            for (size_t i = 0; i < r["in_it"].size(); ++i)
                inIt += "\xE2\x80\xA2  " + r["in_it"][i].str() + "\n";
            for (size_t i = 0; i < r["not_in_it"].size(); ++i)
                if (!(r["with_saves"].boolean() && r["not_in_it"][i].str().find("memory card") != std::string::npos))
                    notInIt += "\xE2\x80\xA2  " + r["not_in_it"][i].str() + "\n";
            char mb[32];
            std::snprintf(mb, sizeof(mb), "%.1f", r["size"].num() / 1048576.0);
            std::string sizeText = trf("{0} MB", {mb}) + ", " + trn("{0} file", "{0} files", long(r["files"].num()));
            if (r["with_saves"].boolean())
                sizeText += ", " + tr("with your memory card");
            const std::vector<std::pair<std::string, Color>> paras = {
                {launcher::pathText(zip), theme::kText},
                {trf("{0}. Attach the zip to your bug report.", {sizeText}), 0},
                {tr("In it:") + "\n" + inIt.substr(0, inIt.empty() ? 0 : inIt.size() - 1), 0},
                {tr("Not in it:") + "\n" + notInIt.substr(0, notInIt.empty() ? 0 : notInIt.size() - 1), theme::kFaint}};
            if (theme::touchFirst)
            {
                reportDialogTouch(app, window, t, zip, paras);
                return;
            }
            float h = px(32) + px(42);
            for (const auto &p : paras)
                h += ui::paragraphHeight(kFontBody, px(14), textW, p.first) + px(8);
            h += px(24) + px(40) + px(10) + px(40) + px(28);
            const float e = core::easeOutCubic(t);
            const Rect box = core::centred(window, width, std::min(h, window.h - px(24))).offset(0, (1 - e) * px(12));
            render::pushOpacity(core::clamp01(t * 1.4f));
            dialogPanel(box);
            float y = box.y + px(30);
            drawText(kFontSemibold, px(21), box.x + px(32), y + metrics(kFontSemibold, px(21)).ascent, theme::kText, tr("Your report is ready"));
            y += px(42);
            // the text scrolls when the window is too short for it; the buttons stay below
            const Rect body{box.x, y, box.w, std::max(px(40), box.bottom() - px(28) - px(90) - px(10) - y)};
            const ui::Id bodyScroll = ui::id("#report-text");
            ui::beginScroll(bodyScroll, body);
            float by = body.y;
            for (const auto &p : paras)
                by += ui::paragraph(kFontBody, px(14), {box.x + px(32), by, textW, 0}, p.second ? p.second : theme::kDim, p.first) + px(8);
            ui::endScroll(bodyScroll, by);
            const std::string &reveal = tr(launcher::os::kMac ? "Show in Finder" : launcher::os::kWindows ? "Show in Explorer" : "Show the file");
            Rect row1{box.x + px(32), box.bottom() - px(28) - px(90), textW, px(40)};
            Rect row2{box.x + px(32), box.bottom() - px(28) - px(40), textW, px(40)};
            auto left = [](Rect &row, const std::string &label, char32_t icon, ButtonStyle style) {
                const float w = std::min(ui::buttonWidth(label, icon), std::max(row.w, px(60)));
                const bool clicked = ui::button(label + "##report", core::cutLeft(row, w), style, icon);
                core::cutLeft(row, px(8));
                return clicked;
            };
            if (left(row1, reveal, theme::icon::kFolder, ButtonStyle::Primary))
                launcher::revealFile(zip);
            if (left(row1, tr("Copy path"), theme::icon::kDocument, ButtonStyle::Secondary))
                app.say(launcher::copyText(launcher::pathText(zip)) ? tr("Path copied") : tr("Couldn't copy: no clipboard."));
            if (left(row1, tr("Copy summary"), theme::icon::kDocument, ButtonStyle::Secondary))
                app.say(launcher::copyText(r["summary"].str()) ? tr("Summary copied: version, system, last run. No names.")
                                                               : tr("Couldn't copy: no clipboard."));
            auto exportTo = [&app](const fs::path &folder) {
                std::string error;
                const fs::path copy = app.exportReport(folder, error);
                app.say(copy.empty() ? trf("Couldn't export: {0}", {error}) : trf("Exported to {0}", {launcher::pathText(copy)}));
                if (!copy.empty())
                    launcher::revealFile(copy);
            };
            if (left(row2, tr("Export to Desktop"), theme::icon::kSave, ButtonStyle::Ghost))
                exportTo(launcher::knownFolder(launcher::Folder::Desktop));
            if (left(row2, tr("Export to..."), theme::icon::kSave, ButtonStyle::Ghost))
                shell.pending = [exportTo] {
                    fs::path picked;
                    if (platform::openFolderDialog(picked, tr("Export the report to").c_str(), launcher::knownFolder(launcher::Folder::Documents)))
                        exportTo(picked);
                };
            const bool close = ui::button(tr("Close") + "##report", core::cutRight(row2, ui::buttonWidth(tr("Close")) + px(16)), ButtonStyle::Ghost) ||
                               (platform::input.key(platform::kKeyEnter) && !ui::state.focusVisible && t > 0.5f);
            render::popOpacity();
            if (close)
                shell.dialog = Dialog::None;
        }

        void buildDirDialog(App &app, Rect window, float t)
        {
            const launcher::Json &c = app.buildDirCheck;
            const bool ok = c["ok"].boolean();
            const bool current = c["current"].boolean();
            const fs::path target = launcher::pathFrom(c["path"].str());
            std::vector<std::pair<std::string, Color>> text = {{c["path"].str(), theme::kText}};
            if (!ok)
                text.push_back({trf("Because {0}.", {c["problem"].str()}), theme::kRed});
            else
            {
                text.push_back({std::string(c["default"].boolean() ? tr("This is the default, next to the source.") + " " : std::string()) +
                                    (c["reused"].boolean() ? tr("The build folder already there will be reused.") + " " : std::string()) +
                                    trf("{0} free on that drive.", {gigabytes(c["free_bytes"].num())}),
                                0});
                for (size_t i = 0; i < c["warnings"].size(); ++i)
                    text.push_back({c["warnings"][i].str(), theme::kAmber});
                if (!current)
                {
                    std::error_code ec;
                    const bool built = fs::is_regular_file(app.gameBuild() / app.gameExe(), ec);
                    text.push_back({tr("The game is built again there. Settings and disc come along.") +
                                        (built ? " " + trf("The current build stays in {0} until you delete it.", {launcher::pathText(app.build)}) : std::string()),
                                    0});
                }
            }
            std::vector<DialogButton> buttons;
            if (ok && !current)
                buttons.push_back({tr("Build here"), ButtonStyle::Primary, 1});
            buttons.push_back({tr("Choose another"), ButtonStyle::Secondary, 2});
            buttons.push_back({tr(ok && current ? "OK" : "Cancel"), ButtonStyle::Ghost, 0});
            const int r = dialogBox(window, t, tr(!ok ? "Can't build there" : current ? "Already building there" : "Build here?"), text, buttons);
            if (r == 1)
                app.startBuildDirSet(target);
            if (r == 2)
                chooseBuildDir(target.parent_path());
            if (r >= 0)
                shell.dialog = Dialog::None;
        }
    }

    // "Make the disc image smaller?": once, when the first setup is done and nothing else is going on. Being shown counts as asked.
    static void offerShrink(App &app)
    {
        // the copy is made: the .iso the app holds is asked about (never deleted without the yes)
        if (!app.shrunkIso.empty() && shell.dialog == Dialog::None && shell.dialogT <= 0.001f && !app.busy() && shell.mode != Mode::Task)
        {
            openDialog(Dialog::DeleteIso);
            return;
        }
        if (shell.shrinkWanted && !app.busy() && !app.gameRunning)
        {
            shell.shrinkWanted = false;
            app.startShrinkDisc();
            return;
        }
        if (!app.shrinkOfferWaits())
            return;
        const bool calm = shell.dialog == Dialog::None && shell.dialogT <= 0.001f && shell.sheet == Sheet::None && shell.mode != Mode::Task &&
                          !app.busy() && !app.updatePanelOpen && app.abnormalReason.empty() && !platform::window.minimized && canPlay(app);
        if (!calm)
            shell.shrinkChecked = false;
        else if (ui::state.time - shell.modeSince < 0.8)
            ui::keepAnimating(); // the page arrives first
        else if (!shell.shrinkChecked)
        {
            shell.shrinkChecked = true;
            if (app.shrinkOfferDue())
            {
                app.shrinkOfferShown();
                openDialog(Dialog::ShrinkDisc);
            }
        }
    }

    void drawDialogs(Rect window)
    {
        App &app = *shell.app;
        // the model's news that wants a dialog: once, when none is up
        if (shell.dialog == Dialog::None && app.reportReady)
        {
            app.reportReady = false;
            if (shell.sheet != Sheet::Report) // (the Report page shows its own report)
                openDialog(Dialog::Report);
        }
        else if (shell.dialog == Dialog::None && app.abnormalAsk && !app.busy())
        {
            app.abnormalAsk = false;
            openDialog(Dialog::Crashed);
        }
        else
            offerShrink(app);
        if (shell.dialog != Dialog::None)
            shell.dialogShown = shell.dialog;
        if (shell.dialog == Dialog::None && shell.dialogT <= 0.001f)
        {
            shell.dialogShown = Dialog::None;
            return;
        }
        // a quick, slightly springy entrance; a quicker exit
        ui::animate(shell.dialogT, shell.dialog != Dialog::None ? 1.0f : 0.0f, shell.dialog != Dialog::None ? 14.0f : 22.0f);
        const float t = shell.dialogT;
        const Layer previous = setLayer(Layer::Overlay);
        ui::beginLayer(kLayerDialog, shell.dialog != Dialog::None);
        rect(window, withAlpha(theme::kScrim, alphaOf(theme::kScrim) * t));
        if (ui::interact(ui::id("#dialogscrim"), window, false).clicked)
            shell.dialog = Dialog::None;
        const bool leaving = shell.dialog == Dialog::None;
        if (leaving)
            ui::pushDisabled(); // drawn, not touchable
        const bool copyLost = app.task && app.task->kind == "disc_shrink"; // this one starts again from the beginning
        switch (shell.dialogShown)
        {
        case Dialog::Restore:
        {
            const int r = dialogBox(window, t, tr("Restore this backup?"),
                                    {{trf("{0} will replace your memory card. Your current card is backed up first.", {shell.restoreName}), 0}},
                                    {{tr("Restore"), ButtonStyle::Primary, 1}, {tr("Cancel"), ButtonStyle::Ghost, 0}});
            if (r == 1)
            {
                app.startRestore(shell.restoreName);
                shell.backupsAsked = false;
                shell.sheet = Sheet::None;
            }
            if (r >= 0)
                shell.dialog = Dialog::None;
            break;
        }
        case Dialog::RestoreAll:
        {
            const int r = dialogBox(window, t, tr("Restore both games?"),
                                    {{trf("The saves in {0} take the place of the ones you have now. Those are backed up first.", {launcher::pathText(shell.restoreFile.filename())}), 0}},
                                    {{tr("Restore"), ButtonStyle::Primary, 1}, {tr("Cancel"), ButtonStyle::Ghost, 0}});
            if (r == 1)
                app.startSavesRestoreAll(shell.restoreFile);
            if (r >= 0)
                shell.dialog = Dialog::None;
            break;
        }
        case Dialog::RestoreGame:
        {
            const int r = dialogBox(window, t, tr("Restore the compiled game?"),
                                    {{trf("{0} takes the place of the game that is here now. Your saves and settings stay as they are.",
                                          {launcher::documents::isUri(shell.restoreFile) ? launcher::documents::displayName(shell.restoreFile) : launcher::pathText(shell.restoreFile.filename())}),
                                      0},
                                     {tr("It holds a program. Only restore a backup you made yourself."), theme::kAmber}},
                                    {{tr("Restore"), ButtonStyle::Ghost, 1}, {tr("Cancel"), ButtonStyle::Primary, 0, true}});
            if (r >= 0)
                shell.dialog = Dialog::None;
            if (r == 1)
                restoreGameNow(app);
            break;
        }
        case Dialog::DeleteSave:
        {
            const int r = dialogBox(window, t, tr("Delete this save?"), {{tr("This can't be undone."), 0}},
                                    {{tr("Delete"), ButtonStyle::Danger, 1}, {tr("Cancel"), ButtonStyle::Ghost, 0}});
            if (r == 1)
                app.deleteQuickSave(shell.deleteSave);
            if (r >= 0)
                shell.dialog = Dialog::None;
            break;
        }
        case Dialog::CleanBuild:
        {
            const int r = dialogBox(window, t, tr("Delete build files?"),
                                    {{trf("This only frees disk space ({0}). It does not make the game faster.",
                                          {gigabytes(double(std::max<long long>(app.buildFilesBytes, 0)))}),
                                      0},
                                     {tr("The game keeps working, but the next update has to build everything again. That can take 10 to 30 minutes or more. Only do this if you need the space."),
                                      theme::kAmber}},
                                    {{tr("Delete"), ButtonStyle::Danger, 1}, {tr("Cancel"), ButtonStyle::Ghost, 0}});
            if (r == 1)
                app.startCleanBuild();
            if (r >= 0)
                shell.dialog = Dialog::None;
            break;
        }
        case Dialog::Quit:
        {
            const std::string what = app.task ? app.task->title : std::string(tr("A task"));
            const int r = dialogBox(window, t, tr("Stop and close?"),
                                    {{copyLost ? tr("The unfinished copy is thrown away. Your .iso stays as it is.")
                                                : trf("{0} is still running. Closing stops it, and it can resume later.", {what}), 0}},
                                    {{tr("Stop and close"), ButtonStyle::Danger, 1}, {tr("Keep it running"), ButtonStyle::Ghost, 0}});
            if (r == 1)
            {
                app.cancelTask();
                shell.quitNow = true;
            }
            if (r >= 0)
                shell.dialog = Dialog::None;
            break;
        }
        case Dialog::CancelTask:
        {
            const std::string what = app.task ? app.task->title : std::string(tr("The task"));
            const std::string text = copyLost ? tr("The unfinished copy is thrown away. Your .iso stays as it is.")
                                              : trf("{0} will stop now. It can resume later.", {what});
            const int r = dialogBox(window, t, tr("Stop now?"), {{text, 0}},
                                    {{tr("Stop"), ButtonStyle::Danger, 1}, {tr("Keep going"), ButtonStyle::Ghost, 0}});
            if (r == 1)
                app.cancelTask();
            if (r >= 0)
                shell.dialog = Dialog::None;
            break;
        }
        case Dialog::BuildDir:
            buildDirDialog(app, window, t);
            break;
        case Dialog::Report:
            reportDialog(app, window, t);
            break;
        case Dialog::Crashed:
        {
            const int r = dialogBox(window, t, tr("The game stopped unexpectedly"),
                                    {{app.abnormalReason.empty() ? std::string(tr("It didn't end the usual way.")) : app.abnormalReason, theme::kText},
                                     {tr("It has logs and settings, no game files or saves. You send it yourself."), 0}},
                                    {{tr("Make a report"), ButtonStyle::Primary, 1}, {tr("Not now"), ButtonStyle::Ghost, 0}});
            if (r == 1)
            {
                if (launcher::caps().hasReportPanel)
                    reportOpenFor(app, "crash"); // the Report page: choose what goes in, then make it
                else
                    app.startReport(false);
            }
            if (r >= 0)
                shell.dialog = Dialog::None;
            break;
        }
        case Dialog::ShrinkDisc:
        {
            const int r = dialogBox(window, t, tr("Make the disc image smaller (CHD)?"),
                                    {{shrinkText(app), theme::kText},
                                     {tr("It takes a few minutes. You get the space once you delete the .iso yourself. You can also do this later in Settings > Your data."), 0}},
                                    {{tr("Make it smaller"), ButtonStyle::Primary, 1}, {tr("Skip"), ButtonStyle::Ghost, 0}});
            shell.shrinkWanted = shell.shrinkWanted || r == 1;
            if (r >= 0)
                shell.dialog = Dialog::None;
            break;
        }
        case Dialog::DeleteIso:
        {
            std::error_code ec;
            const uint64_t size = app.shrunkIso.empty() ? 0 : std::filesystem::file_size(app.shrunkIso, ec);
            const int r = dialogBox(window, t, tr("Delete the .iso?"),
                                    {{trf("The game uses the smaller copy now. Deleting {0} frees {1}. You can't undo it.",
                                          {launcher::pathText(app.shrunkIso.filename()), launcher::sizeLabel(ec ? 0 : size)}),
                                      theme::kText}},
                                    {{tr("Delete the .iso"), ButtonStyle::Danger, 1}, {tr("Keep it"), ButtonStyle::Ghost, 0}});
            if (r == 1)
                app.deleteShrunkIso();
            else if (r == 0)
                app.shrunkIso.clear();
            if (r >= 0)
                shell.dialog = Dialog::None;
            break;
        }
        case Dialog::MakeAgain:
        {
            auto [have, want] = app.missingFix();
            if (!want) // a screenshot
                have = 0, want = 1;
            const bool pack = launcher::caps().hasPackImport;
            const std::string why = launcher::fixes::lacking(have, want);
            const int r = dialogBox(window, t, pack ? tr("Make the game pack once more?") : tr("Build the game once more?"),
                                    {{pack ? trf("The game pack has to be made once more: {0}.", {why}) : trf("The game has to be built once more: {0}.", {why}), theme::kText},
                                     {pack ? tr("Until then you can play with the old one.") : tr("Only what changed is built. Until then you can play the old one."), 0}},
                                    {{pack ? tr("Make it now") : tr("Build now"), ButtonStyle::Primary, 1}, {tr("Play anyway"), ButtonStyle::Ghost, 0}});
            if (r >= 0)
                shell.dialog = Dialog::None;
            if (r == 1)
            {
                shell.chipWarned = false; // this start ends here: the next Play asks again
                makeAgain(app);
            }
            else if (r == 0)
            {
                app.settings.playedWithoutFix = want;
                app.saveSettings();
                play(app, shell.playNet ? &*shell.playNet : nullptr, shell.playSlot, shell.playAutomatic);
            }
            break;
        }
        case Dialog::ChipNotTested:
        {
            const auto &device = launcher::phone::deviceState();
            std::vector<DialogButton> actions{{tr("Cancel"), ButtonStyle::Primary, 0, true},
                                              {tr("Play anyway"), ButtonStyle::Secondary, 1}};
            if (device.untested && device.level != 3)
                actions.push_back({tr("Don't show this again"), ButtonStyle::Ghost, 2});
            const int r = dialogBox(window, t, tr("Before you start"), {{deviceWarningText(), theme::kText}}, actions);
            if (r >= 0)
                shell.dialog = Dialog::None;
            if (r == 2)
            {
                app.settings.chipWarning = false;
                app.saveSettings();
            }
            if (r > 0)
            {
                shell.chipWarned = true;
                play(app, shell.playNet ? &*shell.playNet : nullptr, shell.playSlot, shell.playAutomatic);
            }
            break;
        }
        default:
            break;
        }
        if (leaving)
            ui::popDisabled();
        ui::endLayer();
        setLayer(previous);
    }

    void drawToasts(Rect window)
    {
        constexpr double kLife = 6.0;
        const double now = ui::state.wall;
        shell.toasts.erase(std::remove_if(shell.toasts.begin(), shell.toasts.end(), [&](const Toast &t) { return now - t.since > kLife; }),
                           shell.toasts.end());
        if (shell.toasts.empty())
            return;
        const Layer previous = setLayer(Layer::Overlay);
        float y = (theme::touchFirst ? layout.content.bottom() : window.bottom()) - px(28);
        for (auto it = shell.toasts.rbegin(); it != shell.toasts.rend(); ++it)
        {
            const Toast &toast = *it;
            const float age = float(now - toast.since);
            const float in = ui::state.motion > 0 ? core::easeOutBack(age / 0.35f) : 1.0f;
            const float out = ui::state.motion > 0 ? core::clamp01(float(kLife - age) / 0.35f) : 1.0f;
            if (age < 0.35f || kLife - age < 0.35f)
                ui::keepAnimating();
            ui::wakeAt(toast.since + kLife - 0.35);
            const float size = px(theme::bodyText());
            const std::string text = ellipsize(kFontBody, size, toast.text, std::min(px(640), window.w - px(120)));
            const float w = measure(kFontBody, size, text) + px(62);
            const float h = px(42);
            const Rect box{window.cx() - w * 0.5f, y - h + (1 - in) * px(24) - (1 - out) * px(8), w, h};
            render::pushOpacity(core::clamp01(in) * out);
            shadow(box.offset(0, px(8)), theme::shade(0.9f), px(16), h * 0.5f);
            rectEx(box, theme::kSurfaceTop, theme::kSurfaceHi, h * 0.5f, theme::ink(0.09f), ui::hairline());
            circle(box.x + px(22), box.cy(), px(4), toast.color);
            drawText(kFontBody, size, box.x + px(38), box.cy() + px(5), theme::kText, text);
            render::popOpacity();
            y -= (h + px(10)) * out;
        }
        setLayer(previous);
    }
}
