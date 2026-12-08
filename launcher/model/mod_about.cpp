#include "model/mod_about.h"

#include "game/sa_modmgr_meta.h"

#include <chrono>
#include <map>
#include <mutex>

namespace launcher::modabout
{
    namespace
    {
        struct Cached
        {
            About about;
            std::chrono::steady_clock::time_point at;
        };
        std::mutex g_mutex;
        std::map<std::string, Cached> g_cache;
    }

    const About &read(const std::filesystem::path &modFolder)
    {
        namespace meta = gtasa::modmgr::meta;
        static const About none;
        if (modFolder.empty())
            return none;
        const std::string key = modFolder.string();
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_cache.find(key);
        if (it != g_cache.end() && now - it->second.at < std::chrono::seconds(3))
            return it->second.about;
        About a;
        try
        {
            const std::filesystem::path ini = modFolder / "mod.ini";
            a.source = meta::iniGet(ini, "description_source");
            for (const std::string &e : meta::splitCommas(meta::iniGet(ini, "edited")))
                if (e == "description")
                    a.descEdited = true;
            meta::About raw;
            if (meta::readAbout(modFolder, raw))
            {
                a.readmeName = raw.source;
                a.readme = meta::trimmed(raw.readme);
                if (a.readme.size() > kReadmeMax)
                {
                    a.readmeCut = true;
                    size_t cut = kReadmeMax;
                    while (cut > 0 && (static_cast<unsigned char>(a.readme[cut]) & 0xC0) == 0x80)
                        --cut;
                    const size_t nl = a.readme.rfind('\n', cut);
                    if (nl != std::string::npos && nl > kReadmeMax / 2)
                        cut = nl;
                    a.readme.resize(cut);
                }
            }
        }
        catch (...)
        {
        }
        Cached &c = g_cache[key];
        c.about = std::move(a);
        c.at = now;
        return c.about; // std::map nodes are stable; a refresh after 3 s overwrites in place (the UI thread is the only reader)
    }

    std::string shortened(const std::string &text, size_t maxChars)
    {
        std::string flat;
        for (char c : text)
            flat += (c == '\n' || c == '\t') ? ' ' : c;
        flat = gtasa::modmgr::meta::trimmed(flat);
        return flat.size() <= maxChars ? flat : gtasa::modmgr::meta::cutAtWord(flat, maxChars);
    }
}
