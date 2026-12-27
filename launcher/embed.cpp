// The launcher as a library for an app that runs the game in the same process (embed.h): the iOS app's entry. It sets the
// phone's caps, answers the launcher's questions the host knows the answer to (the document picker, "start the game"), runs
// launcherMain's frame loop and hands the disc back.
#include "embed.h"

#include "model/caps.h"
#include "model/game_launcher.h"
#include "model/report_share.h"
#include "model/phone_hooks.h"
#include "model/system.h"
#include "platform/platform.h"
#include "platform/platform_sdl3.h"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace
{
    struct Handover
    {
        bool entered = false;
        std::string disc, title;
    };

}

extern "C" int sa_launcher_run(const sa_launcher_host *host, sa_launcher_result *result)
{
    if (!result)
        return 2;
    *result = {};
    static Handover handover;
    handover = {};

    launcher::Caps caps = launcher::Caps::ios();
    caps.hasUpdateCheck = host && host->update_get;
    launcher::setCaps(caps);
    platform::sdl3::setEmbedded(true);
    if (host && host->pick)
    {
        const sa_launcher_host h = *host;
        platform::sdl3::setPickHook([h](bool folder, const std::string &title, const std::vector<std::string> &extensions,
                                        platform::sdl3::PickDone done) {
            std::string joined;
            for (const std::string &e : extensions)
                joined += (joined.empty() ? "" : ";") + e;
            auto *finish = new platform::sdl3::PickDone(std::move(done));
            h.pick(h.user, folder ? 1 : 0, title.c_str(), joined.c_str(),
                   [](void *ctx, const char *path) {
                       std::unique_ptr<platform::sdl3::PickDone> call(static_cast<platform::sdl3::PickDone *>(ctx));
                       (*call)(path ? path : "");
                   },
                   finish);
        });
    }

    if (host && host->share)
    {
        const sa_launcher_host h = *host;
        launcher::share::setHook([h](const std::vector<std::string> &paths, const std::string &mime, const std::string &title) {
            std::vector<const char *> c;
            for (const std::string &p : paths)
                c.push_back(p.c_str());
            return h.share(h.user, c.data(), int(c.size()), mime.c_str(), title.c_str());
        });
    }

    if (host && host->update_get)
    {
        const sa_launcher_host h = *host;
        launcher::phone::UpdateHooks updates;
        updates.get = [h](const std::string &url, const std::string &, const std::string &, int &status, std::string &body) {
            std::vector<char> bytes(SA_LAUNCHER_UPDATE_BYTES);
            size_t size = 0;
            status = h.update_get(h.user, url.c_str(), bytes.data(), bytes.size(), &size);
            if (!status || size > bytes.size())
            {
                status = 0;
                body.clear();
                return false;
            }
            body.assign(bytes.data(), size);
            return true;
        };
        launcher::phone::setUpdateHooks(std::move(updates));
    }

    // Play: the game's entry point runs in this process once the launcher's loop has ended, so "enter" keeps what it needs
    // and asks the loop to end (the window closes, the renderer's GPU memory goes back before the game takes the device)
    launcher::HandoverHooks hooks;
    const std::string blocked = host && host->blocked ? host->blocked : "";
    const sa_launcher_host h = host ? *host : sa_launcher_host{};
    hooks.alive = [] { return false; }; // the app takes over as soon as the launcher returns
    hooks.enter = [blocked, h](const launcher::GameLaunch &launch, std::string &error) {
        if (!blocked.empty())
        {
            error = blocked;
            return false;
        }
        if (h.blocked_for)
            if (const char *why = h.blocked_for(h.user, core::openTitle().id))
            {
                error = why;
                return false;
            }
        for (const auto &kv : launch.env)
            setenv(kv.first.c_str(), kv.second.c_str(), 1);
        handover.disc = launcher::pathText(launch.disc);
        handover.title = core::openTitle().id;
        handover.entered = true;
        platform::window.quitRequested = true; // main loop: a quit with nothing running ends it
        return true;
    };
    launcher::setHandoverHooks(std::move(hooks));

    std::vector<std::string> args;
    if (h.initial_title && *h.initial_title)
        args = {"--game", h.initial_title};
    int code = 0;
    if (h.autoplay)
    {
        std::vector<std::string> play = args;
        play.push_back("--play");
        code = launcherMain(play);
    }
    if (!handover.entered)
        code = launcherMain(args);
    if (handover.entered)
    {
        result->play = 1;
        std::snprintf(result->disc, sizeof(result->disc), "%s", handover.disc.c_str());
        std::snprintf(result->title, sizeof(result->title), "%s", handover.title.c_str());
    }
    return code;
}
