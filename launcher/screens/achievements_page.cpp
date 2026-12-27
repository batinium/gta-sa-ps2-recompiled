// The Achievements page (RetroAchievements; docs/ACHIEVEMENTS.md "The launcher's page"): the one place to switch them on and sign in,
// and the player's list. Signed out: the sign-in form. Signed in: the totals, a filter, the list (only the rows on screen are drawn),
// Refresh, a line that says how old the list is. The data is the read-only catalog (model/achievements.h): opening the page never
// starts a game session on the server. Casual only. The texts of the website (titles, descriptions) stay as they come, sanitised.
//
// THE PASSWORD: typed into a field that edits it in place (ui::FieldOptions::secret), held in memory only, handed to the module by
// signIn() (which wipes it), and wiped here on every other way out: leaving the page, Sign in pressed, Cancel, the switch off, a
// sign-out. Never in a log, a state file, a picture of the test mode (dots only) or a report.
#include "shell.h"

#include "core/i18n.h"
#include "core/png.h"
#include "model/achievements.h"
#include "model/library_preferences.h"
#include "model/system.h"
#include "ui/text_field.h"
#include "util/https.h"

#include <cmath>
#include <map>

namespace screens
{
    using namespace render;
    using core::mix;
    using core::withAlpha;
    using ui::ButtonStyle;
    namespace ach = launcher::achievements;
    using core::ach::CatalogEntry;
    using core::ach::Failure;
    using core::ach::State;

    namespace
    {
        constexpr size_t kMaxName = 64, kMaxPassword = 256;

        struct Badge
        {
            int w = 0, h = 0;
            std::vector<uint8_t> rgb;
            uint64_t id = 0;
            bool failed = false;
        };

        struct Page
        {
            std::string user;
            std::string password;
            bool reveal = false;
            bool focusUser = false, focusPassword = false; // a Tab, an Enter: the focus moves on next frame
            int filter = 0; // core::ach::Filter
            bool opened = false;
            std::string signInNote; // set when the page asked for a sign-in this frame (the field of the user stays)
            std::map<std::string, Badge> badges;
            uint64_t nextBadge = 1;
            bool askedAtOpen = false;
            bool demoShown = false;
            bool confirmReset = false;
            bool strict = false;
            std::string resetNote;
            int revealFrames = 0;
            double lastGoodAt = 0;
        };
        Page g;

        void clearPassword()
        {
            if (g.password.capacity() < kMaxPassword)
                g.password.reserve(kMaxPassword); // never grows while typing: no smaller buffer is left behind with a part of it
            ui::wipeText(g.password);
            g.reveal = false;
        }

        // "5 min ago": the age of the list in words
        std::string agoText(int64_t seconds)
        {
            if (seconds < 60)
                return tr("just now");
            if (seconds < 3600)
                return trf("{0} min ago", {std::to_string(seconds / 60)});
            if (seconds < 86400)
                return trf("{0} h ago", {std::to_string(seconds / 3600)});
            return trf("{0} days ago", {std::to_string(seconds / 86400)});
        }

        // a line of text with a link at its end, drawn as a link; true when pressed (the browser opens only then)
        bool linkLine(Rect r, float &y, const std::string &prefix, const std::string &link, const char *idLabel)
        {
            const float size = px(theme::bodyText());
            const float pw = prefix.empty() ? 0.0f : measure(kFontBody, size, prefix + " ");
            const float lw = measure(kFontBody, size, link);
            const float h = px(theme::tap(30));
            if (!prefix.empty())
                ui::label(kFontBody, size, {r.x, y, pw, h}, theme::kDim, prefix);
            const Rect hit{r.x + pw, y, std::min(lw + px(8), r.w - pw), h};
            const ui::Interaction in = ui::interact(ui::id(idLabel), hit, true);
            const Color c = in.hovered || in.held ? theme::kPinkHi : theme::kPink;
            ui::label(kFontBody, size, {hit.x, hit.y, hit.w, hit.h}, c, link);
            rect({hit.x, hit.y + h * 0.5f + size * 0.62f, std::min(lw, hit.w), std::max(1.0f, px(1))}, withAlpha(c, 0.8f));
            if (in.hovered)
                ui::setCursor(platform::Cursor::Hand);
            y += h + px(2);
            return in.clicked;
        }

        // a badge's picture: decoded once, from the PNG the module fetched (a download starts the first time it is asked for)
        const Badge *badgeFor(const std::string &url)
        {
            if (url.empty())
                return nullptr;
            Badge &b = g.badges[url];
            if (b.id)
                return b.failed ? nullptr : &b;
            const std::string bytes = ach::badgePng(url);
            if (bytes.empty())
            {
                ui::wakeAt(ui::state.wall + 0.4); // the download is on its way
                return nullptr;
            }
            std::vector<uint8_t> rgba;
            int w = 0, h = 0;
            b.id = (1ull << 62) + g.nextBadge++;
            if (!core::readPngBytes(std::vector<uint8_t>(bytes.begin(), bytes.end()), w, h, rgba) || w < 1 || h < 1 || w > 256 || h > 256)
            {
                b.failed = true;
                return nullptr;
            }
            const Color bg = theme::kSurface; // 0xAABBGGRR
            const int br = int(bg & 0xFF), bgc = int((bg >> 8) & 0xFF), bb = int((bg >> 16) & 0xFF);
            b.w = w;
            b.h = h;
            b.rgb.resize(size_t(w) * size_t(h) * 3);
            for (size_t i = 0; i < size_t(w) * size_t(h); ++i)
            {
                const int a = rgba[i * 4 + 3];
                b.rgb[i * 3 + 0] = uint8_t((rgba[i * 4 + 0] * a + br * (255 - a)) / 255);
                b.rgb[i * 3 + 1] = uint8_t((rgba[i * 4 + 1] * a + bgc * (255 - a)) / 255);
                b.rgb[i * 3 + 2] = uint8_t((rgba[i * 4 + 2] * a + bb * (255 - a)) / 255);
            }
            return &b;
        }

        bool rowVisible(Rect r)
        {
            const Rect clip = render::currentClip();
            return r.bottom() > clip.y - px(60) && r.y < clip.bottom() + px(60);
        }

        // ---- one row ----------------------------------------------------------------------------------------------
        void drawRow(Rect row, const CatalogEntry &e, bool wide)
        {
            const float pad = px(10);
            rectEx(row, withAlpha(mix(theme::kSurface, theme::kSurfaceHi, 0.4f), 0.92f), withAlpha(theme::kSurface, 0.9f), px(12), theme::ink(0.06f), ui::hairline());
            const float bs = px(wide ? 48 : 44);
            const Rect pic{row.x + pad, row.y + (row.h - bs) / 2, bs, bs};
            const Badge *b = badgeFor(e.unlocked || e.badgeLockedUrl.empty() ? e.badgeUrl : e.badgeLockedUrl);
            if (b && render::image(pic, b->id, b->w, b->h, b->rgb.data(), e.unlocked || !e.badgeLockedUrl.empty() ? 1.0f : 0.45f, px(8)))
            {
            }
            else
            {
                rect(pic, theme::ink(0.07f), px(8));
                drawIcon(kFontIcons, px(22), pic.cx(), pic.cy(), e.unlocked ? theme::kTeal : theme::kFaint, theme::icon::kTrophy);
            }
            outline(pic, e.unlocked ? withAlpha(theme::kTeal, 0.7f) : theme::ink(0.12f), px(1), px(8));

            // the points at the right
            const std::string pts = trf("{0} pts", {std::to_string(e.points)});
            const float ptsW = ui::pillWidth(pts);
            const Rect state{row.right() - pad - ptsW, row.y + px(10), ptsW, px(18)};
            ui::pill(state, pts, e.unlocked ? theme::kTeal : theme::kDim);
            const float tx = pic.right() + px(12);
            const float tw = state.x - tx - px(8);
            ui::label(kFontSemibold, px(theme::bodyText()), {tx, row.y + px(6), tw, px(24)}, e.unlocked ? theme::kText : theme::kDim, e.title);
            pushClip({tx, row.y + px(30), row.right() - pad - tx, row.h - px(34)});
            ui::paragraph(kFontBody, px(theme::smallText()), {tx, row.y + px(32), row.right() - pad - tx, 0}, theme::kFaint, e.description, 1.3f);
            popClip();
            if (e.unlocked)
            {
                const std::string t = tr("Unlocked");
                const float w = ui::pillWidth(t);
                ui::pill({row.right() - pad - w, row.y + px(32), w, px(18)}, t, theme::kTeal);
            }
        }

        // ---- the sign-in form ---------------------------------------------------------------------------------------
        void explanation(App &app, Rect r, float &y)
        {
            divider(r, y);
            eyebrowRow(r, y, tr("ABOUT ACHIEVEMENTS"));
            para(r, y, tr("Your unlocks count as casual. There is no hardcore mode."), theme::kDim, 640);
            para(r, y, tr(core::kGame.achievementsOff ? core::kGame.achievementsOff : TR_NOOP("They turn off for the session when you use cheats, the trainer, the tuning garage, a CLEO script, or a data or Lua mod that changes the game.")), theme::kDim, 640);
            para(r, y, tr("What is sent, and only to retroachievements.org: your user name and password once, to sign in; then a sign-in key (not your password), the game's version, and your unlocks. Nothing is sent while this is off."), theme::kDim, 640);
            (void)app;
            if (ui::button(tr("Privacy"), {r.x, y, ui::buttonWidth(tr("Privacy"), theme::icon::kHelp), px(theme::tap(34))}, ButtonStyle::Ghost, theme::icon::kHelp))
                openHelp("docs/PRIVACY.md");
            y += px(theme::tap(34) + 6);
        }

        void signInForm(App &app, Rect r, float &y, const ach::View &v)
        {
            const bool again = v.state == State::SignInAgain;
            const float fieldH = px(theme::minTap() > 40 ? theme::minTap() : 44);
            para(r, y, again ? tr("Your sign-in has run out. Enter your password to sign in again.") : tr("Sign in with your RetroAchievements account."), theme::kText, 640);
            const bool library = shell.sheetShown == Sheet::LibraryAccount;
            if (library)
                para(r, y, tr("Enabled games will use this account automatically, including games with achievements on by default. Existing accounts stay separate."), theme::kDim, 640);
            const float fw = std::min(r.w, px(420));
            ui::FieldOptions userOpt;
            userOpt.kind = platform::TextKind::UserName;
            const Rect userR{r.x, y, fw, fieldH};
            if (g.focusUser)
            {
                ui::focusField("#ach-user");
                g.focusUser = false;
                g.revealFrames = 40;
            }
            const ui::FieldEvent ue = ui::textFieldEx("#ach-user", userR, g.user, tr("User name"), kMaxName, userOpt);
            if (ue == ui::FieldEvent::Enter || ue == ui::FieldEvent::Tab)
            {
                g.focusPassword = true; // Tab and Enter both go on to the password
            }
            y += fieldH + px(8);

            const std::string showLabel = g.reveal ? tr("Hide") : tr("Show");
            const float showW = ui::buttonWidth(showLabel, 0) + px(4);
            ui::FieldOptions pwOpt;
            pwOpt.kind = g.reveal ? platform::TextKind::PasswordVisible : platform::TextKind::Password;
            pwOpt.secret = true;
            pwOpt.reveal = g.reveal;
            pwOpt.rightRoom = showW + px(6);
            const Rect pwR{r.x, y, fw, fieldH};
            if (g.password.capacity() < kMaxPassword)
                g.password.reserve(kMaxPassword);
            if (g.focusPassword)
            {
                ui::focusField("#ach-pass");
                g.focusPassword = false;
                g.revealFrames = 40;
            }
            const ui::FieldEvent pe = ui::textFieldEx("#ach-pass", pwR, g.password, tr("Password"), kMaxPassword, pwOpt);
            if (ui::button(showLabel + "##achshow", {pwR.right() - showW - px(4), pwR.y + px(4), showW, pwR.h - px(8)}, ButtonStyle::Ghost, 0, true))
                g.reveal = !g.reveal;
            if (pe == ui::FieldEvent::Tab)
                g.focusUser = true;
            const bool ready = !g.user.empty() && !g.password.empty();
            // a phone: the focused field stays in view above the keyboard
            if (g.revealFrames > 0 || layout.keyboard > px(1))
            {
                const ui::Id scroll = ui::id("#sheet-scroll", int(shell.sheetShown));
                if (ui::fieldFocused("#ach-user"))
                    ui::scrollIntoView(scroll, userR.y, userR.bottom() + px(8));
                else if (ui::fieldFocused("#ach-pass"))
                    ui::scrollIntoView(scroll, pwR.y, pwR.bottom() + px(8) + fieldH);
                if (g.revealFrames > 0)
                    --g.revealFrames;
            }
            y += fieldH + px(10);

            const std::string go = library ? tr("Sign in for all games") : tr("Sign in");
            bool submit = pe == ui::FieldEvent::Enter && ready;
            if (ui::button(go, {r.x, y, std::min(r.w, std::max(ui::buttonWidth(go, theme::icon::kCheck), px(130))), px(theme::tap(40))}, ButtonStyle::Primary, theme::icon::kCheck, ready))
                submit = true;
            y += px(theme::tap(40) + 6);
            if (submit)
            {
                ui::clearFieldFocus();
                std::string pw;
                pw.reserve(kMaxPassword);
                pw.swap(g.password); // the buffer moves, no copy is made; the module wipes it
                ach::startSignIn(g.user, pw, library);
                sa_https::wipe(pw);
                clearPassword();
            }
            // a failure, in words, from the module
            if (v.failure != Failure::None)
            {
                const std::string msg = ach::failureLine(v.failure);
                const float h = ui::paragraphHeight(kFontBody, px(theme::bodyText()), r.w, msg);
                para(r, y, msg, theme::kAmber, 640);
                (void)h;
            }
            if (linkLine(r, y, tr("No account?"), "retroachievements.org", "#ach-signup"))
                launcher::openUrl("https://retroachievements.org");
            (void)app;
        }

        void signedInHeader(Rect r, float &y, const ach::View &v)
        {
            const float bh = px(theme::tap(30));
            if (v.shared && shell.sheetShown == Sheet::LibraryAccount)
                para(r, y, tr("Signing out here signs out all games using this DiscTailor account."), theme::kDim, 640);
            const std::string who = v.points ? trf("{0}, {1} points", {v.user, std::to_string(v.points)}) : v.user;
            ui::label(kFontSemibold, px(theme::bodyText() + 2), {r.x, y, r.w, bh}, theme::kText, who);
            y += bh + px(2);
        }
    }

    // the start, and another title's tab: the account and the list of that title's own folder; nothing of the last one's stays
    void achievementsTitle(App &app, bool library)
    {
        if (!launcher::caps().hasAchievements)
            return;
        const auto home = library ? launcher::library::preferencesRoot() :
                          core::openTitle().achievementsHash ? app.savesFolder() : core::kGame.playsInData ? app.playFolder() : app.build;
        if ((library && home.empty()) || !ach::init(home / "achievements", library))
            return;
        clearPassword();
        if (ui::fieldFocused("#ach-pass") || ui::fieldFocused("#ach-user"))
            ui::clearFieldFocus();
        const bool demo = g.demoShown;
        const uint64_t nextBadge = g.nextBadge; // a picture's number is never used twice
        g = Page();
        g.demoShown = demo, g.nextBadge = nextBadge;
    }

    // the page is left: nothing of the password stays (called every frame from the screens' frame)
    void achievementsLeft()
    {
        if (shell.sheet != Sheet::Achievements && shell.sheet != Sheet::LibraryAccount)
        {
            if (!g.password.empty() || g.reveal)
                clearPassword();
            g.opened = false;
            g.confirmReset = false;
            g.revealFrames = 0;
            if (ui::fieldFocused("#ach-pass") || ui::fieldFocused("#ach-user"))
                ui::clearFieldFocus();
        }
    }

    // the on / off row (the page's and Settings' are one switch): turning it off drops a typed password
    void switchRow(Rect r, float &y, const char *id, const std::string &label, render::Font font, float tapDp, const ach::View &v)
    {
        bool on = v.enabled;
        const Rect line{r.x, y, r.w, px(theme::tap(tapDp))};
        ui::label(font, px(theme::bodyText()), {line.x, line.y, line.w - px(60), line.h}, theme::kText, label);
        if (ui::toggle(id, {line.right() - px(44), line.y, px(44), line.h}, on, v.ready))
        {
            if (!on)
                clearPassword();
            ach::setSwitch(on);
        }
        y += line.h + px(5);
    }

    // one button on its own line at the left; the cursor moves below it
    bool actionButton(Rect r, float &y, const std::string &label, char32_t icon, ButtonStyle style)
    {
        const bool hit = ui::button(label, {r.x, y, ui::buttonWidth(label, icon), px(theme::tap(36))}, style, icon);
        y += px(theme::tap(36) + 8);
        return hit;
    }

    void achievementsDemo(const std::string &which) { ach::showDemo(which); g.demoShown = true; if (which.find("filter") != std::string::npos) g.filter = 1; }

    float drawLibraryAccount(App &app, Rect r)
    {
        float y = r.y;
        const auto v = ach::accountView();
        if (!v.ready || v.state == State::SigningIn)
        {
            busyLine(r, y, v.ready ? tr("Signing in...") : tr("Starting..."));
            y += px(34);
            if (v.ready && actionButton(r, y, tr("Cancel"), theme::icon::kCancel, ButtonStyle::Secondary))
                ach::cancelSignIn();
            ui::wakeAt(ui::state.wall + .2);
        }
        else if (v.state == State::SignedIn && v.shared)
        {
            signedInHeader(r, y, v);
            if (actionButton(r, y, tr("Sign out"), theme::icon::kCancel, ButtonStyle::Secondary) && !ach::forgetSignIn())
                toast(tr("Couldn't save the choice."), theme::kRed);
        }
        else if (v.canShare && v.enabled)
        {
            signInForm(app, r, y, v);
            if (v.shared && v.state == State::SignInAgain &&
                actionButton(r, y, tr("Sign out"), theme::icon::kCancel, ButtonStyle::Ghost))
            {
                clearPassword();
                if (!ach::forgetSignIn())
                    toast(tr("Couldn't save the choice."), theme::kRed);
            }
            divider(r, y);
            para(r, y, tr("Open a game's achievements to enable tracking or view its unlocks."), theme::kDim, 640);
        }
        else
            para(r, y, tr("Shared sign-in is unavailable on this device."), theme::kDim);
        return y;
    }

    float drawAchievementsBody(App &app, Rect r)
    {
        float y = r.y;
        const ach::View v = ach::accountView();
        if (!g.opened)
        {
            g.opened = true;
            g.strict = ach::strictSelected();
            g.askedAtOpen = false;
        }
        // the switch (one state, also in Settings)
        switchRow(r, y, "#ach-switch", tr("Achievements"), kFontSemibold, 34, v);
        if (!v.ready)
        {
            busyLine(r, y, tr("Starting..."));
            return y + px(30);
        }
        // Eligibility is local to this title. RetroAchievements remains in casual mode.
        if (optionRow(r, y, "#ach-strict", tr("Strict local eligibility"), g.strict))
        {
            if (ach::setStrict(g.strict))
                g.resetNote = tr("Restart the game to apply this choice.");
            else
            {
                g.strict = ach::strictSelected();
                g.resetNote = tr("Couldn't save the choice.");
            }
        }
        para(r, y, tr("Strict eligibility pauses achievements after gameplay changes. Casual eligibility allows them. Changes apply after restarting the game."), theme::kFaint);
        if (actionButton(r, y, tr("Reset local progress"), theme::icon::kRefresh, ButtonStyle::Ghost))
            g.confirmReset = true;
        if (g.confirmReset)
        {
            para(r, y, tr("Close the game first. This backs up and clears the local progress cache and any unsent unlocks. Your account stays unchanged."), theme::kAmber);
            if (!app.gameRunning && !ach::isBusy() &&
                actionButton(r, y, tr("Back up and clear"), theme::icon::kSave, ButtonStyle::Secondary))
            {
                std::filesystem::path backup;
                std::string error;
                g.resetNote = ach::clearLocalProgress(backup, error)
                    ? trf("Local progress backed up to {0}. Restart the launcher to refresh.", {launcher::pathText(backup)})
                    : error;
                g.confirmReset = false;
            }
            if (actionButton(r, y, tr("Cancel"), theme::icon::kCancel, ButtonStyle::Ghost))
                g.confirmReset = false;
        }
        if (!g.resetNote.empty())
            para(r, y, g.resetNote, theme::kDim);
        const uint32_t gameId = ach::catalogList().gameId;
        if (gameId && actionButton(r, y, tr("Open RetroAchievements game page"), theme::icon::kOpen, ButtonStyle::Ghost))
            launcher::openUrl("https://retroachievements.org/game/" + std::to_string(gameId));
        if (gameId)
            para(r, y, tr("Account unlocks can be reset on the RetroAchievements website. Local clearing does not change your account."), theme::kFaint);
        if (!v.enabled || v.state == State::Off)
        {
            para(r, y, tr("Unlock achievements in the game and keep them on your RetroAchievements account."), theme::kDim, 640);
            explanation(app, r, y);
            return y;
        }

        if (v.state == State::SignedOut || v.state == State::SignInAgain)
        {
            if (v.canShare && (v.state == State::SignedOut || v.shared))
            {
                if (actionButton(r, y, tr("RetroAchievements account"), theme::icon::kTrophy, ButtonStyle::Primary))
                    openSheet(Sheet::LibraryAccount);
            }
            else
                signInForm(app, r, y, v); // standalone apps and renewal of an existing per-title account
            explanation(app, r, y);
            return y;
        }
        if (v.state == State::SigningIn)
        {
            busyLine(r, y, tr("Signing in..."));
            y += px(34);
            if (actionButton(r, y, tr("Cancel"), theme::icon::kCancel, ButtonStyle::Secondary))
                ach::cancelSignIn();
            ui::wakeAt(ui::state.wall + 0.2);
            return y;
        }

        // ---- signed in --------------------------------------------------------------------------------------------
        signedInHeader(r, y, v);
        // a refresh on opening (not more often than every few minutes: the module decides)
        if (!g.askedAtOpen)
        {
            g.askedAtOpen = true;
            ach::refreshList();
        }
        const core::ach::CatalogData &list = ach::catalogList();
        const bool narrow = r.w < px(520);
        if (list.valid)
        {
            const core::ach::CatalogTotals &t = list.totals;
            const std::string header =
                trf("{0} of {1} unlocked, {2} of {3} points, casual", { // = core::ach::kHeaderFormat (the extractor needs the literal here)
                    std::to_string(t.unlocked), std::to_string(t.total), std::to_string(t.points), std::to_string(t.pointsTotal)});
            const float hh = ui::paragraphHeight(kFontSemibold, px(theme::bodyText()), r.w, header);
            ui::paragraph(kFontSemibold, px(theme::bodyText()), {r.x, y, r.w, 0}, theme::kText, header, 1.25f);
            y += hh + px(8);
        }
        // the filter, then the buttons: Refresh, Start the game, Sign out
        {
            const std::vector<std::string> options = {tr("All"), tr("Locked"), tr("Unlocked")};
            ui::segmented("#ach-filter", {r.x, y, std::min(r.w, px(narrow ? 320 : 360)), px(theme::tap(36))}, options, g.filter);
            y += px(theme::tap(36) + 8);
            const std::string refresh = tr("Refresh"), playLabel = tr("Start the game"),
                              out = v.shared ? tr("RetroAchievements account") : tr("Sign out");
            std::vector<Rect> rects;
            const float h = flowRects({ui::buttonWidth(refresh, theme::icon::kRefresh), ui::buttonWidth(playLabel, theme::icon::kPlay), ui::buttonWidth(out)},
                                      r.x, y, r.w, px(theme::tap(36)), &rects);
            if (ui::button(refresh, rects[0], ButtonStyle::Secondary, theme::icon::kRefresh, !v.refreshing))
                ach::refreshList();
            if (ui::button(playLabel, rects[1], ButtonStyle::Primary, theme::icon::kPlay, canPlay(app)))
                play(app);
            if (ui::button(out, rects[2], ButtonStyle::Ghost))
            {
                clearPassword();
                if (v.shared)
                    openSheet(Sheet::LibraryAccount);
                else if (!ach::forgetSignIn())
                    toast(tr("Couldn't save the choice."), theme::kRed);
            }
            y += h + px(6);
        }
        // the state line
        {
            std::string line;
            Color color = theme::kFaint;
            const Failure f = ach::listFailure();
            if (v.refreshing)
                line = tr("Updating...");
            else if (f == Failure::NoNetwork)
                line = list.valid ? trf("Offline. Showing the list from {0}.", {agoText(ach::clockNow() - list.fetchedAt)}) : tr("Offline. The list is not on this device yet.");
            else if (f != Failure::None)
            {
                line = ach::failureLine(f);
                color = theme::kAmber;
            }
            else if (list.valid)
                line = trf("Last updated {0}.", {agoText(ach::clockNow() - list.fetchedAt)});
            else
                line = tr("The list comes from RetroAchievements when you open this page.");
            if (const uint32_t n = ach::unsentCount(); n > 0 && !v.refreshing)
                line += " " + trn("{0} unlock is waiting to be sent.", "{0} unlocks are waiting to be sent.", long(n));
            if (v.refreshing)
            {
                busyLine(r, y, line);
                ui::wakeAt(ui::state.wall + 0.2);
            }
            else
                ui::label(kFontBody, px(theme::smallText()), {r.x, y, r.w, px(22)}, color, line);
            y += px(28);
        }
        // the list: only the rows on screen are drawn
        if (list.valid)
        {
            const bool wide = r.w >= px(520);
            const float rowH = px(wide ? 72 : 92), gap = px(6);
            int shown = 0;
            for (const CatalogEntry &e : list.entries)
            {
                if (!core::ach::passes(e, core::ach::Filter(g.filter)))
                    continue;
                const Rect row{r.x, y + float(shown) * (rowH + gap), r.w, rowH};
                ++shown;
                if (rowVisible(row))
                    drawRow(row, e, wide);
            }
            y += float(shown) * (rowH + gap);
            if (shown == 0)
            {
                para(r, y, g.filter == 1 ? tr("Nothing locked: everything is unlocked.") : g.filter == 2 ? tr("Nothing unlocked yet.") : tr("No achievements to show."), theme::kDim);
            }
        }
        explanation(app, r, y);
        return y;
    }

    // Home's one quiet line: signed in, or the sign-in has run out; nothing when it is off or signed out. Returns the height it took (0: none).
    float achievementsHomeLine(Rect r)
    {
        const ach::View v = ach::accountView();
        if (!v.ready || !v.enabled)
            return 0;
        std::string text;
        Color color = theme::kFaint;
        if (v.state == State::SignedIn)
            text = trf("Achievements: signed in as {0}", {v.user});
        else if (v.state == State::SignInAgain)
        {
            text = tr("Achievements: sign in again");
            color = theme::kAmber;
        }
        else
            return 0;
        const float h = px(24);
        const ui::Interaction in = ui::interact(ui::id("#home-ach"), {r.x, r.y, r.w, h}, true);
        ui::label(kFontBody, px(theme::smallText()), {r.x, r.y, r.w, h}, in.hovered ? theme::kText : color, text);
        if (in.hovered)
            ui::setCursor(platform::Cursor::Hand);
        if (in.clicked)
            openSheet(Sheet::Achievements);
        return h;
    }

    // Settings: the switch and a way to the page (one form, not two)
    void drawAchievementsSettings(App &app, Rect r, float &y)
    {
        (void)app;
        const ach::View v = ach::accountView();
        eyebrowRow(r, y, tr("ACHIEVEMENTS"));
        switchRow(r, y, "#ach-set-switch", tr("RetroAchievements"), kFontBody, 30, v);
        std::string detail = tr("Off: nothing is sent.");
        if (v.enabled)
            detail = v.state == State::SignedIn ? trf("Signed in as {0}.", {v.user}) : v.state == State::SignInAgain ? tr("Your sign-in has run out.") : tr("Not signed in.");
        para(r, y, detail, theme::kFaint);
        if (actionButton(r, y, tr("Open Achievements"), theme::icon::kTrophy, ButtonStyle::Ghost))
            openSheet(Sheet::Achievements);
    }
}
