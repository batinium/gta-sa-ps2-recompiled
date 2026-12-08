// The launcher's OS pieces on iOS: the app's sandbox folders and the system language. Objective-C++ with ARC. The rest a
// phone shares (opening a link, the clipboard, keeping the screen awake) is SDL3's, in system_sdl_common.cpp. Built only
// for iOS (the phone build, docs/LAUNCHER.md).
#include "system.h"

#import <Foundation/Foundation.h>

#include <mach-o/dyld.h>

namespace fs = std::filesystem;

namespace launcher
{
    namespace
    {
        fs::path searchPath(NSSearchPathDirectory dir)
        {
            @autoreleasepool
            {
                NSArray<NSString *> *found = NSSearchPathForDirectoriesInDomains(dir, NSUserDomainMask, YES);
                if (found.count > 0)
                    return fs::path([found.firstObject UTF8String]);
            }
            return fs::path([NSHomeDirectory() UTF8String]);
        }
    }

    fs::path exePath()
    {
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::string buffer(size, '\0');
        if (_NSGetExecutablePath(buffer.data(), &size) != 0)
            return {};
        return fs::path(buffer.c_str());
    }

    // The sandbox: Documents (shown in the Files app when the app asks for it) and Library/Application Support (private).
    // The desktop's Desktop and Downloads are inside Documents here.
    fs::path knownFolder(Folder which)
    {
        switch (which)
        {
        case Folder::LocalAppData: return searchPath(NSApplicationSupportDirectory);
        case Folder::Documents:
        case Folder::Desktop: return searchPath(NSDocumentDirectory);
        case Folder::Downloads: return searchPath(NSDocumentDirectory) / "Downloads";
        }
        return searchPath(NSDocumentDirectory);
    }

    std::string systemLanguage()
    {
        @autoreleasepool
        {
            NSString *first = [[NSLocale preferredLanguages] firstObject];
            return first ? std::string([first UTF8String]) : std::string("en");
        }
    }
}
