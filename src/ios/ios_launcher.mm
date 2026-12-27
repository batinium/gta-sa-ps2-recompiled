// [ios] The launcher: the shared C++ one (launcher/, docs/LAUNCHER.md "In an app"), run in the app's own process before the
// game. A thin shim: what the launcher cannot do itself is here, and nothing of its screens, its disc check or its mods
// page: the system's document picker (SDL has no file dialog on iOS), the picked disc's security-scoped bookmark, and
// the handover (the launcher's loop ends, this returns, ios_main.mm goes on into the game in the same process).
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "../../launcher/embed.h"
#include "ios/ios_app.h"
#include "ios/game_pack.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace
{
    // access to what the player picked in place stays open until the app ends: the game reads the disc all that time
    NSMutableArray<NSURL *> *g_scoped = nil;
    bool g_multiTitle = false;

    void keepAccess(NSURL *url)
    {
        if (!g_scoped)
            g_scoped = [NSMutableArray array];
        if ([url startAccessingSecurityScopedResource])
            [g_scoped addObject:url];
        else
            std::fprintf(stderr, "[ios] no security-scoped access to %s\n", url.path.UTF8String);
    }

    UIViewController *topViewController()
    {
        UIWindow *found = nil;
        for (UIScene *scene in UIApplication.sharedApplication.connectedScenes)
            if ([scene isKindOfClass:UIWindowScene.class])
                for (UIWindow *w in ((UIWindowScene *)scene).windows)
                    if (!found || w.isKeyWindow)
                        found = w;
        UIViewController *vc = found.rootViewController;
        while (vc.presentedViewController)
            vc = vc.presentedViewController;
        return vc;
    }
}

// one document picker: the launcher's question (a disc, a mod file, a folder) and the callback it waits for
@interface SAPick : NSObject <UIDocumentPickerDelegate>
{
    @public
    sa_launcher_pick_done done;
    void *ctx;
    BOOL inPlace; // opened where it is (the disc: 4.5 GB is never copied); else the system's copy of it (a mod's file)
    BOOL disc;
}
@end

static SAPick *g_pick = nil; // kept: it is the picker's delegate (which holds it weakly)

@implementation SAPick
- (void)finish:(const char *)path
{
    __strong SAPick *keep = self; // the callback may drop the last reference to the picker
    (void)keep;
    sa_launcher_pick_done call = done;
    void *c = ctx;
    g_pick = nil;
    call(c, path);
}

- (void)documentPicker:(UIDocumentPickerViewController *)controller didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls
{
    NSURL *url = urls.firstObject;
    if (!url)
    {
        [self finish:nullptr];
        return;
    }
    if (inPlace)
        keepAccess(url);
    if (disc && !g_multiTitle) // multi-title apps save the bookmark for the title chosen on Play
        sa_ios::saveDiscBookmark(url);
    [self finish:url.path.UTF8String];
}

- (void)documentPickerWasCancelled:(UIDocumentPickerViewController *)controller
{
    [self finish:nullptr];
}
@end

namespace
{
    void pick(void *, int folder, const char *title, const char *extensions, sa_launcher_pick_done done, void *ctx)
    {
        NSMutableArray<UTType *> *types = [NSMutableArray array];
        BOOL isDisc = NO;
        if (folder)
            [types addObject:UTTypeFolder];
        else
        {
            for (NSString *ext in [@(extensions ? extensions : "") componentsSeparatedByString:@";"])
            {
                if (ext.length == 0)
                    continue;
                isDisc = isDisc || [ext.lowercaseString isEqualToString:@"iso"] || [ext.lowercaseString isEqualToString:@"chd"];
                if (UTType *type = [UTType typeWithFilenameExtension:ext])
                    [types addObject:type];
            }
            if (isDisc)
                [types addObject:UTTypeDiskImage];
            [types addObject:UTTypeData]; // some providers don't type .iso or .7z files: let the player choose, the launcher checks
        }
        SAPick *delegate = [SAPick new];
        delegate->done = done;
        delegate->ctx = ctx;
        delegate->inPlace = folder || isDisc;
        delegate->disc = isDisc;
        UIViewController *top = topViewController();
        if (!top)
        {
            done(ctx, nullptr);
            return;
        }
        UIDocumentPickerViewController *picker =
            [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types asCopy:!delegate->inPlace];
        picker.delegate = delegate;
        picker.allowsMultipleSelection = NO;
        if (title && *title)
            picker.title = @(title);
        g_pick = delegate;
        [top presentViewController:picker animated:YES completion:nil];
    }
}

extern "C" int sa_ios_update_get(void *, const char *, char *, size_t, size_t *); // src/ios/ios_https.mm
extern "C" int sa_ios_share_files(const char *const *paths, int count, const char *mime, const char *title); // src/ios/ios_share.mm

namespace
{
    // the launcher's "Report a problem" > Share: the same share sheet the game's Debug capture uses
    int share(void *, const char *const *paths, int count, const char *mime, const char *title)
    {
        return sa_ios_share_files(paths, count, mime, title);
    }
}

namespace
{
    struct TitlePacks
    {
        const std::vector<std::pair<std::string, std::string>> &titles;
        const char *blocked;
    };

    const char *blockedTitle(void *user, const char *title)
    {
        const auto &packs = *static_cast<TitlePacks *>(user);
        for (const auto &entry : packs.titles)
            if (entry.first == title)
                return sa_ios::hasPack(entry.first) ? nullptr : packs.blocked;
        return packs.blocked;
    }
}

namespace sa_ios
{
    bool runLauncherForTitles(const std::vector<std::pair<std::string, std::string>> &titles,
                              const std::string &initial, bool autoplay, const char *blocked,
                              std::string &title, std::string &discPath)
    {
        g_multiTitle = titles.size() > 1;
        if (g_multiTitle)
        {
            for (const auto &entry : titles)
                if (NSURL *url = resolveDiscBookmark(entry.first); url && [NSFileManager.defaultManager fileExistsAtPath:url.path])
                {
                    if (!g_scoped)
                        g_scoped = [NSMutableArray array];
                    [g_scoped addObject:url]; // resolveDiscBookmark has already started access
                    setenv(entry.second.c_str(), url.path.UTF8String, 0);
                }
        }
        else if (!titles.empty())
        {
            if (NSURL *url = resolveDiscBookmark(); url && [NSFileManager.defaultManager fileExistsAtPath:url.path])
                setenv(titles.front().second.c_str(), url.path.UTF8String, 0);
        }
        TitlePacks packs{titles, blocked};
        sa_launcher_host host = {};
        host.pick = &pick;
        host.share = &share;
        host.update_get = &sa_ios_update_get;
        host.blocked = g_multiTitle ? nullptr : blocked;
        host.user = &packs;
        host.blocked_for = g_multiTitle ? &blockedTitle : nullptr;
        host.initial_title = initial.c_str();
        host.autoplay = autoplay ? 1 : 0;
        sa_launcher_result result = {};
        const int code = sa_launcher_run(&host, &result);
        if (code != 0)
        {
            std::fprintf(stderr, "[ios] the launcher could not start (%d)\n", code);
            return false;
        }
        title = result.title;
        discPath = result.disc;
        if (result.play && g_multiTitle && !discPath.empty())
        {
            NSURL *selected = nil;
            for (NSURL *url in g_scoped)
                if ([url.path isEqualToString:@(discPath.c_str())])
                {
                    selected = url;
                    break;
                }
            if (!selected)
                selected = [NSURL fileURLWithPath:@(discPath.c_str())];
            saveDiscBookmark(selected, title);
        }
        return result.play != 0;
    }

    bool runLauncher(std::string &discPath, const char *discEnv, const char *blocked)
    {
        std::string title;
        return runLauncherForTitles({{"", discEnv}}, "", false, blocked, title, discPath);
    }
}
