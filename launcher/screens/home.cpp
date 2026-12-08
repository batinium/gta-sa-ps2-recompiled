// Home: everything is ready. The name over the sunset, one big button for the next thing to do (Play, Update the
// build, Check again) with the game's language and keys beside it, what was built under it, and the gallery tile. Setup,
// Mods and Saves are in the title bar; a phone or a tablet has no title bar: its tab strip has Mods, Saves and Report, and
// Home keeps cards only for the disc (or Setup) and the game pack (touchCards).
#include "shell.h"

#include "core/i18n.h"
#include "model/phone_hooks.h"
#include "model/readiness.h"
#include "model/system.h"
#include "platform/platform.h"

#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>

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

        // a translucent card over the backdrop; clicking it does `action`
        bool glassCard(std::string_view idLabel, Rect r, char32_t icon, Color iconColor, std::string_view title, std::string_view line)
        {
            const ui::Interaction in = ui::interact(ui::id(idLabel), r, true);
            ui::Widget &w = *in.w;
            const Rect box = glassPanel(r, w.hover, 0.78f, 0.70f);
            // the desktop's card is 74 high with its icon 36 down; a finger's is as tall as it is, the icon in the middle
            const bool touch = theme::touchFirst;
            const float cy = touch ? box.cy() : box.y + px(36);
            circle(box.x + px(34), cy, px(16), withAlpha(iconColor, 0.14f));
            drawIcon(kFontIcons, px(15), box.x + px(34), cy, iconColor, icon);
            const float lineW = box.w - px(80);
            // a longer language: the second line of a card that has the room (the desktop's strip; a finger's card made
            // 90 dp tall by touchCards)
            const bool twoLines = cardLines(line, lineW) > 1 && (!touch || box.h >= px(88));
            ui::label(kFontSemibold, px(theme::bodyText()), {box.x + px(60), touch ? cy - px(twoLines ? 30 : 21) : box.y + px(18), box.w - px(80), px(22)},
                      theme::kText, title);
            if (twoLines)
            {
                std::vector<std::string> parts = wrap(kFontBody, px(theme::smallText()), line, lineW);
                if (parts.size() > 2)
                    parts[1] += " " + parts[2];
                parts.resize(2); // one word longer than the card: its second line is empty
                const float lineY = touch ? cy - px(7) : box.y + px(40);
                for (size_t i = 0; i < 2; ++i)
                    ui::label(kFontBody, px(theme::smallText()), {box.x + px(60), lineY + float(i) * px(17), lineW, px(18)},
                              theme::kDim, parts[i]);
            }
            else
                ui::label(kFontBody, px(theme::smallText()), {box.x + px(60), theme::touchFirst ? cy + px(2) : box.y + px(40), lineW, px(20)},
                          theme::kDim, line);
            drawIcon(kFontIcons, px(11), box.right() - px(22), cy, withAlpha(theme::kDim, 0.4f + 0.6f * w.hover), theme::icon::kChevronRight);
            if (w.focus > 0.01f)
                outline(box.inset(-px(3)), withAlpha(theme::kPink, w.focus), px(2), px(theme::kRadius + 3));
            return in.clicked;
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

    // Stop game: to the right of the playing indicator. Asks the game to close as the window's close button does; a game
    // still there a few seconds later is ended (App::stopGame).
    void stopGameButton(App &app, Rect indicator)
    {
        const bool stopping = app.gameStopping();
        const std::string label = stopping ? tr("Stopping...") : tr("Stop game");
        const float h = px(40);
        const float w = std::max(px(150), ui::buttonWidth(label, theme::icon::kStop) + px(8));
        if (ui::button(label, {indicator.right() + px(12), indicator.cy() - h / 2, w, h}, ButtonStyle::Secondary, theme::icon::kStop,
                       !stopping))
            app.stopGame();
        if (stopping)
            ui::wakeAt(ui::state.wall + 0.25);
    }

    namespace
    {
        // "Update available: v0.2.0": a quiet strip at the top of Home (never a dialog, never blocks Play). "Update" opens the
        // panel that says what will happen (updatePanel); "What's new" opens the same panel at the notes. "Not now" hides the
        // strip until a newer release. Where an update can't be applied from here (no tools), only the release page is offered.
        std::string shortened(std::string line, float width);

        void updateBanner(App &app, Rect r)
        {
            if (!launcher::caps().hasUpdateCheck || !app.updateBanner())
                return;
            const std::string title = update::bannerTitle(app.updateResult.release);
            std::string line = app.updateResult.release.notes.substr(0, app.updateResult.release.notes.find('\n'));
            if (app.updateResult.release.fromMain)
                line = tr("The newest commit of the main branch (for testers)");
            const float h = px(54);
            const Rect box{r.x + px(24), r.y + px(14), r.w - px(48), h};
            rectEx(box, withAlpha(theme::kSurface, 0.82f), withAlpha(theme::kSurface, 0.7f), px(theme::kRadius), theme::ink(0.10f), ui::hairline());
            circle(box.x + px(28), box.cy(), px(5), theme::kTeal);
            const std::string laterL = tr("Not now"), newsL = tr("What's new"), updateL = tr("Update");
            const bool canApply = app.updateAvailable();
            float right = box.right() - px(14);
            const float nw = ui::buttonWidth(laterL, 0);
            right -= nw;
            if (ui::button(laterL, {right, box.y + px(8), nw, px(38)}, ButtonStyle::Ghost, 0, true))
                app.dismissUpdate();
            const float ww = ui::buttonWidth(newsL, theme::icon::kInfo);
            right -= px(8) + ww;
            if (ui::button(newsL, {right, box.y + px(8), ww, px(38)}, ButtonStyle::Ghost, theme::icon::kInfo, !app.busy()))
            {
                if (canApply)
                    app.openUpdatePanel();
                else
                    app.openUpdatePage();
            }
            if (canApply)
            {
                const float uw = ui::buttonWidth(updateL, theme::icon::kDownload);
                right -= px(8) + uw;
                if (ui::button(updateL, {right, box.y + px(8), uw, px(38)}, ButtonStyle::Primary, theme::icon::kDownload, !app.busy()))
                    app.openUpdatePanel();
            }
            const float textW = std::max(px(120), right - px(12) - (box.x + px(46)));
            ui::label(kFontSemibold, px(theme::bodyText()), {box.x + px(46), box.y + px(7), textW, px(22)}, theme::kText, title);
            if (measure(kFontBody, px(theme::smallText()), line) > textW)
                line = shortened(line, textW);
            ui::label(kFontBody, px(theme::smallText()), {box.x + px(46), box.y + px(28), textW, px(20)}, theme::kDim, line);
        }

        // text cut to `width` with "..." (a label has no room to wrap)
        std::string shortened(std::string line, float width)
        {
            while (line.size() > 4 && measure(kFontBody, px(theme::smallText()), line + "...") > width)
            {
                size_t cut = line.size() - 1;
                while (cut > 0 && (static_cast<unsigned char>(line[cut]) & 0xC0) == 0x80)
                    --cut; // not in the middle of a UTF-8 character
                line.resize(cut);
            }
            return line + "...";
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
            const float width = std::min(px(660), window.w - px(32));
            const float height = std::min(window.h - px(32), px(620));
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
                howText = tr("The download is checked first, and the previous version is kept so you can go back.");
            if (hash == App::UpdateHash::Listed)
                hashText = tr("The download is checked against the release's checksum.");
            else if (hash == App::UpdateHash::InAsset)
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
            const std::string notes = rel.fromMain ? tr("The newest commit may be unfinished. It's meant for testers.")
                                                   : (rel.fullNotes.empty() ? tr("This release has no notes.") : rel.fullNotes);
            ny += ui::paragraph(kFontBody, px(14), {x, ny, w, 0}, theme::kText, notes) + px(6);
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
            if (const launcher::phone::DeviceHooks *device = launcher::phone::deviceHooks(); device && device->level)
                in.deviceLevel = device->level();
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
            if (caps.hasPackImport)
                cards.push_back({"#card-pack", theme::icon::kDownload, packColor(app), tr("Game pack"), launcher::pack::line(app.packStatus), 6});
            if (caps.hasReportPanel && reportAttention(app))
                cards.push_back({"#card-report", theme::icon::kBug, theme::kAmber, tr("Report a problem"), tr("Logs, screenshots and notes in one zip"), 7});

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
        applyPackDemo(app);
        updateBanner(app, r);
        updatePanel(app, r);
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
        ui::eyebrow(left, y, theme::kPink, "GRAND THEFT AUTO");
        popReveal();
        y += px(low ? 18 : 24);
        pushReveal(since, 1);
        {
            // the name in the brand font when the player has one installed (kFontBrand), else in the display font
            float size = low ? (fontFound(kFontBrand) ? px(50) : px(42)) : fontFound(kFontBrand) ? px(66) : px(58);
            if (touch) // a narrow phone: never wider than its column
                size *= std::min(1.0f, colW / std::max(1.0f, measure(kFontBrand, size, app.title())));
            const FontMetrics m = metrics(kFontBrand, size);
            // a soft glow under the name
            shadow({left, y + m.ascent * 0.35f, measure(kFontBrand, size, app.title()), m.ascent * 0.6f},
                   withAlpha(theme::kPink, 0.16f), px(26), px(10));
            drawText(kFontBrand, size, left - px(2), y + m.ascent, theme::kText, app.title());
            y += m.ascent + m.descent + px(4);
        }
        popReveal();
        pushReveal(since, 2);
        // a phone (touch): no keyboard, no drag and drop, no "computer"
        const std::string &tagline = touch ? tr("Built from your own disc to run on this device")
                                           : tr("Built from your own disc to run on this computer");
        const float tagH = ui::paragraphHeight(kFontBody, px(16), colW, tagline, 1.3f);
        if (tagH > px(30)) // a longer language: two lines
            ui::paragraph(kFontBody, px(16), {left, y, colW, 0}, theme::kDim, tagline, 1.3f);
        else
            ui::label(kFontBody, px(16), {left, y, colW, px(26)}, theme::kDim, tagline);
        popReveal();
        y += px(low ? 38 : 48) + (tagH > px(30) ? tagH - px(24) : 0);

        // the one thing to do next
        pushReveal(since, 3);
        // --demo stale: the build out of date, as after a change to the source (screenshots)
        const bool staleDemo = shell.options.demo == "stale" && app.doctorDone && !app.doctorCached;
        if (staleDemo && !app.doctor["build"]["built"].boolean()) // the check's answer, so every line that says so does
        {
            bool ok = false;
            app.doctor = launcher::Json::parse("{\"build\": {\"built\": true, \"current\": false}}", &ok);
        }
        // --demo ready: the disc and everything else as they are on a finished setup (screenshots: Play, with no disc to read)
        const bool readyDemo = shell.options.demo == "ready";
        const std::string next = staleDemo ? "build" : readyDemo ? "play" : app.next();
        const Rect big{left, y, phoneUpright() ? colW : px(232), px(low ? 52 : touch ? 60 : 56)};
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
        // the game's text language, one tap from Play: a button with the language's own name, a panel with the five and Automatic
        // (sheets.cpp). Beside Play when the column has the room, else under it.
        // A computer also gets "Keys" there: what F2, F5, F8 ... do in the game, in a side panel (Sheet::GameKeys).
        const int gameLang = app.gameLanguage();
        const std::string langLabel = gameLang == 0 ? tr("Game language") : gameLanguageLabel(app, gameLang);
        const std::string keysLabel = tr("Keys");
        const bool keys = sheetAvailable(Sheet::GameKeys);
        const float langOnlyW = ui::buttonWidth(langLabel, theme::icon::kGlobe), langH = px(theme::tap(40));
        const float keysW = keys ? ui::buttonWidth(keysLabel, theme::icon::kKeyboard) : 0.0f;
        std::string helpLabel = tr("Help");
        float helpW = ui::buttonWidth(helpLabel, theme::icon::kHelp);
        if (langOnlyW + (keys ? px(8) + keysW : 0.0f) + px(8) + helpW > colW) // a narrow column: the mark alone
        {
            helpLabel = "##help";
            helpW = px(theme::tap(40));
        }
        const float langW = langOnlyW + (keys ? px(8) + keysW : 0.0f) + px(8) + helpW; // the row's width
        float langExtra = 0; // the room an extra row takes when the buttons do not fit beside
        auto langButton = [&](float lx, float ly) {
            const Rect b{lx, ly, langOnlyW, langH};
            if (ui::button(langLabel, b, ButtonStyle::Secondary, theme::icon::kGlobe))
                openSheet(Sheet::GameLanguage);
            ui::tooltip(ui::id(langLabel), b, tr("The language of the game's text"));
            float next = b.right() + px(8);
            if (keys)
            {
                const Rect k{next, ly, keysW, langH};
                if (ui::button(keysLabel, k, ButtonStyle::Secondary, theme::icon::kKeyboard))
                    openSheet(Sheet::GameKeys);
                ui::tooltip(ui::id(keysLabel), k, tr("What F2, F5, F8 ... do in the game"));
                next = k.right() + px(8);
            }
            if (ui::button(helpLabel, {next, ly, helpW, langH}, ButtonStyle::Ghost, theme::icon::kHelp))
                openHelp("GETTING_STARTED.md");
        };
        const float colRight = left + colW;
        if (app.gameRunning)
        {
            playing(app, {big.x, big.y, px(300), big.h});
            stopGameButton(app, {big.x, big.y, px(300), big.h});
            below = tr("This window comes back when the game ends.");
        }
        else if (!app.doctorDone || app.doctorCached)
        {
            // the last answer is on screen; this run's check is still out: nothing to press yet
            const Rect b = fit(playL, theme::icon::kPlay);
            ui::button(playL, b, ButtonStyle::Primary, theme::icon::kPlay, false, heroSize, kFontBrand);
            ui::spinner(b.right() + px(26), b.cy(), px(8), theme::kDim, px(2));
            ui::label(kFontBody, px(theme::bodyText()), {b.right() + px(44), b.y, px(200), b.h}, theme::kDim, tr("Checking"));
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
            const bool langBesidePlay = playB.right() + px(12) + langW <= colRight;
            if (langBesidePlay)
                langButton(playB.right() + px(12), playB.y + (playB.h - langH) / 2);
            // the update says it is new with a badge; why, in its tooltip
            y += big.h + px(14);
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
            if (!langBesidePlay)
            {
                if (update.right() + px(12) + langW <= colRight)
                    langButton(update.right() + px(12), update.y + (update.h - langH) / 2);
                else
                {
                    langButton(left, update.bottom() + px(10));
                    langExtra = langH + px(10);
                }
            }
            y += px(theme::tap(40)) - big.h; // the lines under it follow the smaller button
            below = buildSummary(app);
        }
        else if (next == "play")
        {
            const Rect playB = fit(playL, theme::icon::kPlay);
            primary = ui::button(playL, playB, ButtonStyle::Primary, theme::icon::kPlay, true, heroSize, kFontBrand);
            if (primary || (platform::input.key(platform::kKeyEnter) && !ui::state.focusVisible && ui::inputAllowed()))
                play(app);
            if (playB.right() + px(12) + langW <= colRight)
                langButton(playB.right() + px(12), playB.y + (playB.h - langH) / 2);
            else
            {
                langButton(left, playB.bottom() + px(10));
                langExtra = langH + px(10);
            }
            below = launcher::caps().runsTools ? buildSummary(app) : discLine(app);
            if (!launcher::caps().runsTools) // a phone: what is worth knowing before Play (model/readiness.h)
                if (const launcher::readiness::Verdict &v = phoneReadiness(app); !v.line.empty())
                {
                    below = v.line;
                    belowColor = v.level == launcher::readiness::Level::Failed ? theme::kRed : theme::kAmber;
                }
        }
        else
        {
            const std::string contL = tr("Continue setup");
            if (ui::button(contL, fit(contL, theme::icon::kChevronRight), ButtonStyle::Primary, theme::icon::kChevronRight, true, heroSize, kFontBrand))
                openSetup(-1);
            if (next == "pack") // a phone with its disc and no usable game pack: what is wrong with it
            {
                below = launcher::pack::line(app.packStatus);
                belowColor = packStatus(app) == ui::Status::Failed ? theme::kRed : theme::kAmber;
            }
        }
        y += big.h + px(low ? 8 : 16) + langExtra;
        // (a phone held sideways: left out when it would be cut by the tabs; the disc's and the pack's cards say the same)
        if (!below.empty() && (!low || y + px(20) <= r.bottom()))
            ui::label(kFontBody, px(theme::smallText()), {left, y, colW, px(20)}, belowColor, below);
        popReveal();
        y += px(40);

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
        if (app.gameRunning)
            ui::wakeAt(std::floor(ui::state.wall) + 1.0); // the clock on the playing indicator
    }
}
