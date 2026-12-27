#include "game_launcher.h"

#include "core/i18n.h"
#include "process.h"
#include "system.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include <cstdlib>
#include <cstring>

namespace launcher
{
    namespace
    {
        // ---- spawn: exactly what App::play did before it had a choice ------------------------------------------------
        class SpawnLauncher : public GameLauncher
        {
        public:
            const char *name() const override { return "spawn"; }

            bool start(const GameLaunch &launch, std::string &error) override
            {
                Process::Options options;
                options.cwd = launch.cwd;
                options.env = launch.env;
                options.outputFile = launch.outputFile;
                options.killOnClose = false; // the game plays on when the launcher closes
                options.ownSession = !launch.inOurGroup;
#if defined(__linux__)
                if (const char *overlay = sa_env::nonEmpty("SA_ORIG_LD_PRELOAD")) // Steam's: the AppImage's AppRun kept it for the game
                    options.env.push_back({"LD_PRELOAD", overlay});
#endif
                std::vector<std::string> argv{pathText(launch.exe)};
                argv.insert(argv.end(), launch.args.begin(), launch.args.end());
                m_process = std::make_unique<Process>();
                if (!m_process->start(argv, options, error))
                {
                    m_process.reset();
                    return false;
                }
                return true;
            }
            bool running() override { return m_process && m_process->running(); }
            int exitCode() override { return m_process ? m_process->exitCode() : 0; }
            void requestClose() override
            {
                if (m_process)
                    m_process->requestClose();
            }
            void kill() override
            {
                if (m_process)
                    m_process->kill();
            }

        private:
            std::unique_ptr<Process> m_process;
        };

        // ---- handover: the platform's hook enters the game ------------------------------------------------------------
        HandoverHooks g_hooks;

        class HandoverLauncher : public GameLauncher
        {
        public:
            const char *name() const override { return "handover"; }

            bool start(const GameLaunch &launch, std::string &error) override
            {
                if (!g_hooks.enter)
                {
                    error = tr("This device can't start the game from here yet.");
                    return false;
                }
                if (!g_hooks.enter(launch, error))
                {
                    if (error.empty())
                        error = tr("The game didn't start.");
                    return false;
                }
                m_entered = true;
                return true;
            }
            bool running() override { return m_entered && (!g_hooks.alive || g_hooks.alive()); }
            int exitCode() override { return 0; }
            void requestClose() override
            {
                if (g_hooks.close)
                    g_hooks.close();
            }
            void kill() override
            {
                if (g_hooks.kill)
                    g_hooks.kill();
            }
            bool canShow() const override { return g_hooks.show != nullptr; }
            void show() override
            {
                if (g_hooks.show)
                    g_hooks.show();
            }

        private:
            bool m_entered = false;
        };
    }

    std::unique_ptr<GameLauncher> makeSpawnLauncher() { return std::make_unique<SpawnLauncher>(); }
    std::unique_ptr<GameLauncher> makeHandoverLauncher() { return std::make_unique<HandoverLauncher>(); }

    std::unique_ptr<GameLauncher> makeGameLauncher(const Caps &caps)
    {
        bool spawn = caps.spawnsGame;
        if (const char *env = sa_env::nonEmpty("SA_LAUNCHER_GAME"))
        {
            if (std::strcmp(env, "spawn") == 0)
                spawn = true;
            else if (std::strcmp(env, "handover") == 0)
                spawn = false;
        }
        return spawn ? makeSpawnLauncher() : makeHandoverLauncher();
    }

    void setHandoverHooks(HandoverHooks hooks) { g_hooks = std::move(hooks); }
    bool hasHandoverHooks() { return bool(g_hooks.enter); }
    bool handoverGameAlive() { return g_hooks.alive && g_hooks.alive(); }
}
