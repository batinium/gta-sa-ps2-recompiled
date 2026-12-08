// [sa] See share.h.
#include "platform/share.h"

#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_misc.h>

#include <cstdio>
#include <filesystem>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(__ANDROID__)
namespace sa_android
{
    int shareFiles(const std::vector<std::string> &paths, const char *mime, const char *title); // src/android/share.cpp
}
#elif defined(__APPLE__) && TARGET_OS_IOS
extern "C" int sa_ios_share_files(const char *const *paths, int count, const char *mime, const char *title); // src/ios/ios_share.mm
#endif

namespace platform
{
    bool shareIsSheet()
    {
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IOS)
        return true;
#else
        return false;
#endif
    }

    ShareResult shareFiles(const std::vector<std::string> &paths, const char *mime, const char *title)
    {
        ShareResult r;
        std::vector<std::string> existing;
        for (const std::string &p : paths)
        {
            std::error_code ec;
            if (std::filesystem::is_regular_file(std::filesystem::path(std::u8string(p.begin(), p.end())), ec))
                existing.push_back(p);
        }
        if (existing.empty())
        {
            r.message = "Nothing to share: the file is not there.";
            return r;
        }
#if defined(__ANDROID__)
        if (sa_android::shareFiles(existing, mime, title) > 0)
        {
            r.how = ShareResult::Sheet;
            r.message = "Choose where to send the debug files.";
        }
        else
            r.message = "The share sheet could not be opened for these files.";
        return r;
#elif defined(__APPLE__) && TARGET_OS_IOS
        std::vector<const char *> c;
        for (const std::string &p : existing)
            c.push_back(p.c_str());
        if (sa_ios_share_files(c.data(), static_cast<int>(c.size()), mime ? mime : "*/*", title ? title : ""))
        {
            r.how = ShareResult::Sheet;
            r.message = "Choose where to send the debug files.";
        }
        else
            r.message = "The share sheet could not be opened.";
        return r;
#else
        (void)mime;
        (void)title;
        const std::filesystem::path first(std::u8string(existing[0].begin(), existing[0].end()));
        const std::filesystem::path dir = first.parent_path();
        // the folder opens (the file is in it); the path of the first file is on the clipboard
        std::string url = "file://" + [&] {
            const auto u8 = dir.generic_u8string();
            std::string s(u8.begin(), u8.end());
            if (!s.empty() && s[0] != '/')
                s = "/" + s; // Windows: file:///C:/...
            return s;
        }();
        SDL_SetClipboardText(existing[0].c_str());
        const bool opened = SDL_OpenURL(url.c_str());
        r.how = ShareResult::Folder;
        r.message = std::string(opened ? "Opened the folder; " : "") + "path copied: " + existing[0];
        return r;
#endif
    }
}
