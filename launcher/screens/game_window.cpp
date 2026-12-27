#include "game_window.h"

#include "shell.h"

#include "model/recomp_play.h"
#include "platform/platform.h"
#include "util/launcher_link.h"

#include <chrono> // hours
#include <cstdio>
#include <utility>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace screens::gamewindow
{
    using launcher_link::Place;
    using render::kFontBody, render::kFontBrand, render::Layer, render::setLayer;
    using ui::ButtonStyle;
    namespace fs = std::filesystem;

    namespace
    {
        enum class Phase
        {
            None,     // no game, or one that says nothing (an older one, or the player's setting)
            Starting, // our window shows, the game has no picture yet
            Shown,    // it has: our window goes in a moment
            Away,     // the game has our place
            Closing,  // the player ended it, we are back
        };
        constexpr double kOldGame = 3.0;   // seconds without a word: a game from before all this
        constexpr double kNoPicture = 25;  // it speaks but shows nothing (its own limit is 20 s): make way as before all this
        constexpr double kOverlap = 0.05;  // our window stays this long under the game's first picture: no desktop between two frames
        constexpr double kOfferStop = 10.0;

        Phase g_phase = Phase::None;
        launcher_link::End g_link;
        Place g_told, g_game; // our place as the game knows it; the game's as we do
        double g_since = 0;   // when the phase began
        bool g_heard = false, g_late = false;
        long g_pid = 0;       // the game's process
        int g_tries = 0;

        bool g_playing = false, g_stopped = false;
        int g_exit = 0;

        void stepSaid(const std::string &what) { launcher_link::logStep("launcher", what); }

        void toPhase(Phase phase)
        {
            g_phase = phase;
            g_since = platform::now();
        }

        void tellPlace()
        {
            const Place p = platform::framePlace();
            if (p == g_told || !p.valid())
                return;
            g_told = p;
            g_link.tell("place " + launcher_link::frameWords(p));
        }

        void goAway()
        {
            toPhase(Phase::Away);
            if (shell.app->settings.afterLaunch == "close" && !recomp_play::active)
            {
                shell.quitNow = true; // the game takes the files with it (src/platform/launcher_link.cpp)
                stepSaid("closes");
                return;
            }
            if (!noWindow)
                platform::stepOut(g_pid);
            graphics(false);
            stepSaid("away");
        }

        // Our window again, where the game's was. False when the graphics did not come back yet
        bool comeBack()
        {
            if (platform::window.sessionEnding)
                return shell.quitNow = true;
            if (g_game.valid() && !noWindow)
                platform::moveFrame(g_game);
            if (!graphics(true))
                return false;
            if (!noWindow)
                platform::stepIn();
            stepSaid("back " + launcher_link::frameWords(noWindow ? g_game : platform::framePlace()));
            return true;
        }

        void hear(App &app)
        {
            g_link.hear([&](const std::string &word, const std::string &rest) {
                if (word == "hello")
                {
                    g_heard = true;
                    int version = 0;
                    std::sscanf(rest.c_str(), "%d %ld", &version, &g_pid);
                }
                else if (word == "shown" && g_phase == Phase::Starting)
                {
                    g_game = launcher_link::placeFrom(rest);
                    toPhase(Phase::Shown);
                }
                else if (word == "restarting" && (g_phase == Phase::Starting || g_phase == Phase::Shown))
                    goAway(); // before its first picture: the next start opens its window at once
                else if (word == "closing" && g_phase != Phase::None)
                {
                    if (const Place p = launcher_link::placeFrom(rest); p.valid())
                        g_game = p;
                    if (g_phase == Phase::Away && !comeBack())
                        return; // tried again when the process has ended
                    toPhase(Phase::Closing);
                    g_link.tell("back");
                    app.windowLink.clear();
                }
            });
        }

        // The game has ended. True: this process ends too
        bool endsWithGame(App &app)
        {
            const bool normal = app.gameExit == 0 || g_stopped;
            if (!recomp_play::active || (normal && !recomp_play::asked))
                return false;
            if (!normal)
                app.keepGameEnd(); // the launcher's next start still says what happened
            g_exit = normal ? 0 : app.gameExit;
            return true;
        }

        void watchGame(App &app)
        {
            if (!app.gameRunning)
                return;
            if (recomp_play::asked && !app.gameStopping())
                app.stopGame();
            g_stopped = g_stopped || app.gameStopping();
            app.update(platform::now());
        }

        void linkOver()
        {
            g_link.remove();
            toPhase(Phase::None);
        }

        void minimizeForGame()
        {
            if (noWindow)
                return;
            platform::minimize();
            shell.minimizedForGame = true;
        }
    }

    bool oneWindow() { return sa_env::is1("SA_ONE_WINDOW"); }

    void offerLink(App &app)
    {
        if (app.gameRunning)
            return;
        app.windowLink.clear();
        g_link = {};
        if (shell.options.screenshot || !launcher::caps().spawnsGame || app.settings.afterLaunch == "stay" || app.partTab || !oneWindow() ||
            !graphics || (!noWindow && !platform::canTradePlaces()))
            return;
        static int count = 0;
        const fs::path run = app.gameBuild() / "run";
        std::error_code ec;
        fs::create_directories(run, ec);
        for (const auto &e : fs::directory_iterator(run, ec)) // left by a launcher that was killed
            if (e.path().filename().string().rfind("window-", 0) == 0 &&
                fs::file_time_type::clock::now() - fs::last_write_time(e.path(), ec) > std::chrono::hours(48))
                fs::remove(e.path(), ec);
#ifdef _WIN32
        const int self = _getpid();
#else
        const int self = int(getpid());
#endif
        app.windowLink = launcher::pathText(run / ("window-" + std::to_string(self) + "-" + std::to_string(++count)));
        g_link.open(app.windowLink, true);
        g_link.remove(); // of an earlier process with our number
        g_link.open(app.windowLink, true);
        g_told = g_game = {};
        g_heard = g_late = false;
        g_pid = 0;
        g_tries = 0;
        tellPlace();
    }

    void notPlayed(App &app, const std::string &why)
    {
        stepSaid("not started: " + why);
        if (!app.gameRunning) // a second press of Play while the first one's game starts takes nothing from it
            linkOver();
    }

    void stepAside(App &app)
    {
        if (g_phase != Phase::None) // Play pressed again: the one game goes on, and what it told us still holds
            return;
        g_stopped = false;
        recomp_play::noteWindow("played");
        if (noWindow && sa_env::is1("SA_LAUNCHER_TEST_CLOSE")) // a hidden test: the window is closed while the game runs
            shell.quitNow = true;
        if (g_link.active())
        {
            toPhase(Phase::Starting);
            stepSaid("starting");
            ui::keepAnimating();
            return;
        }
        if (noWindow || app.settings.afterLaunch == "stay")
            return;
        if (app.settings.afterLaunch == "close" && !recomp_play::active)
            shell.quitNow = true;
        else
            minimizeForGame();
    }

    void followGame(App &app)
    {
        const auto inPhase = [] { return platform::now() - g_since; };
        static double looked = 0;
        if (const double now = platform::now(); std::exchange(looked, now) < now - 1.5 && looked > g_since + 1.5 && g_phase != Phase::None)
            stepSaid("did not look for a while: the launcher was held up");
        if (g_phase == Phase::Starting)
        {
            tellPlace();
            if (!noWindow)
                platform::letGameForward();
        }
        if (g_phase != Phase::None)
            hear(app);
        if (g_phase == Phase::Starting && !g_heard && inPhase() > kOldGame)
        {
            stepSaid("an older game: it says nothing");
            linkOver();
            if (app.settings.afterLaunch == "close" && !recomp_play::active)
                shell.quitNow = true;
            else
                minimizeForGame();
        }
        if (g_phase == Phase::Starting && g_heard && !g_late && inPhase() > kNoPicture)
        {
            g_late = true; // the link stays: a picture that still comes, and the end, are heard as ever
            stepSaid("no picture for long: makes way");
            if (app.settings.afterLaunch == "close" && !recomp_play::active)
                shell.quitNow = true;
            else
                minimizeForGame();
        }
        if (g_phase == Phase::Shown && inPhase() > kOverlap)
            goAway();
        watchGame(app);
        if (std::exchange(g_playing, app.gameRunning) && !app.gameRunning)
        {
            if (g_phase != Phase::None)
            {
                stepSaid("the game ended, code " + std::to_string(app.gameExit));
                hear(app); // its last words
            }
            shell.backupsAsked = false; // the saves as the game left them
            if (endsWithGame(app))
                shell.quitNow = true;
            else if (std::exchange(shell.minimizedForGame, false))
                platform::restoreAndRaise(); // always after an error, which Home explains
            else if (g_phase == Phase::Closing && !noWindow && !platform::window.focused)
                platform::restoreAndRaise(); // the game's end gave the focus to somebody else
            if (g_phase != Phase::Away)
                linkOver();
        }
        if (g_phase == Phase::Away && !app.gameRunning && !shell.quitNow)
        {
            if (comeBack())
                linkOver();
            else if (++g_tries > 40)
            {
                platform::errorBox("The launcher's graphics did not come back after the game. Start it again.");
                shell.quitNow = true;
            }
            else
                platform::sleepFor(0.25);
        }
        if (g_phase == Phase::None && !app.busy() && platform::window.sessionEnding)
            shell.quitNow = true;
        if (recomp_play::asked && !app.gameRunning)
            shell.quitNow = true;
    }

    double lookEvery()
    {
        switch (g_phase)
        {
        case Phase::None: return 1e9;
        case Phase::Away: return 0.1;
        default: return 0.02;
        }
    }

    bool starting() { return g_phase == Phase::Starting || g_phase == Phase::Shown; }
    bool gameClosing() { return g_phase == Phase::Closing; }

    void drawStarting(App &app)
    {
        if (!starting() || !app.gameRunning)
            return;
        const float in = ui::state.motion > 0 ? core::clamp01(float((ui::state.wall - g_since) / 0.5)) : 1.0f;
        if (in < 1 && g_phase == Phase::Starting)
            ui::keepAnimating();
        const float dark = g_phase == Phase::Shown ? 1.0f : core::easeOutCubic(in);
        const Layer previous = setLayer(Layer::Overlay);
        ui::beginLayer(kLayerSheet, true); // the title bar and its X stay usable
        const Rect r = layout.content;
        render::rect(r, core::withAlpha(core::rgb(0x000000), dark));
        render::pushOpacity(dark);
        const Color white = core::rgb(0xFFFFFF);
        float size = px(58);
        size *= std::min(1.0f, (r.w - px(80)) / std::max(1.0f, measure(kFontBrand, size, app.title())));
        const float y = r.cy() - size * 0.8f;
        ui::label(kFontBrand, size, {r.cx() - measure(kFontBrand, size, app.title()) * 0.5f, y, r.w, size * 1.2f}, white, app.title());
        const std::string line = app.gameStopping() ? tr("Stopping...") : tr("Starting...");
        ui::label(kFontBody, px(17), {r.cx() - measure(kFontBody, px(17), line) * 0.5f, y + size * 1.2f + px(10), r.w, px(28)},
                  core::withAlpha(white, 0.65f), line);
        if (const double left = g_since + kOfferStop - ui::state.wall; left > 0)
            ui::wakeAt(ui::state.wall + left);
        else if (!app.gameStopping())
        {
            const std::string stop = tr("Stop game");
            const float w = ui::buttonWidth(stop, theme::icon::kStop) + px(8);
            if (ui::button(stop + "##starting", {r.cx() - w * 0.5f, y + size * 1.2f + px(64), w, px(40)}, ButtonStyle::Secondary, theme::icon::kStop))
                app.stopGame();
        }
        render::popOpacity();
        ui::endLayer();
        setLayer(previous);
    }

    void windowGone(App &app)
    {
        if (!app.gameRunning)
            return;
        if (starting()) // nobody would see it any more: X ends both
            app.stopGame();
        else if (!recomp_play::active)
            return;
        while (app.gameRunning)
        {
            watchGame(app);
            platform::sleepFor(0.1);
        }
        g_link.remove();
        endsWithGame(app);
    }

    void pressPlay(App &app) { screens::play(app); }

    int exitCode() { return g_exit; }
}
