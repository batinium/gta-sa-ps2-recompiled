// [ios] The app shell (ios_app.h): the app's folders, the memory it may use, and the picked disc's bookmark. The launcher
// screen is the shared one (ios_launcher.mm); the old UIKit launcher is ios_launcher_legacy.mm.
//
// The disc image is never copied unless the player asks: the document picker opens it in place (iCloud Drive, On My
// iPad, a USB drive) and a security-scoped bookmark to it is kept in Library/Application Support/GTASARecomp, so it is
// found again at the next start. A disc in the app's Documents folder (put there with the Files app or
// `tools/ios.py push-disc`) is used when no disc was picked.
#import <Foundation/Foundation.h>
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#import <UIKit/UIKit.h>

#include "ios/ios_app.h"

#include <os/proc.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace
{
    std::string ensureDir(NSSearchPathDirectory which, NSString *sub)
    {
        NSURL *url = [NSFileManager.defaultManager URLsForDirectory:which inDomains:NSUserDomainMask].firstObject;
        if (sub)
            url = [url URLByAppendingPathComponent:sub isDirectory:YES];
        [NSFileManager.defaultManager createDirectoryAtURL:url withIntermediateDirectories:YES attributes:nil error:nil];
        return url.path.UTF8String;
    }
}

namespace sa_ios
{
    std::string documentsDir()
    {
        static const std::string dir = ensureDir(NSDocumentDirectory, nil);
        return dir;
    }

    std::string supportDir()
    {
        static const std::string dir = ensureDir(NSApplicationSupportDirectory, @"GTASARecomp");
        return dir;
    }

    double availableMemoryMb() { return static_cast<double>(os_proc_available_memory()) / (1024.0 * 1024.0); }

    std::string modsDir()
    {
        static const std::string dir = [] {
            const char *env = sa_env::nonEmpty("SA_MODS_DIR");
            const std::string d = env ? std::string(env) : documentsDir() + "/mods";
            // mods/ and its inbox mods/_install exist from the first start, so the Files app shows them before an install
            [NSFileManager.defaultManager createDirectoryAtPath:@((d + "/_install").c_str()) withIntermediateDirectories:YES attributes:nil error:nil];
            return d;
        }();
        return dir;
    }

    std::string discBookmarkPath() { return supportDir() + "/disc.bookmark"; }

    NSURL *resolveDiscBookmark()
    {
        NSData *data = [NSData dataWithContentsOfFile:@(discBookmarkPath().c_str())];
        if (!data)
            return nil;
        BOOL stale = NO;
        NSError *err = nil;
        NSURL *url = [NSURL URLByResolvingBookmarkData:data options:0 relativeToURL:nil bookmarkDataIsStale:&stale error:&err];
        if (!url)
        {
            std::fprintf(stderr, "[ios] disc bookmark: %s\n", err.localizedDescription.UTF8String);
            return nil;
        }
        if (![url startAccessingSecurityScopedResource])
            std::fprintf(stderr, "[ios] disc bookmark: no access to %s (picked again?)\n", url.path.UTF8String);
        if (stale) // moved or renamed: renewed while access is open
        {
            NSData *fresh = [url bookmarkDataWithOptions:0 includingResourceValuesForKeys:nil relativeToURL:nil error:nil];
            [fresh writeToFile:@(discBookmarkPath().c_str()) atomically:YES];
        }
        return url;
    }

    bool saveDiscBookmark(NSURL *url)
    {
        NSError *err = nil;
        NSData *bookmark = [url bookmarkDataWithOptions:0 includingResourceValuesForKeys:nil relativeToURL:nil error:&err];
        if (!bookmark)
        {
            std::fprintf(stderr, "[ios] disc bookmark not saved: %s\n", err.localizedDescription.UTF8String);
            return false;
        }
        return [bookmark writeToFile:@(discBookmarkPath().c_str()) atomically:YES];
    }

    void forgetDiscBookmark() { [NSFileManager.defaultManager removeItemAtPath:@(discBookmarkPath().c_str()) error:nil]; }
}
