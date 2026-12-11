// [sa] See sa_lsfg.h.
#include "game/sa_lsfg.h"

#if defined(SA_HAVE_LSFG)
#include "game/sa_trainer.h"
#include "game/sa_upscale.h" // frameGenHeldOff
#include "platform/platform.h"
#include "settings/settings.h"
#include "util/env.h"
#include "util/lsfg_store.h"
#include "util/settings_rows.h"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>

extern "C" int lsfg_dll_validate(const char *path);
extern "C" const char *lsfg_status_name(int status);

namespace gtasa::lsfg
{
    namespace
    {
        namespace store = sa_lsfg_store;
        namespace fs = std::filesystem;

        std::mutex g_mutex;
        std::string g_message; // set by the file chooser's thread, shown by frame()
        std::atomic<bool> g_dllChanged{true};
        std::string g_validated; // sha1 of the copy the status below is about
        std::string g_validText;

        fs::path settingsDir()
        {
            const fs::path ini = settings::iniPath();
            return ini.empty() ? fs::path() : ini.parent_path();
        }

        bool envDll() { return sa_env::isNonEmpty("SA_LSFG_DLL"); } // a path from the environment wins over the copy

        std::string dllStatus()
        {
            if (envDll())
                return "Lossless.dll from SA_LSFG_DLL";
            const fs::path dir = settingsDir();
            if (dir.empty())
                return "not available yet";
            const store::Info i = store::lsfgInfo(dir);
            if (!i.present)
                return "No Lossless.dll chosen";
            if (g_validated != i.sha1 || g_validText.empty())
            {
                g_validated = i.sha1;
                const int r = lsfg_dll_validate(store::dllPath(dir).string().c_str());
                g_validText = r == 0 ? "shaders found" : lsfg_status_name(r);
            }
            return i.name + ", " + store::lsfgMegabytes(i.size) + ", SHA-1 " + i.sha1.substr(0, 8) + ": " + g_validText;
        }

        int statusLevel()
        {
            return dllStatus().find("shaders found") != std::string::npos || envDll() ? 0 : 1;
        }

        void setMessage(const std::string &text)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_message = text;
        }

        // the file chooser's answer (any thread): copied into place right here
        void picked(const std::string &path)
        {
            if (path.empty())
                return; // cancelled
            std::string bytes;
            if (!platform::readPicked(path, bytes))
            {
                setMessage("Frame generation: could not read that file.");
                return;
            }
            const fs::path dir = settingsDir();
            const std::string error = dir.empty() ? "no folder to keep it in" : store::install(dir, bytes, store::lsfgNameOf(path));
            std::fprintf(stderr, "[lsfg] Lossless.dll %s (%zu bytes)%s%s\n", error.empty() ? "kept" : "refused", bytes.size(),
                         error.empty() ? "" : ": ", error.c_str());
            g_validText.clear(); // read again by the status
            g_dllChanged = true;
            setMessage(error.empty() ? "Frame generation: Lossless.dll chosen." : "Frame generation: " + error);
        }

        // the switch, multiplier and flow to the platform layer (the renderer reads them live)
        void apply(int)
        {
            // [sa] held off by the base frame rate guard (sa_upscale.cpp): the setting stays, nothing is generated meanwhile
            platform::setFrameGen(settings::value("display.lsfg") != 0 && !gtasa::upscale::frameGenHeldOff(), settings::value("display.lsfg_mult"),
                                  settings::value("display.lsfg_flow"));
        }
    }

    void registerSettings()
    {
        std::fprintf(stderr, "[lsfg] settings: SA_LSFG=%s SA_LSFG_DLL=%s\n", sa_env::strOr("SA_LSFG").c_str(), sa_env::strOr("SA_LSFG_DLL").c_str());
        const settings::Rows rows{"Display", "Frame generation"};
        settings::Spec s = rows.spec("display.lsfg", "Lossless Scaling frame generation",
                                     "Makes in-between pictures from the game's own, with the shaders of YOUR copy of Lossless "
                                     "Scaling's Lossless.dll (choose it below; it is not part of this game and not included). Turns "
                                     "the game's own Frame interpolation off. Costs GPU time: lower the game's Render scale if the "
                                     "picture gets slower.",
                                     settings::Type::Toggle, 0, "SA_LSFG");
        s.onChange = [](int on) {
            if (on && settings::value("display.frame_interp") != 0)
                settings::set("display.frame_interp", 0); // one in-between mechanism at a time
            apply(on);
        };
        settings::add(s);
        s = rows.spec("display.lsfg_mult", "Frame generation: pictures per game frame",
                      "2x: one generated picture between two of the game's; 3x and 4x: two and three.", settings::Type::Choice, 2,
                      "SA_LSFG_MULT");
        s.choices = {{"2x", 2}, {"3x", 3}, {"4x", 4}};
        s.onChange = apply;
        settings::add(s);
        s = rows.spec("display.lsfg_flow", "Frame generation: motion detail",
                      "The resolution of the motion search, in % of the picture. Lower is cheaper and less exact.",
                      settings::Type::Integer, 50, "SA_LSFG_FLOW");
        s.min = 25;
        s.max = 100;
        s.format = "%d%%";
        s.onChange = apply;
        settings::add(s);

        s = rows.spec("lsfg.status", "Lossless.dll", "The copy the game keeps in its own folder; shaders found means it can be used.",
                      settings::Type::Action);
        s.readout = dllStatus;
        s.readoutLevel = statusLevel;
        settings::add(s);
        s = rows.spec("lsfg.pick", "Choose Lossless.dll...",
                      "Pick the Lossless.dll of your own Lossless Scaling (Steam: the Lossless Scaling folder; 7.5 MB). It is "
                      "copied into the game's folder, the original stays where it is. Bring your own: the game does not include or "
                      "download it.",
                      settings::Type::Action);
        s.button = "Choose";
        s.onChange = [](int) {
            if (!platform::pickFile("Choose Lossless.dll", nullptr, picked))
                setMessage("Frame generation: this device has no file chooser here. Copy Lossless.dll into the lsfg folder of the game's folder.");
        };
        settings::add(s);
        s = rows.spec("lsfg.remove", "Remove Lossless.dll", "Deletes the game's copy (not your original) and switches frame generation off.",
                      settings::Type::Action);
        s.button = "Remove";
        s.confirm = true;
        s.onChange = [](int) {
            if (!settingsDir().empty())
                store::removeCopy(settingsDir());
            g_validText.clear();
            g_dllChanged = true;
            settings::set("display.lsfg", 0);
            setMessage("Frame generation: Lossless.dll removed.");
        };
        settings::add(s);
    }

    void frame()
    {
        std::string text;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            text.swap(g_message);
        }
        if (!text.empty())
            gtasa::trainer::notify(text);
        if (g_dllChanged.exchange(false) && !envDll() && !settingsDir().empty())
        {
            const store::Info i = store::lsfgInfo(settingsDir());
            platform::setFrameGenDll(i.present && i.looksLikeDll ? store::dllPath(settingsDir()).string() : std::string());
            apply(0);
        }
    }

    void onFrameInterp(bool on)
    {
        if (on && settings::value("display.lsfg") != 0)
            settings::set("display.lsfg", 0);
    }

    void reapply() { apply(0); }
}
#else
namespace gtasa::lsfg
{
    void registerSettings() {}
    void frame() {}
    void onFrameInterp(bool) {}
    void reapply() {}
}
#endif
