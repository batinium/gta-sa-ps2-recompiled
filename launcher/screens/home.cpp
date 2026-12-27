// Title home with the next action, gallery and a single way back to the catalogue.
// On phones the bottom tabs leave room for disc and game pack setup cards.
#include "game_window.h"
#include "shell.h"
#include "library_wave.h"

#include "core/i18n.h"
#include "core/text.h"
#include "util/env.h"
#include "model/fixes.h"
#include "model/notes_images.h"
#include "model/game_part.h"
#include "model/netplay.h"
#include "model/phone_hooks.h"
#include "model/apk_update.h"
#include "model/readiness.h"
#include "model/system.h"
#include "platform/platform.h"
#include "screens/release_notes.h"

#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <future>

namespace screens
{
    using namespace render;
    using core::mix;
    using core::withAlpha;
    using core::rgb;
    using ui::ButtonStyle;

    namespace
    {
        // how many lines (1 or 2) a card's second line takes at this width
        int cardLines(std::string_view line, float width)
        {
            return measure(kFontBody, px(theme::smallText()), line) <= width ? 1 : 2;
        }

        // a playing indicator in place of the button and the time played. Still: the launcher draws once a second
        // while the game plays, never continuously (the game wants the GPU)
        void playing(App &app, Rect r)
        {
            rectEx(r, withAlpha(theme::kPink, 0.12f), withAlpha(theme::kPink, 0.08f), px(14), withAlpha(theme::kPink, 0.35f), ui::hairline());
            const float cx = r.x + px(28), cy = r.cy();
            shadow({cx - px(5), cy - px(5), px(10), px(10)}, withAlpha(theme::kPink, 0.6f), px(4), px(5));
            circle(cx, cy, px(5), theme::kPink);
            const double played = ui::state.wall - app.gameStart;
            ui::label(kFontSemibold, px(17), {r.x + px(48), r.y, r.w - px(56), r.h}, theme::kText, trf("Playing  \xC2\xB7  {0}", {duration(played)}));
        }
    }

    // Stop game: to the right of the playing indicator, or under it as wide where the column ends before it (a phone upright, a long
    // language): the room it takes there comes back. Asks the game to close as the window's close button does; a game
    // still there a few seconds later is ended (App::stopGame).
    float stopGameButton(App &app, Rect indicator, float right)
    {
        const bool stopping = app.gameStopping();
        const std::string label = stopping ? tr("Stopping...") : tr("Stop game");
        const float h = px(40);
        const float w = std::max(px(150), ui::buttonWidth(label, theme::icon::kStop) + px(8));
        const bool under = indicator.right() + px(12) + w > right + 1;
        const Rect at = under ? Rect{indicator.x, indicator.bottom() + px(10), indicator.w, px(theme::tap(48))}
                              : Rect{indicator.right() + px(12), indicator.cy() - h / 2, w, h};
        if (ui::button(label, at, ButtonStyle::Secondary, theme::icon::kStop, !stopping))
            app.stopGame();
        if (stopping)
            ui::wakeAt(ui::state.wall + 0.25);
        return under ? at.bottom() - indicator.bottom() : 0.0f;
    }

    namespace
    {
        // "Update v0.2.0 >": a small pill at the right end of the line above the name, so nothing on Home moves for it. It stays until
        // the player has updated (only Settings > Updates > Check for updates silences it) and, with no connection, says what the last
        // answer said. A press opens the panel that says what is new: a computer's (updatePanel) or the phone's (updateNote).
        void updatePill(App &app, float left, float right, float eyebrowY)
        {
            const update::Banner info = app.updateBannerInfo();
            if (!launcher::caps().hasUpdateCheck || !info.show)
                return;
            const bool canApply = app.updateAvailable();
            const bool remake = !info.release.fromMain && app.updatePackAdvice(info.release) == update::PackAdvice::Remake;
            const std::string label = info.release.manualMove ? "DiscTailor" : info.release.fromMain ? tr("Update") : tr("Update") + " " + info.release.tag;
            const float size = px(theme::smallText()), h = px(26);
            const float w = px(24) + measure(kFontSemibold, size, label) + px(26);
            const Rect box{std::max(left, right - w), eyebrowY + px(7) - h / 2, w, h};
            const float grow = std::max(0.0f, (px(theme::minTap()) - h) / 2) * (theme::touchFirst ? 1.0f : 0.0f); // a thumb's target
            const ui::Id id = ui::id("#update-pill");
            const ui::Interaction hit = ui::interact(id, box.inset(-grow), true, !app.busy());
            const Color accent = remake ? theme::kAmber : theme::kTeal;
            rectEx(box, withAlpha(theme::kSurface, hit.hovered ? 0.95f : 0.72f), withAlpha(theme::kSurface, hit.hovered ? 0.95f : 0.72f), h / 2,
                   withAlpha(accent, 0.45f), ui::hairline());
            circle(box.x + px(13), box.cy(), px(3.5f), accent);
            ui::label(kFontSemibold, size, {box.x + px(24), box.y, box.w - px(46), box.h}, theme::kText, label);
            drawIcon(kFontIcons, px(9), box.right() - px(13), box.cy(), theme::kDim, theme::icon::kChevronRight);
            if (!hit.clicked)
                return;
            if (canApply)
                app.openUpdatePanel();
            else
                app.updateNoteOpen = true;
        }

        // A phone downloads only after the player asks. The worker verifies the private staging file before enabling Install.
        struct PhoneApk
        {
            std::string url;
            std::future<int> work;
            int state = 0; // 0 idle, 1 downloading, 2 verified, 3 download failed, 4 checksum failed, 5 installer refused, 6 permission needed, 7 patch failed
        } phoneApk;

        void updateNote(App &app, Rect window)
        {
            if (!app.updateNoteOpen)
                return;
            const update::Banner info = app.updateBannerInfo();
            if (!info.show || app.busy())
            {
                app.updateNoteOpen = false;
                return;
            }
            const update::Release &rel = info.release;
            const launcher::phone::UpdateHooks *hooks = launcher::phone::updateHooks();
            const bool inApp = !rel.manualMove && hooks && hooks->downloadApk && hooks->installApk;
            const bool refresh = inApp && rel.assets.empty() && rel.rawNotes.empty(); // cached banner has no download details
            const launcher::apkupdate::Offer offer = inApp ? launcher::apkupdate::apkOffer(rel, core::kGame.phoneApk, update::repoSlug(), app.installedVersionText()) : launcher::apkupdate::Offer{};
            if (phoneApk.work.valid())
            {
                if (phoneApk.work.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                    phoneApk.state = phoneApk.work.get();
                else
                    ui::keepAnimating();
            }
            if (phoneApk.url != offer.url && phoneApk.state != 1)
                phoneApk = PhoneApk{};
            std::string pack;
            Color packColour = theme::kDim;
            switch (app.updatePackAdvice(rel))
            {
            case update::PackAdvice::Remake:
                pack = tr("Your game pack has to be made again after this update. That takes hours.");
                packColour = theme::kAmber;
                break;
            case update::PackAdvice::Keep: pack = tr("Your game pack still works with this update."); break;
            case update::PackAdvice::Unknown: break;
            }
            const Layer previous = setLayer(Layer::Overlay);
            ui::beginLayer(kLayerDialog, true);
            rect(window, theme::kScrim);
            if (ui::interact(ui::id("#updatenotescrim"), window, false).clicked || (platform::input.key(platform::kKeyEscape) && !ui::state.focusVisible))
                app.updateNoteOpen = false;
            const float pad = px(22), width = std::min(px(420), window.w - px(32)), w = width - 2 * pad;
            const float text = px(theme::bodyText()), bh = px(theme::tap(42));
            const float lineH = rel.headline.empty() ? 0.0f : ui::paragraphHeight(kFontBody, text, w, rel.headline) + px(12);
            const float packH = pack.empty() ? 0.0f : ui::paragraphHeight(kFontBody, text, w, pack) + px(12);
            std::string status;
            if (inApp && !offer.valid() && !refresh)
                status = tr("The release has no verified APK for this app.");
            else if (phoneApk.state == 1)
                status = tr("Downloading the update");
            else if (phoneApk.state == 2)
                status = tr("The download is checked against the release's checksum.");
            else if (phoneApk.state == 3)
                status = tr("The download failed");
            else if (phoneApk.state == 4)
                status = tr("The download doesn't match its checksum");
            else if (phoneApk.state == 5)
                status = tr("This APK cannot update the installed app. Your data was left unchanged.");
            else if (phoneApk.state == 6)
                status = tr("Allow this app to install updates in Android settings, then return and press Install again.");
            else if (phoneApk.state == 7)
                status = tr("The patch failed. You can still download the full APK.");
            const float statusH = status.empty() ? 0.0f : ui::paragraphHeight(kFontBody, text, w, status) + px(12);
            const bool ready = phoneApk.state == 2 || phoneApk.state == 5 || phoneApk.state == 6;
            // With a verified patch for the installed version the player chooses: the changes, or the whole APK. A failed patch
            // leaves only the full APK.
            const bool choose = inApp && !refresh && offer.hasPatch() && !ready;
            const bool both = choose && phoneApk.state != 7 && phoneApk.state != 1;
            const std::string fullL = trf("Full APK ({0})", {core::sizeText(double(offer.size))});
            const std::string getL = rel.manualMove ? tr("Open the release page") : refresh ? tr("Check now")
                                   : inApp ? (ready ? tr("Install") : choose ? (phoneApk.state == 7 ? fullL : trf("Download changes ({0})", {core::sizeText(double(offer.patchSize))})) : tr("Download it"))
                                   : tr("Get the update"), closeL = tr("Close");
            const float getW = ui::buttonWidth(getL, theme::icon::kOpen), closeW = ui::buttonWidth(closeL, 0);
            const bool stacked = both || getW + px(8) + closeW > w; // a longer language on a narrow phone: one above the other
            const int rows = both ? 3 : stacked ? 2 : 1;
            const float buttonsH = rows * bh + (rows - 1) * px(6);
            const Rect box = core::centred(window, width, pad + px(34) + lineH + packH + statusH + px(6) + buttonsH + pad);
            dialogPanel(box);
            float y = box.y + pad;
            ui::label(kFontSemibold, px(18), {box.x + pad, y, w, px(26)}, theme::kText, rel.manualMove ? "DiscTailor" : trf("Update available: {0}", {rel.tag}));
            y += px(34);
            if (lineH > 0)
                ui::paragraph(kFontBody, text, {box.x + pad, y, w, 0}, theme::kDim, rel.headline);
            y += lineH;
            if (packH > 0)
                ui::paragraph(kFontBody, text, {box.x + pad, y, w, 0}, packColour, pack);
            y += packH;
            if (statusH > 0)
                ui::paragraph(kFontBody, text, {box.x + pad, y, w, 0}, theme::kDim, status);
            const float by = box.bottom() - pad - buttonsH, right = box.right() - pad;
            const Rect getB = stacked ? Rect{box.x + pad, by, w, bh} : Rect{right - getW, by, getW, bh};
            const Rect fullB{box.x + pad, by + bh + px(6), w, bh};
            const Rect closeB = stacked ? Rect{box.x + pad, by + (rows - 1) * (bh + px(6)), w, bh} : Rect{right - getW - px(8) - closeW, by, closeW, bh};
            const auto startDownload = [&](bool changes) {
                const std::filesystem::path folder = app.gameBuild() / "share";
                const auto download = hooks->downloadApk;
                phoneApk.url = offer.url;
                phoneApk.state = 1;
                phoneApk.work = std::async(std::launch::async, [folder, download, offer, changes] {
                    const auto part = folder / "phone-update.apk.part", final = folder / "phone-update.apk";
                    const int failed = changes ? 7 : 3, mismatch = changes ? 7 : 4;
                    std::error_code ec;
                    std::filesystem::create_directories(folder, ec);
                    std::filesystem::remove(final, ec); // never leave an older verified file to be installed by mistake
                    if (ec || !download(offer, changes))
                        return failed;
                    std::string sha;
                    std::error_code size;
                    if (!update::sha256File(part, sha) || update::checkHash(offer.sha, sha) != update::HashCheck::Match ||
                        std::filesystem::file_size(part, size) != uintmax_t(offer.size) || size)
                    {
                        std::filesystem::remove(part, ec);
                        return mismatch;
                    }
                    std::filesystem::rename(part, final, ec);
                    if (ec)
                    {
                        std::filesystem::remove(part, ec);
                        return 3;
                    }
                    return 2;
                });
            };
            if (ui::button(getL + "##update-get", getB, ButtonStyle::Primary, theme::icon::kOpen,
                           !inApp || refresh || (offer.valid() && phoneApk.state != 1)))
            {
                if (refresh)
                {
                    app.startUpdateCheck(true);
                    app.updateNoteOpen = false;
                }
                else if (!inApp)
                {
                    app.openUpdatePage();
                    app.updateNoteOpen = false;
                }
                else if (ready)
                {
                    const int result = hooks->installApk();
                    phoneApk.state = result == 1 ? 2 : result == 2 ? 6 : 5;
                }
                else
                    startDownload(choose && phoneApk.state != 7);
            }
            if (both && ui::button(fullL + "##update-full", fullB, ButtonStyle::Secondary, theme::icon::kOpen, true))
                startDownload(false);
            if (ui::button(closeL + "##update-note-close", closeB, ButtonStyle::Ghost, 0, true))
                app.updateNoteOpen = false;
            ui::endLayer();
            setLayer(previous);
        }

        std::string updateBlockedText(update::Why why)
        {
            switch (why)
            {
            case update::Why::BundledApp: return tr("This app includes its source. Install the new release instead.");
            case update::Why::ReadOnly: return tr("This folder is read-only.");
            case update::Why::GitNoGit: return tr("This is a git checkout, but git isn't installed.");
            case update::Why::GitDirty:
                return tr("You have changes in this git folder. Commit them or update with git yourself.");
            case update::Why::GitForeign: return tr("Update this git folder yourself.");
            case update::Why::GitBranch: return tr("Latest main needs the main branch checked out.");
            case update::Why::None: break;
            }
            return std::string();
        }

        // What "Update" will do, and the button. A card over Home on the dialog layer; Esc, the scrim or Close shut it.
        void updatePanel(App &app, Rect window)
        {
            if (!app.updatePanelOpen)
                return;
            if (!app.updateAvailable() || app.busy())
            {
                app.closeUpdatePanel();
                return;
            }
            const update::Release &rel = app.updateResult.release;
            const Layer previous = setLayer(Layer::Overlay);
            ui::beginLayer(kLayerDialog, true);
            rect(window, theme::kScrim);
            if (ui::interact(ui::id("#updatescrim"), window, false).clicked || (platform::input.key(platform::kKeyEscape) && !ui::state.focusVisible))
                app.closeUpdatePanel();
            const float width = std::min(px(820), window.w - px(32)); // room for the notes' pictures
            const float height = std::min(window.h - px(32), px(780));
            const Rect box = core::centred(window, width, height);
            dialogPanel(box);
            const float x = box.x + px(28), w = box.w - px(56);
            float y = box.y + px(24);
            ui::label(kFontSemibold, px(21), {x, y, w, px(28)}, theme::kText, update::bannerTitle(rel));
            y += px(34);
            const std::string have = app.installedVersionText().empty() ? tr("unknown") : app.installedVersionText();
            y += ui::paragraph(kFontBody, px(14), {x, y, w, 0}, theme::kDim,
                               trf("You have {0}. Updating rebuilds the launcher. Your disc, saves, mods and settings stay.", {have})) + px(12);

            // the bottom: the findings and the buttons first, so the notes get what is left
            const bool factsReady = app.updateFactsReady;
            const bool blocked = factsReady && app.updateMethod.method == update::Method::Unsupported;
            const bool noTools = !app.updateToolchainOk();
            const App::UpdateHash hash = app.updateHashState();
            const bool unverified = hash == App::UpdateHash::Unlisted;
            std::string howText, hashText;
            Color howColor = theme::kDim, hashColor = theme::kDim;
            if (!factsReady)
                howText = tr("Checking this copy...");
            else if (blocked)
                howText = updateBlockedText(app.updateMethod.why), howColor = theme::kAmber;
            else if (app.updateMethod.method == update::Method::Git)
                howText = tr("This git folder is updated with git.");
            else
                howText = tr("You can go back to the previous version.");
            if (factsReady && !blocked && !noTools)
                howText += " " + tr("The launcher will close, rebuild and reopen automatically. This may take a few minutes.");
            if (hash == App::UpdateHash::Listed || hash == App::UpdateHash::InAsset)
                hashText = tr("The download is checked against the release's checksum.");
            else
                hashText = rel.fromMain ? tr("The newest commit has no checksum to check against.")
                                        : tr("This release lists no checksum, so the download can't be checked."),
                hashColor = theme::kAmber;
            const bool git = factsReady && app.updateMethod.method == update::Method::Git;
            const bool skipHash = git || blocked; // a git fast-forward checks nothing by hash; a blocked copy updates nothing
            const std::string toolText = noTools ? trf("This computer can't build yet: {0}", {app.updateToolchainMessage().empty() ? tr("the build tools are missing") : app.updateToolchainMessage()}) : std::string();
            const float findingsH = ui::paragraphHeight(kFontBody, px(13), w, howText) + px(8) +
                                    (skipHash ? 0.0f : ui::paragraphHeight(kFontBody, px(13), w, hashText) + px(8) + (unverified ? px(theme::tap(32)) : 0.0f)) +
                                    (noTools ? ui::paragraphHeight(kFontBody, px(13), w, toolText) + px(8) : 0.0f) +
                                    (app.gameRunning ? px(26) : 0.0f);
            const float buttonsH = px(theme::tap(40));
            const float notesBottom = box.bottom() - px(24) - buttonsH - px(14) - findingsH;

            // What's new
            ui::eyebrow(x, y, theme::kFaint, tr("WHAT'S NEW"));
            y += px(24);
            const Rect view{x - px(6), y, w + px(12), std::max(px(60), notesBottom - y)};
            const ui::Id scroll = ui::id("#update-notes");
            ui::beginScroll(scroll, view);
            float ny = view.y + px(2);
            static const bool plainNotes = sa_env::nonZero("SA_LAUNCHER_NOTES_PLAIN"); // the old drawing: the notes as plain text, no pictures
            if (rel.fromMain || rel.rawNotes.find_first_not_of(" \t\r\n") == std::string::npos || plainNotes)
                ny += ui::paragraph(kFontBody, px(14), {x, ny, w, 0}, theme::kText,
                                    rel.fromMain ? tr("The newest commit may be unfinished. It's meant for testers.")
                                                 : (rel.fullNotes.empty() ? tr("This release has no notes.") : rel.fullNotes)) + px(6);
            else
            { // the notes as GitHub shows them: headings, lists, links, pictures (release_notes.h)
                launcher::notes_images::setCacheDir(app.gameBuild() / "release_notes_pictures", !app.keepSettings);
                ny += notes::releaseNotes("#update-notes-md", rel.rawNotes, {x, ny, w, 0}, 14) + px(6);
            }
            ui::endScroll(scroll, ny);
            float fy = view.bottom() + px(10);

            ui::paragraph(kFontBody, px(13), {x, fy, w, 0}, howColor, howText);
            fy += ui::paragraphHeight(kFontBody, px(13), w, howText) + px(8);
            if (!skipHash)
            {
                ui::paragraph(kFontBody, px(13), {x, fy, w, 0}, hashColor, hashText);
                fy += ui::paragraphHeight(kFontBody, px(13), w, hashText) + px(8);
                if (unverified)
                {
                    const Rect line{x, fy, w, px(theme::tap(32))};
                    ui::label(kFontBody, px(theme::bodyText()), {line.x, line.y, line.w - px(60), line.h}, theme::kText, tr("Install without a checksum"));
                    ui::toggle("#update-unverified", {line.right() - px(44), line.y, px(44), line.h}, app.updateUnverifiedOk);
                    fy += line.h;
                }
            }
            if (noTools)
            {
                ui::paragraph(kFontBody, px(13), {x, fy, w, 0}, theme::kRed, toolText);
                fy += ui::paragraphHeight(kFontBody, px(13), w, toolText) + px(8);
            }
            if (app.gameRunning)
                ui::paragraph(kFontBody, px(13), {x, fy, w, 0}, theme::kAmber, tr("Close the game first."));

            // buttons, right to left: Update, then the release page, then Close
            Rect row{x, box.bottom() - px(24) - buttonsH, w, buttonsH};
            const std::string updateL = tr("Update"), pageL = rel.fromMain ? tr("View on GitHub") : tr("Release page"), closeL = tr("Close");
            const bool can = factsReady && !blocked && !noTools && !app.gameRunning && (git || !unverified || app.updateUnverifiedOk);
            if (ui::button(updateL + "##update-go", core::cutRight(row, ui::buttonWidth(updateL, theme::icon::kDownload)), ButtonStyle::Primary,
                           theme::icon::kDownload, can))
                app.startUpdateApply();
            core::cutRight(row, px(10));
            if (ui::button(pageL + "##update-page", core::cutRight(row, ui::buttonWidth(pageL, theme::icon::kOpen)), ButtonStyle::Secondary, theme::icon::kOpen, true))
                app.openUpdatePage();
            core::cutRight(row, px(10));
            if (ui::button(closeL + "##update-close", core::cutRight(row, ui::buttonWidth(closeL, 0)), ButtonStyle::Ghost, 0, true))
                app.closeUpdatePanel();
            if (app.updateFactsRunning)
                ui::keepAnimating();
            ui::endLayer();
            setLayer(previous);
        }
    }

    namespace
    {
        // the phone's free storage and device check, asked every few seconds (both are calls out of the frame)
        const launcher::readiness::Verdict &phoneReadiness(App &app)
        {
            static launcher::readiness::Verdict verdict;
            static std::chrono::steady_clock::time_point next{};
            const auto now = std::chrono::steady_clock::now();
            if (now < next)
                return verdict;
            next = now + std::chrono::seconds(4);
            launcher::readiness::Inputs in; // disc and pack have their own lines and cards here
            std::error_code ec;
            const std::filesystem::space_info room = std::filesystem::space(app.profileRoots().settings, ec);
            in.freeKnown = !ec;
            in.freeBytes = ec ? 0 : room.available;
            in.deviceLevel = launcher::phone::deviceState().level; // shared with Setup (model/phone_hooks.h)
            verdict = launcher::readiness::check(in);
            return verdict;
        }

        // the Setup card's second line: how many steps are ready and where the game stands; when both do not fit the card
        // (a longer language), only where the game stands - never cut off with "..."
        std::string setupCardLine(App &app, float maxWidth)
        {
            if (!launcher::caps().hasSetupPipeline)
                return discLine(app);
            int good = 0;
            for (int i = 0; i < kStepCount; ++i)
                good += stepStatus(app, i) == ui::Status::Good ? 1 : 0;
            if (good == kStepCount)
                return tr("Everything is ready");
            const std::string game = gameLine(app);
            const std::string both = trf("{0} of {1} ready", {std::to_string(good), std::to_string(kStepCount)}) + "  \xC2\xB7  " + game;
            return measure(kFontBody, px(theme::smallText()), both) <= maxWidth ? both : game;
        }

        // the Pack card's dot: ready is green, a pack that is old or missing is amber, a bad one red
        Color packColor(const App &app)
        {
            const ui::Status s = packStatus(app);
            return s == ui::Status::Good ? theme::kTeal : s == ui::Status::Failed ? theme::kRed : theme::kAmber;
        }


        // A phone's or a tablet's cards: only what the tab strip has no way to (the disc or Setup, the game pack) and, as on a
        // computer, Report a problem while something needs the player. Mods, Saves and Report are tabs. The cards are a
        // column of full-width rows (phone upright: along the bottom, under the name; on its side: beside the name, `beside`)
        // or a row along the bottom (a tablet, `row`), wrapping to more rows when a card would be narrower than its text
        // wants. A card is 72 dp, its row 90 when a line takes two (a longer language). Cards that do not fit under the name and
        // Play (an error card under them, a short window) are left out from the last one up: the disc's card goes last.
        void touchCards(App &app, Rect r, double since, float top, float x, float w, bool beside, bool row)
        {
            const launcher::Caps &caps = launcher::caps();
            struct Card
            {
                const char *id;
                char32_t icon;
                Color color;
                std::string title, line;
                int reveal;
            };
            std::vector<Card> cards;
            cards.push_back({"#card-setup", caps.hasSetupPipeline ? theme::icon::kRepair : theme::icon::kDisc,
                             (caps.hasSetupPipeline ? gameStatus(app) : discStatus(app)) == ui::Status::Good ? theme::kTeal : theme::kAmber,
                             caps.hasSetupPipeline ? tr("Setup") : tr("Disc"), std::string(), 5}); // its line is made below, once the card's width is known
            if (const std::string building = caps.hasPackImport ? phoneBuildLine(app.packStatus.ready()) : std::string(); caps.hasPackImport)
                cards.push_back({"#card-pack", theme::icon::kDownload, packColor(app), tr("Game pack"), building.empty() ? launcher::pack::line(app.packStatus) : building, 6});
            if (caps.hasReportPanel && reportAttention(app))
                cards.push_back({"#card-report", theme::icon::kBug, theme::kAmber, tr("Report a problem"), tr("Logs, screenshots and notes in one zip"), 7});

            const core::Title *add = titleToAdd(app); // [stories] the other city: offered last, first to go when there is no room
            if (add)
                cards.push_back({"#card-add-title", theme::icon::kDisc, theme::kDim, add->title, tr("Not set up yet. Add it with its own disc."), 8});

            const float gap = px(12), rowGap = px(16), maxW = px(420), minW = px(300);
            const float textInset = px(80); // the icon on the left, the chevron on the right
            const float bottom = r.bottom() - px(row ? 20 : 16);
            for (;;)
            {
                const int n = int(cards.size());
                if (n == 0)
                    return;
                // a tablet: as many to a row as are at least minW wide (at most maxW, left-aligned as the computer's
                // alert cards); a phone: one to a row, the column's width
                const int cols = row ? std::max(1, std::min(n, int((w + rowGap) / (minW + rowGap)))) : 1;
                const int rows = (n + cols - 1) / cols;
                const float cardW = row ? std::min(maxW, (w - float(cols - 1) * rowGap) / float(cols)) : w;
                const float lineW = cardW - textInset;
                std::vector<std::string> lines;
                std::vector<float> rowH(size_t(rows), px(theme::minTap() + 24)); // each row as tall as its tallest card
                for (int i = 0; i < n; ++i)
                {
                    const Card &c = cards[size_t(i)];
                    lines.push_back(std::string_view(c.id) == "#card-setup" ? setupCardLine(app, lineW) : c.line);
                    if (cardLines(lines.back(), lineW) > 1)
                        rowH[size_t(i / cols)] = px(theme::minTap() + 42);
                }
                float total = float(rows - 1) * gap;
                for (float h : rowH)
                    total += h;
                const float y0 = beside ? std::max(r.y + px(16), r.y + (r.h - total) * 0.5f) : bottom - total;
                if (beside ? y0 + total > r.bottom() - px(8) : y0 < top + px(8))
                {
                    cards.pop_back(); // no room under the name: the most important cards first
                    continue;
                }
                float rowY = y0;
                for (int i = 0; i < n; ++i)
                {
                    const Card &c = cards[size_t(i)];
                    const Rect box{x + float(i % cols) * (cardW + rowGap), rowY, cardW, rowH[size_t(i / cols)]};
                    if (i % cols == cols - 1)
                        rowY += box.h + gap;
                    pushReveal(since, c.reveal, 20);
                    if (glassCard(c.id, box, c.icon, c.color, c.title, lines[size_t(i)]))
                    {
                        if (std::string_view(c.id) == "#card-setup")
                            openSetup(-1);
                        else if (std::string_view(c.id) == "#card-pack")
                            openSetup(kStepPack);
                        else if (std::string_view(c.id) == "#card-add-title")
                            addTitle(app, *add);
                        else
                            openSheet(Sheet::Report);
                    }
                    popReveal();
                }
                return;
            }
        }
    }

    namespace
    {
        // A computer's Home: the name's column on the left and the gallery tile on its right, as one block a little above the
        // middle (the skyline stays in view under it). A window without the width for the tile beside the name has it under
        // the column when there is the height (below), else no tile: the title bar's Media is the way in.
        struct DesktopTile
        {
            float sideMargin = 0, heroTop = 0, tileW = 0, tileH = 0, tileTop = 0;
            bool below = false;
        };

        DesktopTile desktopTile(Rect r, float left, float colW)
        {
            DesktopTile d;
            d.sideMargin = std::max(px(56), r.w * 0.07f);
            const float heroH = px(250); // the eyebrow, the name, the tagline, Play and the line under it
            float blockH = heroH;
            const float room = std::min(r.right() - d.sideMargin - (left + colW) - px(40), r.w * 0.29f);
            const bool media = launcher::caps().hasMedia;
            if (media && room >= px(260))
            {
                d.tileW = std::min(px(440), room);
                d.tileH = galleryTileHeight(d.tileW);
                blockH = std::max(heroH, d.tileH);
            }
            else if (const float w = std::min(px(400), colW); media && w >= px(260) && heroH + px(32) + galleryTileHeight(w) <= r.h - px(80))
            {
                d.below = true;
                d.tileW = w;
                d.tileH = galleryTileHeight(w);
                blockH = heroH + px(32) + d.tileH;
            }
            d.heroTop = d.tileTop = r.y + std::max(px(40), (r.h - blockH) * 0.30f); // beside: the eyebrow level with the tile's top
            return d;
        }
    }

    void drawHome(Rect r)
    {
        App &app = *shell.app;
        if (app.partTab)
            return launcher::gamePart().drawTab(app, r);
        const auto colors = libraryColors(app.settings.libraryPalette);
        applyPackDemo(app);
        updatePanel(app, r);
        updateNote(app, r);
        const double since = shell.mode == Mode::Home ? shell.modeSince : ui::state.time;
        // a phone: 24 dp from the edge; upright the name and its button run the width and the cards sit under them, on its
        // side the cards are a column on the right and the name keeps the left; a tablet has them in a row along the bottom
        const bool touch = theme::touchFirst, beside = phoneLike() && !phoneUpright();
        const bool cardRow = tabletLike();
        const float cardsW = beside ? std::min(px(380), r.w * 0.40f) : 0;
        const float left = touch ? r.x + px(24) : r.x + std::max(px(56), r.w * 0.07f);
        const float colW = touch ? std::min(px(560), r.w - px(48) - (beside ? cardsW + px(24) : 0)) : std::min(px(560), r.w * 0.55f);
        const DesktopTile desk = touch ? DesktopTile{} : desktopTile(r, left, colW);
        // a phone held sideways with little height: a smaller name and button, tighter gaps, so all of it stays above the tabs
        const bool low = beside && r.h < px(340);
        float y = touch ? r.y + (low ? px(8) : std::max(px(16), r.h * (beside ? 0.06f : 0.09f))) : desk.heroTop;

        pushReveal(since, 0);
        const float titlesW = touch ? drawTitleSwitch(left, y - px(low ? 16 : 12), colW) : 0;
        if (titlesW > 0 && !low)
            y += px(44);
        if (titlesW <= 0 || !low) // no height to spare: the titles stand in the small line's place
            ui::eyebrow(left, y, colors.accent, core::kGame.eyebrow);
        updatePill(app, left + (low ? titlesW : 0), left + (touch ? colW : std::min(colW, px(400))), y);
        popReveal();
        y += px(low ? 18 : 24);
        pushReveal(since, 1);
        {
            const char *homeTitle = core::kGame.homeTitle ? core::kGame.homeTitle : app.title();
            // the name in the brand font when the player has one installed (kFontBrand), else in the display font
            float size = low ? (fontFound(kFontBrand) ? px(50) : px(42)) : fontFound(kFontBrand) ? px(66) : px(58);
            // Fit the title to its column on phones, tablets and narrow desktop windows.
            size *= std::min(1.0f, colW / std::max(1.0f, measure(kFontBrand, size, homeTitle)));
            const FontMetrics m = metrics(kFontBrand, size);
            // a soft glow under the name
            shadow({left, y + m.ascent * 0.35f, measure(kFontBrand, size, homeTitle), m.ascent * 0.6f},
                   withAlpha(colors.accent, 0.19f), px(26), px(10));
            drawText(kFontBrand, size, left - px(2), y + m.ascent, theme::kText, homeTitle);
            y += m.ascent + m.descent + px(4);
        }
        popReveal();
        pushReveal(since, 2);
        // a phone (touch): no keyboard, no drag and drop, no "computer"
        // once after an update its one sentence stands in the tagline's place (gone at the next start)
        const bool notice = !app.newsOpen && !app.announcementText().empty();
        const bool news = app.newsOpen && !app.newsText.empty();
        const std::string tagline = notice ? app.announcementText() : news ? trf("New in {0}", {app.installedVersionText()}) + ": " + app.newsText
                                         : core::kGame.homeSubtitle ? tr(core::kGame.homeSubtitle) : tr("Built from your own disc");
        const float closeW = notice ? px(theme::tap(36)) : 0;
        const float tagSize = px(news || notice ? 14 : 16), tagW = notice ? colW - closeW - px(6) : news ? std::min(colW, px(440)) : colW;
        if (notice && ui::iconButton("#dismiss-announcement", theme::icon::kClose, {left + colW - closeW, y, closeW, closeW}, tr("Dismiss")))
            app.dismissAnnouncement();
        const float tagH = ui::paragraphHeight(kFontBody, tagSize, tagW, tagline, 1.3f);
        if (tagH > px(30)) // a longer language: two lines
            ui::paragraph(kFontBody, tagSize, {left, y, tagW, 0}, news || notice ? theme::kText : theme::kDim, tagline, 1.3f);
        else
            ui::label(kFontBody, tagSize, {left, y, tagW, px(26)}, news || notice ? theme::kText : theme::kDim, tagline);
        popReveal();
        y += px(low ? 38 : 48) + (tagH > px(30) ? tagH - px(24) : 0);
        if (!low)
        {
            rect({left, y - px(13), std::min(colW, px(320)), ui::hairline()}, withAlpha(colors.accent, .18f));
            rect({left, y - px(14), px(36), px(2)}, withAlpha(colors.accent, .75f), px(1));
        }

        // the one thing to do next
        pushReveal(since, 3);
        // --demo stale: the build out of date, as after a change to the source (screenshots)
        // --demo fix: the same, and the build lacks a numbered fix (model/fixes.h)
        const bool staleDemo = (shell.options.demo == "stale" || shell.options.demo == "fix") && app.doctorDone && !app.doctorCached;
        if (staleDemo && !app.doctor["build"]["built"].boolean()) // the check's answer, so every line that says so does
        {
            bool ok = false;
            app.doctor = launcher::Json::parse(shell.options.demo == "fix" ? "{\"build\": {\"built\": true, \"current\": false, \"revision\": 0, \"revision_wanted\": 1}}"
                                                                           : "{\"build\": {\"built\": true, \"current\": false}}", &ok);
        }
        // --demo ready: the disc and everything else as they are on a finished setup (screenshots: Play, with no disc to read)
        const bool readyDemo = shell.options.demo == "ready" || shell.options.demo == "playable";
        const std::string next = staleDemo ? "build" : readyDemo ? "play" : app.next();
        // Multiplayer, beside it: the other way to start
        const std::string multiL = tr("Multiplayer");
        const float multiSize = px(15), multiW = ui::buttonWidth(multiL, theme::icon::kPeople, multiSize);
        const std::string chatL = "Discord"; // a name: the same in every language
        const float chatW = ui::buttonWidth(chatL, theme::icon::kDiscord, multiSize);
        // (a phone held sideways has no height to spare: Play gives up width, so that the three stay in one row)
        const float playW = phoneUpright() ? colW : phoneSideways() ? std::clamp(colW - px(24) - multiW - chatW, px(110), px(232)) : px(232);
        const Rect big{left, y, playW, px(low ? 52 : touch ? 60 : 56)};
        const std::string playL = tr("Play");
        // the big button's label is the other place for Pricedown
        const float heroSize = fontFound(kFontBrand) ? px(31) : px(23); // Pricedown is small on its body; the display font a size up from body text
        // as wide as its label needs (Pricedown at that size is wide), never narrower than the usual 232
        auto fit = [&](std::string_view label, char32_t icon) {
            return Rect{big.x, big.y, std::max(big.w, ui::buttonWidth(label, icon, heroSize, kFontBrand) + px(12)), big.h};
        };
        bool primary = false;
        std::string below;
        Color belowColor = theme::kFaint;
        float extra = 0; // the room the rows under Play take
        // Home has three buttons on purpose: Play, Multiplayer and Discord. The game's language is on the Language page, the game's
        // keys and Help are in Settings (sheets.cpp).
        const float colRight = left + colW;
        // Multiplayer, the other way to start, and Discord: as tall as Play, narrower, beside it. Where the column is too narrow (a
        // phone upright) the two go under Play, sharing a row when both fit. Returns the room they take together. `why`: Multiplayer
        // cannot be pressed now, and the reason
        auto sideButtons = [&](Rect playB, const std::string &why) {
            const float gap = px(12), rowGap = px(10);
            if (!launcher::caps().hasMultiplayer) // no Multiplayer page
            {
                if (!core::kGame.discord)
                    return playB;
                const bool below = playB.right() + gap + chatW > colRight + 1;
                const Rect d = below ? Rect{playB.x, playB.bottom() + rowGap, chatW, px(theme::tap(40))} : Rect{playB.right() + gap, playB.y, chatW, playB.h};
                if (ui::button(chatL, d, ButtonStyle::Secondary, theme::icon::kDiscord, true, multiSize))
                    app.openDiscord();
                ui::tooltip(ui::id(chatL), d, tr("Chat and ask for help (opens your browser)"));
                return Rect{playB.x, playB.y, d.right() - playB.x, std::max(playB.bottom(), d.bottom()) - playB.y};
            }
            const bool beneath = phoneUpright() || playB.right() + gap + multiW > colRight + 1;
            const float lineW = std::min(colW, std::max(playB.w, multiW + gap + chatW)), spare = std::max(0.0f, lineW - multiW - gap - chatW);
            const bool pair = beneath ? lineW >= multiW + gap + chatW : playB.right() + gap + multiW + gap + chatW <= colRight + 1;
            const Rect m = beneath ? Rect{playB.x, playB.bottom() + rowGap, pair ? multiW + spare * 0.5f : std::max(playB.w, multiW), px(theme::tap(48))}
                                   : Rect{playB.right() + gap, playB.y, multiW, playB.h};
            const Rect d = pair ? Rect{m.right() + gap, m.y, beneath ? chatW + spare * 0.5f : chatW, m.h}
                                : Rect{playB.x, m.bottom() + rowGap, beneath ? m.w : chatW, px(theme::tap(beneath ? 48 : 40))};
            if (ui::button(multiL, m, ButtonStyle::Second, theme::icon::kPeople, why.empty(), multiSize))
                openSheet(Sheet::Multiplayer);
            ui::tooltip(ui::id(multiL), m, !why.empty() ? why : launcher::netplay::saidPlayers() == 8 ? tr("Play with up to seven friends")
                                                                                : trf("Play with up to {0} friends", {std::to_string(launcher::netplay::saidPlayers() - 1)}));
            if (ui::button(chatL, d, ButtonStyle::Secondary, theme::icon::kDiscord, true, multiSize))
                app.openDiscord();
            ui::tooltip(ui::id(chatL), d, tr("Chat and find people to play with (opens your browser)"));
            return Rect{playB.x, playB.y, std::max(m.right(), d.right()) - playB.x, std::max(m.bottom(), d.bottom()) - playB.y};
        };
        if (app.gameRunning && gamewindow::gameClosing()) // the player ended it, it writes its last files: Play in a moment
            ui::button(playL, fit(playL, theme::icon::kPlay), ButtonStyle::Primary, theme::icon::kPlay, false, heroSize, kFontBrand);
        else if (app.gameRunning)
        {
            const Rect now{big.x, big.y, phoneUpright() ? colW : std::min(colW, px(300)), big.h};
            if (app.canShowGame())
            {
                if (ui::button(tr("Back to the game"), now, ButtonStyle::Primary, theme::icon::kPlay, !app.gameStopping(), heroSize,
                               kFontBrand))
                    app.showGame();
            }
            else
                playing(app, now);
            extra = stopGameButton(app, now, colRight);
            below = app.canShowGame() ? trf("Playing  \xC2\xB7  {0}", {duration(ui::state.wall - app.gameStart)}) : tr("This window comes back when the game ends.");
        }
        else if (launcher::gamePart().drawPlay(app, big, below))
            ;
        else if (!app.doctorDone || app.doctorCached)
        {
            // the last answer is on screen; this run's check is still out: nothing to press yet
            const Rect b = fit(playL, theme::icon::kPlay);
            ui::button(playL, b, ButtonStyle::Primary, theme::icon::kPlay, false, heroSize, kFontBrand);
            const Rect m = sideButtons(b, tr("Checking"));
            const float at = m.right();
            if (!phoneUpright())
            {
                ui::spinner(at + px(26), b.cy(), px(8), theme::kDim, px(2));
                ui::label(kFontBody, px(theme::bodyText()), {at + px(44), b.y, px(200), b.h}, theme::kDim, tr("Checking"));
            }
            extra = m.bottom() - b.bottom();
            below = app.doctorCached ? buildSummary(app) : "";
        }
        else if (app.doctorFailed())
        {
            const std::string label = app.doctorRunning ? tr("Checking...") : tr("Check again");
            primary = ui::button(label, fit(label, theme::icon::kRefresh), ButtonStyle::Primary, theme::icon::kRefresh,
                                 !app.doctorRunning, heroSize, kFontBrand);
            if (primary || (platform::input.key(platform::kKeyEnter) && !ui::state.focusVisible && ui::inputAllowed()))
                app.refresh();
            below = tr("The check didn't finish. Try again.");
            belowColor = theme::kRed;
        }
        else if (next == "build")
        {
            // an update is offered, never forced: Play stays the big button (the game that is built still runs), the
            // update a quieter one under it
            const Rect playB = fit(playL, theme::icon::kPlay);
            primary = ui::button(playL, playB, ButtonStyle::Primary, theme::icon::kPlay, true, heroSize, kFontBrand);
            if (primary || (platform::input.key(platform::kKeyEnter) && !ui::state.focusVisible && ui::inputAllowed()))
                play(app);
            const float pairH = sideButtons(playB, {}).bottom() - playB.y;
            // the update says it is new with a badge; why, in its tooltip
            y += pairH + px(14);
            const std::string kUpdate = tr("Update the build");
            const std::string newL = tr("NEW");
            const Rect update{left, y, ui::buttonWidth(kUpdate, theme::icon::kRepair, 0, kFontSemibold, newL), px(theme::tap(40))};
            if (ui::button(kUpdate, update, ButtonStyle::Secondary, theme::icon::kRepair, !app.busy(), 0, kFontSemibold, newL))
                openSetup(-1); // a build is walked through: the steps, then the update on the last one
            const launcher::Json &reasons = app.doctor["build"]["reasons"];
            std::string why = staleDemo ? tr("The source changed since the last build") : reasons.size() ? reasons[0].str() : "";
            if (!why.empty())
                why[0] = char(std::toupper(static_cast<unsigned char>(why[0])));
            ui::tooltip(ui::id(kUpdate), update, why.empty() ? tr("A newer build is ready.") : trf("{0}: updating rebuilds the game.", {why}));
            y += px(theme::tap(40)) - big.h; // the lines under it follow the smaller button
            below = buildSummary(app);
            if (const auto [have, want] = app.missingFix(); want)
            {
                below = trf("The game has to be built once more: {0}.", {launcher::fixes::lacking(have, want)});
                belowColor = theme::kAmber;
            }
        }
        else if (next == "play")
        {
            const Rect playB = fit(playL, theme::icon::kPlay);
            primary = ui::button(playL, playB, ButtonStyle::Primary, theme::icon::kPlay, true, heroSize, kFontBrand);
            if (primary || (platform::input.key(platform::kKeyEnter) && !ui::state.focusVisible && ui::inputAllowed()))
                play(app);
            extra = sideButtons(playB, {}).bottom() - playB.bottom();
            below = launcher::caps().runsTools ? buildSummary(app) : discLine(app);
            if (!launcher::caps().runsTools) // a phone: what is worth knowing before Play (model/readiness.h)
                if (const launcher::readiness::Verdict &v = phoneReadiness(app); !v.line.empty())
                {
                    below = v.line;
                    belowColor = v.level == launcher::readiness::Level::Failed ? theme::kRed : theme::kAmber;
                }
            if (launcher::phone::deviceState().untested)
            {
                below = tr("This device is unsupported.");
                belowColor = theme::kAmber;
            }
            if (const uint64_t s = app.playedSeconds(); s >= 60 && belowColor == theme::kFaint)
                below += (below.empty() ? "" : "  \xC2\xB7  ") + trf("Played {0}", {duration(double(s))});
        }
        else
        {
            const std::string contL = tr("Continue setup");
            if (ui::button(contL, fit(contL, theme::icon::kChevronRight), ButtonStyle::Primary, theme::icon::kChevronRight, true, heroSize, kFontBrand))
                openSetup(-1);
            const Rect contB = fit(contL, theme::icon::kChevronRight);
            extra = sideButtons(contB, next == "pack" ? tr("Add the game pack first") : tr("Finish the setup first")).bottom() - contB.bottom();
            if (next == "pack") // a phone with its disc and no usable game pack: what is wrong with it
            {
                below = launcher::pack::line(app.packStatus);
                belowColor = packStatus(app) == ui::Status::Failed ? theme::kRed : theme::kAmber;
            }
        }
        y += big.h + px(low ? 8 : 16) + extra;
        // (a phone held sideways: left out when it would be cut by the tabs; the disc's and the pack's cards say the same)
        if (!below.empty() && (!low || y + px(20) <= r.bottom()))
        {
            if (belowColor == theme::kAmber && measure(kFontBody, px(theme::smallText()), below) > colW && !low) // what is missing, in full
                y += ui::paragraph(kFontBody, px(theme::smallText()), {left, y, colW, 0}, belowColor, below) - px(20);
            else
                ui::label(kFontBody, px(theme::smallText()), {left, y, colW, px(20)}, belowColor, below);
        }
        // RetroAchievements: one quiet line when signed in or when the sign-in has run out; nothing when they are off
        const float achH = low || !sheetAvailable(Sheet::Achievements) ? 0.0f : achievementsHomeLine({left, y + px(22), colW, 0});
        popReveal();
        y += px(40) + (achH > 0 ? px(10) : 0.0f);

        // the game ended with an error, or the check failed: say why, under the button
        if (app.gameEnded && app.gameExit != 0 && !shell.gameErrorDismissed && !app.gameRunning)
        {
            pushReveal(since, 4);
            const std::string text = app.gameExitText();
            const float h = ui::paragraphHeight(kFontBody, px(theme::bodyText()), colW - px(40), text) + px(70);
            const Rect box{left, y, colW, h};
            ui::card(box, theme::kErrorFill, theme::kRed);
            ui::paragraph(kFontBody, px(theme::bodyText()), {box.x + px(22), box.y + px(16), box.w - px(40), 0}, theme::kText, text);
            float bx = box.x + px(16);
            const float by = box.bottom() - px(44);
            const std::string logL = tr("Open the log"), dismissL = tr("Dismiss");
            const float w1 = ui::buttonWidth(logL, theme::icon::kDocument);
            if (ui::button(logL, {bx, by, w1, px(34)}, ButtonStyle::Ghost, theme::icon::kDocument))
                launcher::openFile(app.gameLog);
            bx += w1 + px(6);
            if (ui::button(dismissL, {bx, by, ui::buttonWidth(dismissL), px(34)}, ButtonStyle::Ghost))
                shell.gameErrorDismissed = true;
            popReveal();
        }
        else if (app.doctorFailed() && !app.doctorError.empty())
        {
            pushReveal(since, 4);
            const float h = std::min(px(160), ui::paragraphHeight(kFontMono, px(12), colW - px(40), app.doctorError, 1.4f) + px(32));
            const Rect box{left, y, colW, h};
            ui::card(box, theme::kErrorFill, theme::kRed);
            render::pushClip(box.inset(px(4)));
            ui::paragraph(kFontMono, px(12), {box.x + px(22), box.y + px(16), box.w - px(40), 0}, theme::kDim, app.doctorError, 1.4f);
            render::popClip();
            popReveal();
        }

        if (theme::touchFirst)
        {
            touchCards(app, r, since, y, beside ? r.right() - px(24) - cardsW : left, beside ? cardsW : r.w - px(48), beside, cardRow);
            if (app.gameRunning)
                ui::wakeAt(std::floor(ui::state.wall) + 1.0);
            return;
        }
        const launcher::Caps &caps = launcher::caps();
        // an alert card along the bottom, only while something needs the player: the last run or task ended badly (Report a
        // problem) or a download was blocked (Manual setup). Setup, Mods and Saves live in the title bar.
        struct Alert
        {
            const char *id;
            std::string title, line;
        };
        std::vector<Alert> alerts;
        if (caps.hasReportPanel && reportAttention(app))
            alerts.push_back({"#card-report", tr("Report a problem"), tr("Logs, screenshots and notes in one zip")});
        if (caps.runsTools && shell.manualHint)
            alerts.push_back({"#card-manual", tr("Manual setup"), tr("A download was blocked: save the files by hand")});
        const float alertH = px(74), alertTop = r.bottom() - px(36) - alertH;
        const bool alertRow = !alerts.empty() && alertTop >= y + px(12); // a short window: the essentials first
        const float bottomLimit = alertRow ? alertTop - px(24) : r.bottom() - px(28);

        // the gallery: beside the name when the window is wide enough (desktopTile, worked out before the name), else under
        // the column when there is the height, else not at all (the title bar's Media is the way in)
        if (desk.tileW > 0)
        {
            const Rect tile = desk.below ? Rect{left, std::max(y, desk.heroTop + px(250) + px(32)), desk.tileW, desk.tileH}
                                         : Rect{r.right() - desk.sideMargin - desk.tileW, desk.tileTop, desk.tileW, desk.tileH};
            if (tile.bottom() <= bottomLimit) // an error card or a second row under Play can take its room
            {
                pushReveal(since, 4);
                drawGalleryTile(app, tile, reduceMotion(app) || app.gameRunning);
                popReveal();
            }
        }

        if (alertRow)
        {
            const float gap = px(16);
            const float w = std::min(px(420), (r.right() - desk.sideMargin - left - float(alerts.size() - 1) * gap) / float(alerts.size()));
            float x = left;
            for (const Alert &a : alerts)
            {
                pushReveal(since, 5, 20);
                if (glassCard(a.id, {x, alertTop, w, alertH}, a.id == std::string_view("#card-report") ? theme::icon::kBug : theme::icon::kDownload,
                              theme::kAmber, a.title, a.line))
                {
                    if (a.id == std::string_view("#card-report"))
                        openSheet(Sheet::Report);
                    else
                        offlineOpen(app, shell.manualEntry);
                }
                popReveal();
                x += w + gap;
            }
        }
        else if (!desk.below) // keep the library below the main actions when there is room
        {
            const float bottom = r.bottom() - px(30);
            const float top = std::max(y, desk.tileW > 0 ? desk.tileTop + desk.tileH : 0.0f) + px(24);
            const float width = std::min(px(390), r.right() - desk.sideMargin - left);
            if (width >= px(190) && bottom - px(74) >= top)
            {
                pushReveal(since, 5, 20);
                if (glassCard("#home-library-card", {left, bottom - px(74), width, px(74)}, theme::icon::kGame,
                              libraryColors(app.settings.libraryPalette).accent, tr("Game library"), tr("Browse games and releases")))
                    openSheet(Sheet::Library);
                popReveal();
            }
        }
        if (app.gameRunning)
            ui::wakeAt(std::floor(ui::state.wall) + 1.0); // the clock on the playing indicator
    }
}
