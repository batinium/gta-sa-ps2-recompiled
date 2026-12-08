#include "documents.h"

#include <map>
#include <mutex>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace launcher::documents
{
    namespace fs = std::filesystem;

    namespace
    {
        std::mutex g_lock;
        Hooks g_hooks;
        std::map<std::string, int> g_open; // address -> descriptor

        void closeLocked()
        {
#ifndef _WIN32
            for (auto &entry : g_open)
                ::close(entry.second);
#endif
            g_open.clear();
        }
    }

    void setHooks(Hooks hooks)
    {
        std::lock_guard<std::mutex> lock(g_lock);
        closeLocked();
        g_hooks = std::move(hooks);
    }

    bool isUri(const std::string &text)
    {
        const size_t colon = text.find("://");
        if (colon == std::string::npos || colon == 0)
            return false;
        for (size_t i = 0; i < colon; ++i)
        {
            const char c = text[i];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'))
                return false;
        }
        return true;
    }

    fs::path openable(const fs::path &p)
    {
#ifdef _WIN32
        return p;
#else
        const std::string text = p.string(); // as written: libstdc++'s generic_string() turns "//" into "/"
        if (!isUri(text))
            return p;
        std::lock_guard<std::mutex> lock(g_lock);
        if (!g_hooks.openFd)
            return p;
        if (const auto it = g_open.find(text); it != g_open.end())
        {
            ::close(it->second); // asked again: a fresh descriptor, so the file is read from its start
            g_open.erase(it);
        }
        const int fd = g_hooks.openFd(text);
        if (fd < 0)
            return p;
        g_open[text] = fd;
        return fs::path("/proc/self/fd/" + std::to_string(fd));
#endif
    }

    std::string displayName(const fs::path &p)
    {
        const std::string text = p.string(); // as written: libstdc++'s generic_string() turns "//" into "/"
        if (!isUri(text))
            return p.filename().string();
        std::string name;
        {
            std::lock_guard<std::mutex> lock(g_lock);
            if (g_hooks.name)
                name = g_hooks.name(text);
        }
        if (!name.empty())
            return name;
        const size_t slash = text.find_last_of("/:");
        return slash == std::string::npos ? text : text.substr(slash + 1);
    }

    void closeAll()
    {
        std::lock_guard<std::mutex> lock(g_lock);
        closeLocked();
    }
}
