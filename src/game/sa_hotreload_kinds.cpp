#include "game/sa_hotreload_kinds.h"

#include "game/sa_addr.h"
#include "util/env.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <map>
#include <mutex>

namespace gtasa::hotreload
{
    namespace
    {
        namespace hr = ::gtasa::addr::hotreload;
        std::atomic<bool> g_on{true};
        std::mutex g_mutex;
        std::map<std::string, std::string> g_failed; // upper-case path -> why
        std::string g_disabledWhy;
        std::atomic<bool> g_disabled{false};

        std::string pathKey(const std::string &p)
        {
            std::string s;
            for (char c : p)
                s += c == '\\' ? '/' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            return s;
        }
    }

    const std::vector<Kind> &kinds()
    {
        static const std::vector<Kind> k = {
            {"handling", "DATA/HANDLING.CFG", "handling", hr::kFnLoadHandling, hr::kHandlingMgr, true},
            {"weapon", "DATA/WEAPON.DAT", "weapon data", hr::kFnLoadWeaponData, 0, true},
            {"pedstats", "DATA/PEDSTATS.DAT", "ped stats", hr::kFnLoadPedStats, 0, true},
            {"melee", "DATA/MELEE.DAT", "melee", hr::kFnLoadMelee, 0, false},
            {"timecyc", "DATA/TIMECYC.DAT", "sky colours", hr::kFnLoadTimecyc, 0, false},
            {"popcycle", "DATA/POPCYCLE.DAT", "population", hr::kFnLoadPopcycle, 0, false},
        };
        return k;
    }

    const Kind *byName(const std::string &name)
    {
        for (const Kind &k : kinds())
            if (pathKey(k.name) == pathKey(name))
                return &k;
        return nullptr;
    }

    const Kind *byPath(const std::string &discPath)
    {
        const std::string n = pathKey(discPath);
        for (const Kind &k : kinds())
            if (n == k.discPath)
                return &k;
        return nullptr;
    }

    void setLiveEnabled(bool on) { g_on = on; }
    bool liveEnabled() { return g_on.load() && !g_disabled.load(); }

    bool isLive(const std::string &discPath)
    {
        if (!liveEnabled())
            return false;
        const Kind *k = byPath(discPath);
        if (!k || (!k->verified && !sa_env::is1("SA_HOTRELOAD_ALL")))
            return false;
        return !reloadFailed(discPath);
    }

    void markFailed(const std::string &discPath, const std::string &why)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_failed[pathKey(discPath)] = why;
    }
    void clearFailed(const std::string &discPath)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_failed.erase(pathKey(discPath));
    }
    bool reloadFailed(const std::string &discPath)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_failed.count(pathKey(discPath)) != 0;
    }
    std::string failedWhy(const std::string &discPath)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_failed.find(pathKey(discPath));
        return it == g_failed.end() ? std::string() : it->second;
    }
    void disableForRun(const std::string &why)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_disabledWhy = why;
        g_disabled = true;
    }
    bool disabledForRun() { return g_disabled.load(); }
    std::string disabledWhy()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_disabledWhy;
    }
}
