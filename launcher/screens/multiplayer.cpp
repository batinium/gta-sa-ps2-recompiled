// The Multiplayer panel (docs/LAUNCHER.md "Multiplayer"), opened by the button beside Play. One question at a time: host or join;
// a host then says where the friends are (the same network, or the internet: only with a meeting point, net/meet_address.h) and gets the
// one thing to send them. What else can be chosen is folded away. It only starts the game, with the orders of model/netplay.h;
// hosting, joining and every rule are the game's (docs/MULTIPLAYER.md).
// Addresses are private: they are drawn here and go into the invite the player copies, never into a log. A picture made without a
// window (--screenshot) has made-up ones.
#include "shell.h"

#include "core/i18n.h"
#include "model/netplay.h"
#include "model/process.h"
#include "model/system.h"
#include "model/text_share.h"
#include "net/firewall.h"
#include "net/protocol.h"
#include "net/reach.h"
#include "platform/platform.h"
#include "ui/text_field.h"
#include "util/env.h"

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <cmath>
#include <fstream>
#include <memory>

namespace screens
{
    using namespace render;
    using core::mix;
    using core::withAlpha;
    using ui::ButtonStyle;
    namespace np = launcher::netplay;

    namespace
    {
        enum class Part
        {
            Start, // host or join?
            Where, // host: where are the friends? Only with a meeting point
            Agree, // once, before the first game over the internet
            Host,
            Join,
        };

        struct Page
        {
            std::string title; // whose page this is (App::gameId): another title's tab starts it anew
            Part part = Part::Start;
            bool agreeToJoin = false;    // Agree was reached by joining, not by hosting
            bool more = false, trouble = false; // the two folds
            bool reveal = false;         // a fold was just opened: it scrolls into sight
            bool typing = false;         // a text field has the focus (Escape leaves it first)
            // host
            int players = sa_net::kUsualPlayers;
            std::string code; // "": asked for none (sa.ini net.code = off)
            int64_t codeMade = 0;
            double renewedAt = -100; // the code ran out while the page was open
            bool online = false, explained = false, chosen = false; // App::NetChoice
            std::vector<sa_net::Address> own;
            double ownAt = -100;
            std::unique_ptr<launcher::Process> question; // Windows' firewall question is open (askWindowsFirst); leaving the page drops it
            double askedAt = 0;
            bool low = false;       // a low window: what is on top is drawn tighter
            bool noticed = false;   // the join page has shown its notice about addresses
            float viewH = 0; // what scrolls: the height of its view
            // join
            std::string field;
            sa_net::Invite invite;
            bool understood = false, pasted = false;
            bool lastTime = false;   // the friend of last time, filled in by itself
            const core::Title *other = nullptr; // [stories] the invite is for this title of the launcher, not the open one
            std::string otherText;              // ... and this is it, taken again when that one is opened
            bool openOther = false;             // pressed: once the page is drawn
            std::string loose;       // a code for a game in the same network, without its address: the list below has it
            // a game chosen in the list: its address is the invite's then, only its code is asked
            bool picked = false;
            sa_net::FoundGame game;
            std::string code2; // what is typed as its code
            np::Search demo;   // pictures
        } g;

        sa_net::ReachCheck mpReach; // "Check connection"

        bool offscreen() { return shell.options.screenshot; }
        bool internetPlay() { return !sa_net::meetAddress().empty(); } // without a meeting point nothing here speaks of it

        void readOwn()
        {
            g.ownAt = ui::state.wall;
            g.own = offscreen() ? std::vector<sa_net::Address>{{0xC0A80114u, sa_net::kDefaultPort}, {0x64656667u, sa_net::kDefaultPort}} // 192.168.1.20, 100.101.102.103
                                : np::inviteAddresses();
        }

        std::string mpOwnVersion(const App &app)
        {
            const std::string v = app.installedVersionText();
            return v.substr(0, v.find(' '));
        }

        std::string invite(const App &app)
        {
            sa_net::Invite i{g.own, g.code, mpOwnVersion(app)};
            i.game = core::netGameName();
            return sa_net::inviteText(i);
        }

        bool sameNetworkGame(const sa_net::FoundGame &f) { return f.sameVersion && f.players < f.maxPlayers; }

        // A pasted or typed text: what is in it. An invite is shown short in the one-line field, its version is kept beside it.
        void takeInvite(const std::string &text)
        {
            mpReach.stop(); // its answer was another address's
            g.picked = g.lastTime = false;
            g.loose.clear();
            if ((g.other = np::otherTitleIn(text))) // nothing of it is used here: the two never meet
            {
                g.otherText = text;
                g.understood = false, g.invite = {}, g.field.clear();
                return;
            }
            const std::string kept = g.understood && text == np::shortText(g.invite) ? g.invite.version : std::string();
            g.understood = np::understand(text, g.invite);
            if (const std::string code = np::codeAlone(text); !g.understood && !code.empty())
                g.understood = true, g.invite = {{}, code, {}};
            else if (!g.understood && std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isalnum(c) || c == '-' || c == ' '; }))
                if (const std::string loose = sa_net::cleanCode(text); loose.size() == 8 || loose.size() == sa_net::kOpenCodeLetters)
                    g.loose = loose; // (not `near`: a macro of windows.h)
            if (g.understood && !g.invite.version.empty())
                g.field = np::shortText(g.invite);
            else
                g.field = text;
            if (g.invite.version.empty())
                g.invite.version = kept;
        }

        int64_t codeClock()
        {
            const double later = offscreen() ? std::atof(sa_env::strOr("SA_LAUNCHER_TEST_LATER").c_str()) : 0; // a check: from that second on it is two hours later
            return int64_t(std::time(nullptr)) + (later > 0 && ui::state.wall >= later ? 2 * 3600 : 0);
        }
        void renewCode(App &app)
        {
            g.code = g.online ? sa_net::freshCode(sa_net::kOpenCodeLetters) : sa_net::freshCode();
            g.codeMade = codeClock();
            app.setGameKeys({{"net.code", g.code}, {"net.codetime", std::to_string(g.codeMade)}});
        }
        // A code for the internet lasts an hour. The launcher may stay open for longer: what it shows is what the game gets
        void codeOfThisHour(App &app)
        {
            if (!g.online || app.gameRunning || app.keepSettings || sa_net::codeSecondsLeft(g.codeMade, codeClock()))
                return;
            renewCode(app);
            g.renewedAt = ui::state.wall;
            toast(tr("The code is a new one now. Send it to your friends."));
        }

        void chooseOnline(App &app, bool on)
        {
            g.online = on, g.chosen = true;
            app.setGameKeys({{"net.who", on ? "code" : "near"}});
            // a short code, or none, is not for the internet; a long one in the same network would be looked up there by whoever types it
            if (on ? g.code.size() < sa_net::kOpenCodeLetters : g.code.size() == sa_net::kOpenCodeLetters)
                renewCode(app);
        }

        void goTo(Part part)
        {
            g.part = part;
            g.more = g.trouble = false;
            g.question.reset();
            ui::clearFieldFocus();
        }
        // Host: where the friends are is asked once and kept; "Change" asks again
        void goHost()
        {
            if (!internetPlay())
                g.online = false, goTo(Part::Host);
            else if (!g.chosen)
                goTo(Part::Where);
            else if (g.online && !g.explained)
                g.agreeToJoin = false, goTo(Part::Agree);
            else
                goTo(Part::Host);
        }

        void startWith(App &app, np::Start how)
        {
            how.withoutMods = app.settings.mpWithoutMods;
            how.freeRoam = !app.settings.mpOwnSave;
            play(app, &how);
            if (app.gameRunning)
                shell.sheet = Sheet::None;
        }

        void mpCopyInvite(const std::string &text)
        {
            bool ok = true;
            if (const std::string to = sa_env::strOr("SA_LAUNCHER_TEST_COPY"); !to.empty()) // a check: the real clipboard stays as it is
                ok = bool(std::ofstream(to, std::ios::binary) << text);
            else if (!offscreen())
                ok = launcher::copyText(text);
            toast(ok ? g.online ? tr("Code copied. Send it to your friends.") : tr("Invite copied. Send it to your friends.") : tr("Couldn't reach the clipboard."), ok ? 0 : theme::kAmber);
        }

        // a point and one line, for what has to be known before starting
        void bulletLine(Rect r, float &y, std::string_view text)
        {
            const float s = px(theme::smallText());
            circle(r.x + px(3), y + s * 0.72f, px(2), theme::kDim);
            y += ui::paragraph(kFontBody, s, {r.x + px(16), y, r.w - px(16), 0}, theme::kDim, text) + px(5);
        }

        // an icon and a text beside it
        void iconLine(Rect in, float &y, Color color, char32_t icon, std::string_view text, float gap)
        {
            const float s = px(theme::bodyText());
            drawIcon(kFontIcons, s, in.x + s * 0.6f, y + s * 0.75f, color, icon);
            para({in.x + s + px(10), y, in.w - s - px(10), 0}, y, text, color == theme::kTeal ? theme::kText : color, 0, gap);
        }

        sa_net::Firewall gameFirewall(const App &app)
        {
            if (const int test = sa_env::intOr("SA_LAUNCHER_TEST_FIREWALL", 0); test && offscreen()) // a check, a picture
                return static_cast<sa_net::Firewall>(test);
            return sa_net::firewallNow(launcher::pathText(app.gameBuild() / app.gameExe()), sa_net::kDefaultPort);
        }

        // Windows asks about the game when the game listens, which is behind its full screen and after loading. So, once, the game's program is started
        // for this question alone (net/firewall.h askFirewall) and the game after it. False: nothing to ask, or it does not work; the game starts as ever.
        // Windows only (the others report Unknown, never NotAsked); SA_ASK_FIREWALL=0 switches it off.
        bool askWindowsFirst(App &app)
        {
            if (!sa_env::defaultOn("SA_ASK_FIREWALL"))
                return false;
            const std::string exe = launcher::pathText(app.gameBuild() / app.gameExe());
            if (!launcher::caps().spawnsGame || app.gameRunning || !app.disc.ok || app.settings.askedFirewall == exe || gameFirewall(app) != sa_net::Firewall::NotAsked)
                return false;
            app.settings.askedFirewall = exe;
            app.saveSettings();
            launcher::Process::Options options;
            options.cwd = app.gameBuild();
            std::string error;
            g.question = std::make_unique<launcher::Process>();
            g.askedAt = ui::state.wall;
            if (!g.question->start({exe, sa_net::kAskFirewallArg}, options, error))
                g.question.reset();
            return g.question != nullptr;
        }
        // the question is answered, or nobody has for a while
        bool questionOver()
        {
            if (!g.question)
                return false;
            ui::wakeAt(ui::state.wall + 0.25);
            return !g.question->running() || ui::state.wall - g.askedAt > sa_net::kAskFirewallMs / 1000.0 + 5;
        }

        // Windows can say whether its firewall lets friends in to the game. The other systems ask when the game starts: one line.
        void hostPermission(App &app, Rect in, float &y)
        {
            const sa_net::Firewall f = gameFirewall(app);
            if (f == sa_net::Firewall::Blocked || f == sa_net::Firewall::Partly)
            {
                iconLine(in, y, theme::kAmber, theme::icon::kWarning,
                         tr("Windows' firewall blocks the game, so friends cannot reach you. Find the game in the list there and tick it for private and public networks."), 8);
                const std::string open = tr("Open Windows' firewall page");
                if (ui::button(open, {in.x, y, std::min(in.w, ui::buttonWidth(open)), px(theme::tap(34))}, ButtonStyle::Secondary) && !offscreen())
                    sa_net::openFirewallPage();
                y += px(theme::tap(34) + 14);
            }
#if defined(_WIN32) || defined(__APPLE__)
            else if (f != sa_net::Firewall::Open)
                para(in, y, tr("If your device asks whether to allow the game in your network, say yes. Friends cannot join without it."), theme::kDim);
#endif
        }

        // ---- the panel's parts ---------------------------------------------------------------------------------------

        // an icon on a round tint, as the steps' numbers have elsewhere
        void roundIcon(float x, float y, float d, char32_t icon)
        {
            circle(x + d * 0.5f, y + d * 0.5f, d * 0.5f, withAlpha(theme::kPink, 0.16f));
            drawIcon(kFontIcons, d * 0.5f, x + d * 0.5f, y + d * 0.5f, theme::kPink, icon);
        }

        struct Answer
        {
            std::string title, detail;
            char32_t icon;
        };
        // The answers to a question, each a large button: under each other, side by side where there is room. The one pressed, or -1
        int answers(Rect r, float &y, const std::vector<Answer> &list)
        {
            const bool wide = r.w >= px(600);
            const float gap = px(12), pad = px(16), d = px(40), arrow = px(24);
            const float w = wide ? (r.w - gap * float(list.size() - 1)) / float(list.size()) : r.w;
            const float textW = w - pad * 2 - d - px(14) - arrow;
            const float size = px(theme::bodyText()), head = px(theme::type(theme::kHeading));
            const auto textH = [&](const Answer &a) { return ui::paragraphHeight(kFontSemibold, head, textW, a.title, 1.3f) + px(4) + ui::paragraphHeight(kFontBody, size, textW, a.detail); };
            float tall = 0;
            for (const Answer &a : list)
                tall = std::max(tall, std::max(d, textH(a)) + pad * 2);
            int pressed = -1;
            for (size_t i = 0; i < list.size(); ++i)
            {
                const Answer &a = list[i];
                const Rect box{r.x + (wide ? (w + gap) * float(i) : 0), y + (wide ? 0 : (tall + gap) * float(i)), w, tall};
                const ui::Interaction in = ui::interact(ui::id(a.title), box, true);
                rectEx(box, mix(theme::kSurface, theme::kSurfaceHi, in.w->hover), theme::kSurface, px(theme::kRadius),
                       mix(theme::ink(0.10f), withAlpha(theme::kPink, 0.6f), std::max(in.w->hover, in.w->focus)), ui::hairline());
                if (in.w->focus > 0.01f) // (reached with keys or a controller)
                    outline(box.inset(-px(2)), withAlpha(theme::kPink, 0.8f * in.w->focus), px(2), px(theme::kRadius + 2));
                const float th = textH(a), tx = box.x + pad + d + px(14);
                roundIcon(box.x + pad, box.cy() - d * 0.5f, d, a.icon);
                float ty = box.cy() - th * 0.5f;
                ty += ui::paragraph(kFontSemibold, head, {tx, ty, textW, 0}, theme::kText, a.title, 1.3f) + px(4);
                ui::paragraph(kFontBody, size, {tx, ty, textW, 0}, theme::kDim, a.detail);
                drawIcon(kFontIcons, px(14), box.right() - pad, box.cy(), mix(theme::kDim, theme::kText, in.w->hover), theme::icon::kChevronRight);
                if (in.clicked)
                    pressed = int(i);
            }
            y += wide ? tall : (tall + gap) * float(list.size()) - gap;
            return pressed;
        }

        bool shortPhoneView() { return theme::touchFirst && g.viewH < px(330); }

        // the way back and the page's name
        void pageHead(Rect r, float &y, const std::string &title)
        {
            const float bh = px(theme::tap(32)), size = px(theme::type(theme::kHeading));
            const bool back = g.part != Part::Start;
            const float x = r.x + (back ? px(theme::touchFirst ? 46 : 38) : 0);
            if (back && ui::iconButton("#mp-back", theme::icon::kBack, {r.x - px(theme::touchFirst ? 12 : 8), y, bh, bh}, tr("Back")))
                multiplayerBack();
            const float h = ui::paragraphHeight(kFontSemibold, size, r.right() - x, title, 1.3f);
            const float row = back ? std::max(bh, h) : h;
            ui::paragraph(kFontSemibold, size, {x, y + (row - h) * 0.5f, r.right() - x, 0}, theme::kText, title, 1.3f);
            y += row + px(shortPhoneView() ? 6 : 14);
        }

        // a group's name with its icon
        void groupHead(Rect r, float &y, char32_t icon, const std::string &title)
        {
            const float s = px(theme::bodyText());
            drawIcon(kFontIcons, s * 1.1f, r.x + s * 0.6f, y + s * 0.72f, theme::kPink, icon);
            y += ui::paragraph(kFontSemibold, s, {r.x + s + px(10), y, r.w - s - px(10), 0}, theme::kText, title) + px(8);
        }

        // what a page folds away: its name, what is set in it, and an arrow. True: it is open
        bool folded(Rect r, float &y, const char *id, const std::string &title, const std::string &now, bool &open)
        {
            const float textW = r.w - px(34), s = px(theme::bodyText()), small = px(theme::smallText());
            const float h1 = ui::paragraphHeight(kFontSemibold, s, textW, title), h2 = open ? 0 : ui::paragraphHeight(kFontBody, small, textW, now);
            const float h = std::max(px(theme::tap(40)), h1 + h2 + px(14));
            rect({r.x, y, r.w, ui::hairline()}, theme::ink(0.08f));
            if (ui::foldRow(id, {r.x - px(8), y + px(2), r.w + px(16), h - px(4)}, r.right() - px(10), open))
                open = !open, g.reveal = open;
            float ty = y + (h - h1 - h2) * 0.5f;
            ty += ui::paragraph(kFontSemibold, s, {r.x, ty, textW, 0}, theme::kText, title);
            if (h2 > 0)
                ui::paragraph(kFontBody, small, {r.x, ty, textW, 0}, theme::kDim, now);
            y += h;
            if (open)
                y += px(6);
            return open;
        }

        // the end of an opened fold that began at `top`
        void foldShown(float top, float y)
        {
            if (!g.reveal)
                return;
            g.reveal = false;
            ui::scrollIntoView(ui::id("#mp-scroll", int(g.part)), top, std::min(y, top + g.viewH));
        }

        struct Footer
        {
            bool shown = false; // an answer's page has none: the answers are its buttons
            std::string label, note;
            bool enabled = true;
            char32_t icon = theme::icon::kPlay;
        };
        // the page's one main button and what happens then, always in sight. True: pressed
        bool mainButton(Rect r, const Footer &f)
        {
            float y = r.y;
            const bool pressed = ui::button(f.label + "##mp-main", {r.x, y, r.w, px(theme::tap(44))}, ButtonStyle::Primary, f.icon, f.enabled);
            y += px(theme::tap(44) + 8);
            ui::paragraph(kFontBody, px(theme::smallText()), {r.x, y, r.w, 0}, theme::kDim, f.note, 1.35f);
            return pressed;
        }
        float footerHeight(float w, const Footer &f) { return px(theme::tap(44) + 8) + ui::paragraphHeight(kFontBody, px(theme::smallText()), w, f.note, 1.35f); }

        // ---- the folds ------------------------------------------------------------------------------------------------

        std::string worldName(const App &app) { return app.settings.mpOwnSave || !core::kGame.gamePages ? tr("My story save") : tr("Free roam"); }

        // Free roam or the own save: each player's choice, the two can be mixed in one game
        void worldChoice(App &app, Rect r, float &y)
        {
            int pick = app.settings.mpOwnSave ? 1 : 0;
            if (ui::segmented("#mp-world", {r.x, y, r.w, px(theme::tap(34))}, {tr("Free roam"), tr("My story save")}, pick))
            {
                app.settings.mpOwnSave = pick == 1;
                app.saveSettings();
            }
            y += px(theme::tap(34) + 8);
            para(r, y, app.settings.mpOwnSave ? tr("You play in your own save. Missions wait until you leave the others.")
                                              : tr("Straight into San Andreas with the whole map open. No save needed, no missions. It has its own saves."),
                 theme::kDim, 0, 14);
        }

        void moreOptions(App &app, Rect r, float &y)
        {
            const bool host = g.part == Part::Host;
            const float top = y;
            std::string now = worldName(app);
            if (host)
                now = trf("{0} players", {std::to_string(g.players)}) + ", " + now;
            if (app.settings.mpWithoutMods && core::kGame.gamePages)
                now += ", " + tr("without mods");
            if (!folded(r, y, "#mp-more", tr("More options"), now, g.more))
                return;
            if (host)
            {
                ui::label(kFontSemibold, px(theme::smallText()), {r.x, y, r.w, px(18)}, theme::kDim, tr("How many can play"));
                y += px(24);
                std::vector<std::string> counts;
                for (int n = 2; n <= np::playerLimit(); ++n)
                    counts.push_back(std::to_string(n));
                int pick = g.players - 2;
                if (ui::segmented("#mp-players", {r.x, y, r.w, px(theme::tap(34))}, counts, pick))
                {
                    g.players = pick + 2;
                    app.setGameKeys({{"net.players", std::to_string(g.players)}});
                }
                y += px(theme::tap(34) + (g.players > sa_net::kUsualPlayers ? 8 : 16));
                if (g.players > sa_net::kUsualPlayers)
                    para(r, y, tr("With 5 or more, host on a computer with a fast line: your game sends everything to everybody."), theme::kDim, 0, 16);
            }
            if (core::kGame.gamePages) // San Andreas' free roam or the own save; Bully plays the own save
            {
                ui::label(kFontSemibold, px(theme::smallText()), {r.x, y, r.w, px(18)}, theme::kDim, tr("Your world"));
                y += px(24);
                worldChoice(app, r, y);
            }
            if (core::kGame.gamePages && // San Andreas' SA_MODS=0
                optionRow(r, y, "#mp-without-mods", tr("Start without mods"), app.settings.mpWithoutMods,
                          tr("Mods stay on your computer and are not sent. Looks are fine. For scripts, maps and cars everybody should have the same ones.")))
                app.saveSettings();
            y += px(6);
            if (host)
            {
                if (!g.online && !g.own.empty())
                {
                    std::string at;
                    for (const sa_net::Address &a : g.own)
                        at += (at.empty() ? "" : ", ") + np::shortAddress(a);
                    para(r, y, trf("Your address, to type by hand: {0}", {at}), theme::kDim, 0, 12);
                }
            }
            foldShown(top, y);
        }

        void troubleHelp(App &app, Rect r, float &y);

        // asks the game at the invite's addresses whether it can be reached; what came of it stays until the invite changes
        void reachSteps(const App &app, Rect in, float &y)
        {
            const bool asking = mpReach.running();
            const std::string label = asking ? tr("Asking...") : tr("Check connection");
            const float w = std::max(ui::buttonWidth(tr("Asking..."), theme::icon::kLink), ui::buttonWidth(tr("Check connection"), theme::icon::kLink));
            if (ui::button(label + "##mp-check", {in.x, y, std::min(in.w, w), px(theme::tap(36))}, ButtonStyle::Secondary, theme::icon::kLink, !asking && (g.understood || g.picked) && !g.invite.at.empty()))
            {
                mpReach.start(g.invite.at, np::gameVersionNumber(mpOwnVersion(app)), !g.invite.code.empty());
            }
            y += px(theme::tap(36) + 8);
            if (mpReach.running())
                ui::wakeAt(ui::state.wall + 0.1);
            sa_net::ReachResult r = mpReach.result();
            if (const int test = sa_env::intOr("SA_LAUNCHER_TEST_REACH", 0); test && offscreen()) // pictures with made-up addresses
                r = {static_cast<sa_net::Reach>(test), 12, true, false, false};
            if (r.what != sa_net::Reach::Asking)
            {
                iconLine(in, y, r.good() ? theme::kTeal : theme::kAmber, r.good() ? theme::icon::kCheck : theme::icon::kWarning,
                         r.good() ? trf(sa_net::reachLine(r.what), {std::to_string(r.ms)}) : tr(sa_net::reachLine(r.what)), 6);
                for (const char *tip : sa_net::reachTips(r))
                    bulletLine(in, y, tr(tip));
                if (r.what == sa_net::Reach::NoPermission && *sa_net::permissionPage())
                {
                    const std::string open = tr("Open the settings");
                    if (ui::button(open, {in.x, y, ui::buttonWidth(open), px(theme::tap(34))}, ButtonStyle::Secondary) && !offscreen())
                        launcher::openUrl(sa_net::permissionPage());
                    y += px(theme::tap(34) + 8);
                }
            }
            y += px(6);
        }

        void pickedCode(std::string typed)
        {
            g.code2 = std::move(typed);
            g.invite = {{g.game.at}, g.game.code ? sa_net::cleanCode(g.code2) : std::string(), {}};
            g.understood = !g.game.code || g.invite.code.size() >= 4; // as short as a typed invite's may be
        }
        void pickGame(const App &app, const sa_net::FoundGame &game)
        {
            mpReach.stop();
            g.picked = true, g.pasted = g.lastTime = false, g.game = game;
            const App::NetChoice saved = app.netChoice(); // the same host as last time: its code is known
            pickedCode(!g.loose.empty() ? g.loose : saved.address == sa_net::addressText(game.at) ? saved.joinCode : std::string());
            g.loose.clear(), g.field.clear();
            if (game.code)
                ui::focusField("#mp-code");
            else
                ui::clearFieldFocus();
        }

        // the games in the home network, each a row to choose; true: Enter in the code's field
        bool gamesNearby(App &app, Rect in, float &y)
        {
            np::Search s = g.demo;
            if (!offscreen() || sa_env::isSet("SA_NET_FIND_PORT")) // a picture looks for nothing
            {
                s = np::lookForGames(mpOwnVersion(app));
                ui::wakeAt(ui::state.wall + 0.3);
            }
            std::vector<sa_net::FoundGame> games = s.games;
            // a code without an address: it is for a game in this list, for the only one with a code or the one that is pressed
            if (const auto free = [](const sa_net::FoundGame &f) { return f.code && sameNetworkGame(f); };
                !g.loose.empty() && std::count_if(games.begin(), games.end(), free) == 1)
            {
                pickGame(app, *std::find_if(games.begin(), games.end(), free));
                ui::clearFieldFocus(); // the code is complete
            }
            const bool there = std::any_of(games.begin(), games.end(), [](const sa_net::FoundGame &f) { return f.at == g.game.at; });
            if (g.picked && !there) // its answers got lost, or it has ended: what was typed stays
                games.push_back(g.game);
            bool enter = false;
            for (const sa_net::FoundGame &f : games)
            {
                const bool chosen = g.picked && f.at == g.game.at, full = f.players >= f.maxPlayers;
                std::string note = trf("{0} of {1} players", {std::to_string(f.players), std::to_string(f.maxPlayers)});
                if (!f.sameVersion)
                    note = tr("Another version than yours");
                else if (full)
                    note += ", " + tr("full");
                else if (chosen && !there)
                    note = tr("It does not answer any more");
                else if (f.code)
                    note += ", " + tr("with a code");
                const Rect row{in.x, y, in.w, px(theme::tap(48))};
                const std::string name = f.name.empty() ? np::shortAddress(f.at) : f.name;
                rectEx(row, theme::kWell, theme::kWellBottom, px(10), theme::ink(chosen ? 0.22f : 0.08f), ui::hairline());
                if (ui::choiceRow(name + "##game" + sa_net::addressText(f.at), row, name, note, chosen, sameNetworkGame(f)) && !chosen)
                    pickGame(app, f);
                y += row.h + px(6);
                if (chosen && f.code)
                {
                    ui::FieldOptions options;
                    options.wholePaste = true;
                    std::string typed = g.code2;
                    y += px(2);
                    const ui::FieldEvent event = ui::textFieldEx("#mp-code", {in.x, y, in.w, px(theme::tap(38))}, typed, tr("Join code"), 600, options);
                    y += px(theme::tap(38) + 8);
                    if (event == ui::FieldEvent::Changed)
                    {
                        if (np::otherTitleIn(typed)) // another title's invite: the field below says so
                        {
                            takeInvite(typed);
                            break;
                        }
                        sa_net::Invite whole; // the whole invite was pasted here: its code is in it
                        pickedCode(np::understand(typed, whole) && !whole.code.empty() ? whole.code : typed);
                    }
                    enter = event == ui::FieldEvent::Enter && g.understood;
                    para(in, y, g.understood ? tr("The code is complete.") : tr("Ask your friend for the join code. It is in the invite too."), theme::kDim, 0, 8);
                }
            }
            if (games.empty())
            {
                busyLine(in, y, tr("Looking for games in your network..."));
                y += px(28);
                if (s.hint == sa_net::Reach::Silence)
                {
                    bulletLine(in, y, tr("None yet. The host's game has to be running, in the same Wi-Fi. Guest Wi-Fi and firewalls can hide it."));
                    bulletLine(in, y, tr("Windows, Mac and iPhone ask the host once whether to allow the game. It needs a yes."));
                }
                else if (s.hint != sa_net::Reach::Asking)
                {
                    iconLine(in, y, theme::kAmber, theme::icon::kWarning, tr(sa_net::reachLine(s.hint)), 4);
                    for (const char *tip : sa_net::reachTips({s.hint, -1, false, false, false}))
                        bulletLine(in, y, tr(tip));
                }
            }
            y += px(8);
            return enter;
        }

        // ---- the pages -------------------------------------------------------------------------------------------------

        // what everybody has to have read before a game over the internet: outlined and tinted, so that it is no button
        void trustNotice(Rect r, float &y, const std::string &title, const std::string &text)
        {
            const Color orange = mix(theme::kPink, theme::kText, 0.35f * (1 - theme::darkness)); // (the light theme's orange alone is too pale to read)
            const float pad = px(shortPhoneView() ? 6 : g.low ? 9 : 12), head = px(theme::bodyText()), body = g.low ? px(theme::smallText()) : head, icon = px(20), tx = r.x + pad + icon + px(10), textW = r.right() - pad - tx;
            const float bodyX = shortPhoneView() ? r.x + pad : tx, bodyW = r.right() - pad - bodyX;
            const float h1 = ui::paragraphHeight(kFontSemibold, head, textW, title, 1.35f), h2 = ui::paragraphHeight(kFontBody, body, bodyW, text, 1.35f);
            const Rect box{r.x, y, r.w, pad * 2 + h1 + px(2) + h2};
            rectEx(box, theme::kWellGlow, theme::kWellGlow, px(theme::kRadius), theme::kPink, std::max(ui::hairline(), px(1.5f)));
            const Rect seen = render::currentClip();
            ui::interact(ui::id(box.y >= seen.y && box.bottom() <= seen.bottom() ? "#mp-notice" : "#mp-notice-cut"), box, false, false); // (no widget: for tools/launcher_multiplayer_check.py)
            drawIcon(kFontIcons, icon, r.x + pad + icon * 0.5f, box.y + pad + h1 * 0.5f, orange, theme::icon::kWarning);
            ui::paragraph(kFontSemibold, head, {tx, box.y + pad, textW, 0}, orange, title, 1.35f);
            ui::paragraph(kFontBody, body, {bodyX, box.y + pad + h1 + px(2), bodyW, 0}, theme::kText, text, 1.35f);
            y = box.bottom() + px(shortPhoneView() ? 5 : g.low ? 10 : 14);
        }
        // a game over the internet needs the server that helps the games find each other: whether it answers now, a dot and its words
        np::Server serverNow()
        {
            using np::Server;
            // a picture never asks the real one, only a stand-in on this computer
            const bool ask = !offscreen() || sa_net::meetAddress().rfind("http://", 0) == 0;
            const Server said = ask ? np::askServer() : static_cast<Server>(std::clamp(sa_env::intOr("SA_LAUNCHER_TEST_SERVER", 1), 0, 2));
            if (ask)
                ui::wakeAt(ui::state.wall + (said == Server::Asking ? 0.1 : 5.0));
            return said;
        }
        // the dot before the first line of a text of this size, and the line as #mp-notice is one
        void serverDot(np::Server said, Rect line, float size)
        {
            const float d = px(9);
            const Color c = said == np::Server::Ready ? theme::kTeal : said == np::Server::Asking ? theme::kDim : theme::kRed;
            rectEx({line.x + px(1), line.y + (size * 1.35f - d) * 0.5f, d, d}, c, c, d * 0.5f, c, 0);
            ui::interact(ui::id(said == np::Server::Ready ? "#mp-server-ready" : said == np::Server::Asking ? "#mp-server-asking" : "#mp-server-silent"), line, false, false);
        }
        void serverLine(Rect r, float &y)
        {
            using np::Server;
            const Server said = serverNow();
            const std::string text = said == Server::Ready ? tr("Online play is ready") : said == Server::Asking ? tr("Checking...") : tr("The server does not answer. Same network and Tailscale still work.");
            const std::string again = tr("Try again") + "##mp-again";
            const float size = px(theme::smallText()), d = px(9), bh = px(theme::tap(32)), bw = said == Server::Silent ? ui::buttonWidth(tr("Try again")) : 0;
            const float tx = r.x + d + px(9), w = r.right() - tx - (bw > 0 ? bw + px(10) : 0), th = ui::paragraphHeight(kFontBody, size, w, text, 1.35f), h = std::max(th, bw > 0 ? bh : 0);
            serverDot(said, {r.x, y + (h - th) * 0.5f, tx + w - r.x, th}, size);
            ui::paragraph(kFontBody, size, {tx, y + (h - th) * 0.5f, w, 0}, theme::kText, text, 1.35f);
            if (bw > 0 && ui::button(again, {r.right() - bw, y + (h - bh) * 0.5f, bw, bh}, ButtonStyle::Secondary) )
                np::askServer(true);
            y += h + px(g.low ? 10 : 14);
        }
        std::string othersSeeYou() { return tr("The other players can see your internet address, and you see theirs."); } // a guest's

        void startPage(Rect r, float &y)
        {
            pageHead(r, y, tr("What do you want to do?"));
            switch (answers(r, y, {{tr("Host a game"), tr("You start it, and your friends come to you."), theme::icon::kPeople},
                                   {tr("Join a game"), tr("A friend has started it, and you go there."), theme::icon::kLink}}))
            {
            case 0: goHost(); break;
            case 1: goTo(Part::Join); break;
            default: break;
            }
            y += px(18);
            const int most = np::saidPlayers();
            para(r, y, most == 8 ? tr("Up to 8 players, each on their own device with their own copy. Everybody needs the same version of the game.")
                                 : trf("Up to {0} players, each on their own device with their own copy. Everybody needs the same version of the game.", {std::to_string(most)}), theme::kDim, 0, 4);
        }

        void wherePage(App &app, Rect r, float &y)
        {
            pageHead(r, y, tr("Where are your friends?"));
            const int pick = answers(r, y, {{tr("In the same place"), tr("In your Wi-Fi or hotspot. The same VPN, such as Tailscale, counts too."), theme::icon::kWifi},
                                            {tr("Somewhere else"), tr("In another home, over the internet. They join with a code."), theme::icon::kGlobe}});
            if (pick == 1 && !g.explained)
                g.agreeToJoin = false, goTo(Part::Agree);
            else if (pick >= 0)
                chooseOnline(app, pick == 1), goTo(Part::Host);
            y += px(8);
        }

        void agreePage(Rect r, float &y)
        {
            pageHead(r, y, tr("Before you play over the internet"));
            if (g.agreeToJoin)
                trustNotice(r, y, tr("Only join people you trust"), othersSeeYou());
            else
                trustNotice(r, y, tr("Play only with friends you trust"), tr("Everybody who joins can see your internet address, and you see theirs."));
            para(r, y, tr("The address can show your town, but not your name or street."), theme::kText, 0, 10);
            para(r, y, tr("A small server helps the games find each other. You do not play through it."), theme::kDim, 0, 8);
        }

        // the head of a host's page with a meeting point: the way back, where the friends are (as chosen before), and Change
        void placeHead(Rect r, float &y)
        {
            const std::string change = tr("Change");
            const float back = px(theme::tap(32)), shift = px(theme::touchFirst ? 12 : 8);
            const bool narrow = r.w < px(400); // a phone upright
            const float d = px(narrow ? 30 : 36), bw = ui::buttonWidth(change), x = r.x + back - shift + (narrow ? -px(4) : px(4)), tx = x + d + px(narrow ? 8 : 12), textW = r.right() - bw - px(6) - tx;
            const std::string title = g.online ? tr("Friends somewhere else") : tr("Friends in the same place");
            const bool dot = g.online && g.low; // a low window has no room for the dot's line below the code
            const np::Server said = dot ? serverNow() : np::Server::Asking;
            const std::string note = !g.online ? tr("In your Wi-Fi, hotspot or VPN") : !dot ? tr("Over the internet") : said == np::Server::Ready ? tr("Online play is ready")
                                     : said == np::Server::Asking ? tr("Checking...") : tr("The server does not answer");
            const float s = px(theme::bodyText()), small = px(theme::smallText()), in = dot ? px(16) : 0;
            const float h1 = ui::paragraphHeight(kFontSemibold, s, textW, title), h2 = ui::paragraphHeight(kFontBody, small, textW - in, note, 1.35f);
            const float h = std::max(px(theme::tap(36)), h1 + h2);
            if (ui::iconButton("#mp-back", theme::icon::kBack, {r.x - shift, y + (h - back) * 0.5f, back, back}, tr("Back")))
                multiplayerBack();
            roundIcon(x, y + (h - d) * 0.5f, d, g.online ? theme::icon::kGlobe : theme::icon::kWifi);
            float ty = y + (h - h1 - h2) * 0.5f;
            ty += ui::paragraph(kFontSemibold, s, {tx, ty, textW, 0}, theme::kText, title);
            if (dot)
                serverDot(said, {tx, ty, textW, h2}, small);
            ui::paragraph(kFontBody, small, {tx + in, ty, textW - in, 0}, dot ? theme::kText : theme::kDim, note, 1.35f);
            if (ui::button(change + "##mp-where", {r.right() - bw, y + (h - px(theme::tap(34))) * 0.5f, bw, px(theme::tap(34))}, ButtonStyle::Secondary))
                goTo(Part::Where);
            y += h + px(g.low ? 8 : 14);
        }

        // the one thing to send: the code, large, and what copies it. In a low window the code and Copy share a line
        void sendBox(App &app, Rect r, float &y)
        {
            if (!g.low)
            {
                ui::label(kFontSemibold, px(theme::bodyText()), {r.x, y, r.w, px(20)}, theme::kText, tr("Send this to your friends"));
                y += px(28);
            }
            const std::string text = g.online ? sa_net::codeText(g.code) : invite(app);
            const std::string shown = g.code.empty() ? tr("No code needed") : sa_net::codeText(g.code), what = g.online ? tr("Code for the internet") : tr("Code for your network");
            const bool share = launcher::kTextShare && !theme::touchFirst; // (a phone's layout on a Mac: a test)
            const std::string copyL = g.online ? tr("Copy the code") : tr("Copy invite"), shareL = tr("Share...") + "##mp";
            const float pad = px(g.low ? 6 : 14), gap = px(8), h = px(theme::tap(g.low ? 34 : 38)), in = r.w - pad * 2;
            const float cw = std::min(in - gap - h, ui::buttonWidth(copyL, theme::icon::kCopy)), first = cw + gap + h, sw = share ? ui::buttonWidth(shareL, theme::icon::kShare) : 0;
            const bool stacked = share && first + gap + sw > in;
            const float buttonsW = !share || stacked ? first : first + gap + sw;
            float size = px(g.code.empty() ? 20 : g.low ? 24 : 30);
            const float need = measure(kFontSemibold, size, shown), beside = std::floor(size * std::min(1.0f, (in - px(16) - buttonsW) / need));
            const bool line = g.low && beside >= px(17);
            size = line ? beside : std::floor(size * std::min(1.0f, in / need));
            // (in a low window with the buttons below the code, a small phone on its side, the caption goes: the head has said it, and the notice below has to be seen whole)
            const float small = g.code.empty() || (g.low && !line && g.online) ? 0 : px(theme::smallText()) * 1.4f, big = std::ceil(size * 1.3f), space = px(g.low ? 6 : 10);
            const float textH = small + big, buttonsH = h + (stacked ? gap + h : 0);
            const Rect box{r.x, y, r.w, pad * 2 + (line ? std::max(textH, buttonsH) : textH + space + buttonsH)};
            rectEx(box, theme::kWell, theme::kWellBottom, px(theme::kRadius), theme::ink(0.10f), ui::hairline());
            const ui::Align align = line ? ui::Align::Left : ui::Align::Centre;
            float ty = line ? box.cy() - textH * 0.5f : box.y + pad;
            if (small > 0)
                ui::label(kFontBody, px(theme::smallText()), {box.x + pad, ty, line ? in - buttonsW - gap : in, small}, theme::kDim, what, align);
            ui::label(kFontSemibold, size, {box.x + pad, ty + small, in, big}, theme::kText, shown, align);
            const float bx = line ? box.right() - pad - buttonsW : box.cx() - buttonsW * 0.5f, by = line ? box.cy() - buttonsH * 0.5f : box.y + pad + textH + space;
            if (ui::button(copyL, {bx, by, cw, h}, ButtonStyle::Secondary, theme::icon::kCopy))
                mpCopyInvite(text);
            const Rect again{bx + cw + gap, by, h, h}; // a new code, beside what copies it
            rectEx(again, theme::kSurfaceHi, theme::kSurfaceHi, px(theme::kRadiusSmall + 2), theme::ink(0.07f), ui::hairline());
            if (ui::iconButton(tr("New code"), theme::icon::kRefresh, again, tr("New code")))
            {
                renewCode(app);
                if (!app.gameRunning) // (a game that runs keeps its own)
                    toast(tr("The code is a new one now. Send it to your friends."));
            }
            if (share)
            {
                const Rect b = stacked ? Rect{box.cx() - sw * 0.5f, by + h + gap, sw, h} : Rect{bx + first + gap, by, sw, h};
                if (ui::button(shareL, b, ButtonStyle::Secondary, theme::icon::kShare))
                {
                    const auto open = [text, b] {
                        if (!launcher::shareText(text, std::string(core::netGameName()) + " invite.txt", b.x, b.y, b.w, b.h))
                            toast(tr("Couldn't open the share menu. Copy the invite instead."), theme::kAmber);
                    };
                    if (!offscreen())
                        shell.pending = open; // between frames, like the file dialogs
                    else if (sa_env::isNonEmpty("SA_LAUNCHER_TEST_SHARE"))
                        open();
                }
            }
            y = box.bottom() + px(g.low ? 10 : 14);
        }

        void hostPage(App &app, Rect r, float &y)
        {
            if (internetPlay())
                placeHead(r, y);
            else
                pageHead(r, y, tr("Host a game"));
            if (!g.online && g.own.empty())
                iconLine(r, y, theme::kAmber, theme::icon::kWarning, tr("No network found. Connect to one and the invite appears here."), 14);
            else
            {
                // A translated Copy button may wrap below the code. Keep the warning ahead of it on short phones.
                const bool noticeFirst = g.online && shortPhoneView();
                if (!noticeFirst)
                    sendBox(app, r, y);
                if (g.online)
                {
                    trustNotice(r, y, tr("Share this only with friends you trust"), tr("Everybody who joins can see your internet address, and you see theirs."));
                    if (noticeFirst)
                        sendBox(app, r, y);
                    if (!g.low || serverNow() == np::Server::Silent) // (else the head has said it all)
                        serverLine(r, y);
                    para(r, y, tr("They press Multiplayer, then Join a game, and type the code. It works while your game is running."), theme::kDim, 0, 4);
                    para(r, y, tr("A new code is made each hour."), theme::kDim, 0, 14);
                }
                else
                {
                    para(r, y, g.code.empty() ? tr("They press Multiplayer, then Join a game. Your game is in the list there.")
                                              : tr("They press Multiplayer, then Join a game. Your game is in the list there and asks for this code."), theme::kDim, 0, 8);
                    if (!internetPlay())
                        para(r, y, tr("Friends in another home? Switch on the same VPN for all of you, such as Tailscale, and send them the invite."), theme::kDim, 0, 14);
                }
            }
            hostPermission(app, r, y);
            para(r, y, tr("When you close your game, it ends for everybody."), theme::kDim, 0, 14);
            moreOptions(app, r, y);
            troubleHelp(app, r, y);
        }

        // one line under the field: what was understood, or what is wrong
        void verdict(const App &app, Rect in, float &y)
        {
            if (g.other)
            {
                iconLine(in, y, theme::kAmber, theme::icon::kInfo, trf("That is an invite for {0}. You are in {1}, and the two cannot meet.", {g.other->title, app.title()}), 8);
                const std::string open = trf("Open {0}", {g.other->title});
                if (ui::button(open + "##mp-other", {in.x, y, std::min(in.w, ui::buttonWidth(open)), px(theme::tap(34))}, ButtonStyle::Secondary, 0, app.canSwitch()))
                    g.openOther = true;
                y += px(theme::tap(34) + 14);
                return;
            }
            std::string text;
            Color color = theme::kAmber;
            char32_t icon = theme::icon::kInfo;
            const std::string own = mpOwnVersion(app);
            std::string at;
            for (const sa_net::Address &a : g.invite.at)
                at += (at.empty() ? "" : ", ") + np::shortAddress(a);
            const bool sent = g.understood && !g.picked; // (a game chosen in the list speaks for itself)
            if (sent && !g.invite.version.empty() && g.invite.version != own)
            {
                text = trf("Your friend has version {0}, you have {1}. You both need the same one.", {g.invite.version, own});
                icon = theme::icon::kWarning;
            }
            else if (sent && !g.invite.at.empty() && g.invite.code.empty())
                text = trf("Address {0}, but no code. That works only if your friend plays without one.", {at});
            else if (sent)
            {
                text = g.invite.at.empty() ? tr("That is a code for the internet.") : g.lastTime ? tr("Your friend from last time.") : tr("That is an invite, with address and code.");
                color = theme::kTeal;
                icon = theme::icon::kCheck;
            }
            else if (!g.loose.empty())
                text = internetPlay() && g.loose.size() < sa_net::kOpenCodeLetters
                           ? tr("This short code only works in the same network: choose the game in the list above. Is your friend in another home? Then it takes the code with twelve letters.")
                           : tr("That is a code for a game in your network. Choose the game in the list above. Is it not there? Ask your friend for the whole invite.");
            else if (g.pasted)
                text = internetPlay() ? tr("There is no code or invite in what you copied. Copy your friend's whole message and try again.")
                                      : tr("There is no invite in what you copied. Copy your friend's whole message and try again.");
            else if (!g.field.empty())
                text = internetPlay() ? tr("Not complete yet. Twelve letters, or an address like 192.168.1.20 with the code after it.")
                                      : tr("No address yet. It looks like 192.168.1.20, with the code after it.");
            else
                return para(in, y, internetPlay() ? tr("The twelve letters your friend sent you. A whole invite or an address works too.")
                                                  : tr("Paste the whole message, or type the address and the code. Friend in another home? Switch on the same VPN first, such as Tailscale."), theme::kDim, 0, 12);
            iconLine(in, y, color, icon, text, 12);
        }

        // what the friend sent: a field and Paste beside it. True: Enter, and it is complete
        bool sentField(App &app, Rect r, float &y, ui::Id scroll)
        {
            const float h = px(theme::tap(40)), pw = ui::buttonWidth(tr("Paste"), theme::icon::kCopy), gap = px(8);
            const Rect field{r.x, y, r.w - pw - gap, h};
            ui::FieldOptions options;
            options.wholePaste = true;
            const ui::FieldEvent typed = ui::textFieldEx("#mp-invite", field, g.field, internetPlay() ? "ABCD-2345-EFGH" : "192.168.1.20 ABCD2345", 600, options);
            if (typed == ui::FieldEvent::Changed)
            {
                g.pasted = false;
                takeInvite(std::string(g.field));
            }
            if (ui::button(tr("Paste"), {r.right() - pw, y, pw, h}, ButtonStyle::Secondary, theme::icon::kCopy))
            {
                const std::string test = sa_env::strOr("SA_LAUNCHER_TEST_CLIPBOARD");
                const std::string clip = !test.empty() || offscreen() ? test : launcher::pasteText();
                takeInvite(clip);
                g.pasted = !g.understood && g.loose.empty();
                if (g.pasted) // (what was copied may be private, so it is not shown)
                    g.field.clear();
            }
            y += h + px(8);
            verdict(app, r, y);
            const bool internet = g.understood && !g.picked && g.invite.at.empty();
            if (internet)
            {
                trustNotice(r, y, tr("Only join people you trust"), othersSeeYou());
                serverLine(r, y);
                if (!g.noticed) // the code has just been recognised: the notice comes into sight, also in a low window
                    ui::scrollIntoView(scroll, field.y, y);
            }
            g.noticed = internet;
            if (ui::fieldFocused("#mp-invite"))
            {
                g.typing = true;
                if (layout.keyboard > 0)
                    ui::scrollIntoView(scroll, field.y - px(8), y);
            }
            return typed == ui::FieldEvent::Enter && g.understood;
        }

        // true: Enter in a field that is complete
        bool joinPage(App &app, Rect r, float &y, ui::Id scroll)
        {
            pageHead(r, y, tr("Join a game"));
            groupHead(r, y, theme::icon::kWifi, internetPlay() ? tr("Friend in the same place") : tr("Games in your network"));
            bool enter = gamesNearby(app, r, y);
            y += px(12);
            if (internetPlay())
                groupHead(r, y, theme::icon::kGlobe, tr("Friend somewhere else"));
            else
                groupHead(r, y, theme::icon::kLink, tr("What did your friend send you?"));
            enter |= sentField(app, r, y, scroll);
            y += px(6);
            moreOptions(app, r, y);
            troubleHelp(app, r, y);
            return enter;
        }

        void troubleHelp(App &app, Rect r, float &y)
        {
            const bool host = g.part == Part::Host;
            const float top = y;
            if (sa_env::isNonEmpty("SA_LAUNCHER_TEST_REACH") && offscreen())
                g.trouble = true;
            if (folded(r, y, "#mp-trouble", tr("It does not connect?"), host ? tr("What to check") : tr("Check connection"), g.trouble))
            {
                if (!host)
                {
                    para(r, y, tr("Asks your friend's game once whether you can reach it. It does not start anything."), theme::kDim);
                    reachSteps(app, r, y);
                }
                bulletLine(r, y, trf("Everybody needs the same version of the game. You have {0}.", {mpOwnVersion(app)}));
                if (!g.online)
                    bulletLine(r, y, tr("All have to be in the same Wi-Fi. Guest Wi-Fi often keeps devices apart."));
                if (internetPlay() && !g.online)
                    bulletLine(r, y, tr("A VPN such as Tailscale counts as the same network, when it is on for everybody. Use the invite then."));
                if (internetPlay() && (g.online || !host))
                    bulletLine(r, y, tr("Some networks do not allow a direct connection. The game says so then, and Tailscale helps."));
                if (!internetPlay())
                    bulletLine(r, y, tr("Over the internet: the same VPN for all, such as Tailscale."));
                y += px(4);
                const std::string how = tr("How it works");
                if (ui::button(how, {r.x - px(theme::touchFirst ? 0 : 8), y, ui::buttonWidth(how, theme::icon::kHelp), px(theme::tap(34))}, ButtonStyle::Ghost, theme::icon::kHelp))
                    openHelp("docs/MULTIPLAYER.md#play");
                y += px(theme::tap(34) + 8);
                foldShown(top, y);
            }
            rect({r.x, y, r.w, ui::hairline()}, theme::ink(0.08f));
            y += px(14);
            if (launcher::caps().hasAchievements || !core::openTitle().netGame) // (Bully's page says it as it did)
                para(r, y, tr("Achievements are off until you close the game."), theme::kDim, 0, 4);
        }

        Footer footer(const App &app)
        {
            const bool save = app.settings.mpOwnSave;
            Footer f;
            f.shown = g.part != Part::Start && g.part != Part::Where;
            if (g.part == Part::Agree)
            {
                f.label = g.agreeToJoin ? tr("Start and join") : tr("Continue");
                f.icon = g.agreeToJoin ? theme::icon::kPlay : 0;
                f.note = tr("You are asked this only once.");
            }
            else if (g.part == Part::Host)
            {
                f.label = tr("Start and host");
                f.enabled = !g.question || ui::state.wall - g.askedAt > 10; // then a press goes on without an answer
                f.note = g.question ? tr("Windows asks whether friends may reach the game. Say yes.") : save ? tr("The game starts. Load your save, then your friends can join.") : tr("The game starts and waits for your friends.");
            }
            else if (g.part == Part::Join)
            {
                f.label = tr("Start and join");
                f.enabled = g.understood;
                f.note = !g.understood ? g.picked ? tr("Type the game's code first.") : internetPlay() ? tr("First choose a game, or type your friend's code.") : tr("First choose a game, or paste the invite.")
                         : !g.invite.version.empty() && g.invite.version != mpOwnVersion(app) ? tr("This only works when you both have the same version.")
                         : save                ? tr("The game starts. Load your save, and you join by yourself.")
                                               : tr("The game starts and you join your friend.");
            }
            return f;
        }

        void mainAction(App &app)
        {
            if (g.part == Part::Agree)
            {
                g.explained = true;
                app.setGameKeys({{"net.online", "1"}});
                if (!g.agreeToJoin)
                {
                    chooseOnline(app, true);
                    return goTo(Part::Host);
                }
                goTo(Part::Join);
            }
            np::Start how;
            how.host = g.part == Part::Host;
            if (how.host)
            {
                how.players = g.players;
                how.code = g.code;
                if (g.online && ui::state.wall - g.renewedAt < 1.0) // pressed for the code that was there a moment ago
                    return;
                if (g.question)
                    g.question.reset(); // answered: now the game
                else if (askWindowsFirst(app))
                    return;
                return startWith(app, how);
            }
            if (!g.understood)
                return;
            how.at = g.invite.at;
            how.code = g.invite.code;
            if (how.at.empty() && !g.explained)
            {
                g.agreeToJoin = true;
                return goTo(Part::Agree);
            }
            // the game's page shows the same:
            if (how.at.empty())
                app.setGameKeys({{"net.joincode", how.code}});
            else
                app.setGameKeys({{"net.address", sa_net::addressText(how.at[0])}, {"net.joincode", how.code}});
            startWith(app, how);
        }
    }

    bool multiplayerBack()
    {
        if (g.typing)
        {
            ui::clearFieldFocus();
            return true;
        }
        if (g.part == Part::Start)
            return false;
        goTo(g.part == Part::Agree ? g.agreeToJoin ? Part::Join : Part::Where : g.part == Part::Where && g.chosen ? Part::Host : Part::Start);
        return true;
    }

    bool multiplayerAsking() { return g.question != nullptr; }

    void multiplayerOpened(App &app)
    {
        g = {};
        g.title = app.gameId;
        mpReach.stop();
        readOwn();
        const App::NetChoice saved = app.netChoice();
        g.players = std::min(saved.players, np::playerLimit());
        g.code = saved.code == "off" ? std::string() : sa_net::cleanCode(saved.code);
        g.codeMade = saved.codeMade;
        g.online = saved.online, g.explained = saved.explained, g.chosen = saved.chosen;
        if ((g.code.empty() && saved.code != "off") || (g.online && (g.code.size() < sa_net::kOpenCodeLetters || !sa_net::codeSecondsLeft(g.codeMade, codeClock())))) // a short code, or none, is not for the internet
        {
            if (offscreen() && app.keepSettings)
                g.code = g.online ? "ABCD2345EFGH" : "ABCD2345";
            else
                renewCode(app); // made once and kept, as the game's own page does
        }
        if (saved.address.empty() && !np::codeAlone(saved.joinCode).empty())
            takeInvite(saved.joinCode);
        if (!saved.address.empty()) // the friend of last time
            takeInvite(saved.address + (saved.joinCode.empty() ? "" : " " + saved.joinCode));
        g.lastTime = g.understood;
    }

    void multiplayerTitleChanged(App &app)
    {
        if (g.title.empty() || (g.title == app.gameId && !app.partTab)) // never opened, or opened for this title (an invite's)
            return;
        g = {}; // no address, code or friend of the other title is left
        mpReach.stop();
        ui::clearFieldFocus();
        if (shell.sheet == Sheet::Multiplayer)
            openSheet(Sheet::Multiplayer); // the new title's, or none where there is no multiplayer
    }

    void multiplayerDemo(App &app, const std::string &which)
    {
        openSheet(Sheet::Multiplayer);
        if (which.empty())
            return;
        if (which == "where" || which == "agree" || which == "host" || which == "online" || which == "more" || which == "trouble")
        {
            g.online = (which == "online" || which == "more") && internetPlay();
            if (g.online)
                g.code = "ABCD2345EFGH";
            goTo(which == "where" ? Part::Where : which == "agree" ? Part::Agree : Part::Host);
            g.more = which == "more", g.trouble = which == "trouble";
            return;
        }
        goTo(Part::Join);
        const sa_net::Invite good{{{0xC0A80114u, sa_net::kDefaultPort}, {0x64656667u, sa_net::kDefaultPort}}, "ABCD2345", mpOwnVersion(app)};
        if (which == "pasted")
            takeInvite(sa_net::inviteText(good));
        else if (which == "version")
            takeInvite(sa_net::inviteText({good.at, good.code, "0.1.1"}));
        else if (which == "typing")
            takeInvite("192.168.1");
        else if (which == "other") // an invite of another title of this launcher
        {
            sa_net::Invite theirs = good;
            for (const core::Title &t : core::kTitles)
                if (&t != &core::openTitle())
                    theirs.game = core::netGameOf(t);
            takeInvite(sa_net::inviteText(theirs));
        }
        else if (which == "code") // with a meeting point: a code for the internet
            takeInvite("ABCD-2345-EFGH");
        else if (which == "near") // a code of the same network, whose game is not there
            takeInvite("ABCD-2345");
        else if (which == "found" || which == "chosen")
        {
            const auto at = [](uint32_t last) { return sa_net::Address{0xC0A80100u | last, sa_net::kDefaultPort}; };
            g.demo.games = {{at(20), "pickle16", 1, 4, true, true}, {at(21), "Sweet", 2, 2, true, true}, {at(22), "Big Smoke", 1, 4, false, true}};
            if (which == "chosen")
                pickGame(app, g.demo.games[0]), pickedCode("ABCD-2345");
        }
        else if (which == "nobody")
            g.demo.hint = sa_net::Reach::Silence;
    }

    void drawMultiplayerBody(App &app, Rect r, Rect view)
    {
        if (ui::state.wall - g.ownAt > 4) // a VPN switched on while the page is open
            readOwn();
        ui::wakeAt(g.ownAt + 4.1);
        g.typing = false;
        if (g.part == Part::Host)
            codeOfThisHour(app);

        // The main button keeps its place under what scrolls; in a window that is wide and low (a phone on its side) beside it
        const Part part = g.part;
        const Footer f = footer(app);
        const bool beside = f.shown && view.h < px(330) && r.w >= px(560);
        Rect body = view;
        Rect foot;
        if (beside)
        {
            const float w = std::min(px(270), r.w * 0.4f);
            foot = {r.right() - w, r.y, w, view.bottom() - r.y};
            body.w = foot.x - px(14) - body.x;
            r.w = foot.x - px(28) - r.x;
        }
        else if (f.shown)
        {
            const float h = footerHeight(r.w, f) + px(12) + px(theme::touchFirst ? 10 : 18);
            foot = {r.x, view.bottom() - h + px(12), r.w, h};
            body.h -= h;
            rect({view.x, body.bottom(), view.w, ui::hairline()}, theme::ink(0.08f));
        }
        const ui::Id scroll = ui::id("#mp-scroll", int(part));
        ui::beginScroll(scroll, body);
        g.viewH = body.h;
        g.low = view.h < px(520);
        float y = r.y;
        bool enter = false;
        switch (part)
        {
        case Part::Start: startPage(r, y); break;
        case Part::Where: wherePage(app, r, y); break;
        case Part::Agree: agreePage(r, y); break;
        case Part::Host: hostPage(app, r, y); break;
        case Part::Join: enter = joinPage(app, r, y, scroll); break;
        }
        ui::endScroll(scroll, y + px(16));
        if (g.openOther) // [stories] the invite's own title, and the invite in its field
        {
            g.openOther = false;
            const std::string text = g.otherText;
            if (g.other && app.selectTitle(g.other->id))
            {
                openSheet(Sheet::Multiplayer);
                goTo(Part::Join);
                takeInvite(text);
            }
            return ui::keepAnimating();
        }
        if (g.part != part) // another page now: drawn with the next frame
            return ui::keepAnimating();
        const bool pressed = f.shown && (mainButton(foot, f) || enter);
        if (pressed || questionOver())
            mainAction(app);
    }
}
