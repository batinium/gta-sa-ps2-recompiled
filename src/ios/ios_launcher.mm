// [ios] The launcher: the shared C++ one (launcher/, docs/LAUNCHER.md "In an app"), run in the app's own process before the
// game. A thin shim: what the launcher cannot do itself is here, and nothing of its screens, its disc check or its mods
// page: the system's document picker (SDL has no file dialog on iOS), the picked disc's security-scoped bookmark, and
// the handover (the launcher's loop ends, this returns, ios_main.mm goes on into the game in the same process).
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "../../launcher/embed.h"
#include "ios/ios_app.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace
{
    // access to what the player picked in place stays open until the app ends: the game reads the disc all that time
    NSMutableArray<NSURL *> *g_scoped = nil;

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
    if (disc) // found again at the next start, also after the file moved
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
                isDisc = isDisc || [ext.lowercaseString isEqualToString:@"iso"];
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

extern "C" int sa_ios_share_files(const char *const *paths, int count, const char *mime, const char *title); // src/ios/ios_share.mm

namespace
{
    // the launcher's "Report a problem" > Share: the same share sheet the game's Debug capture uses
    int share(void *, const char *const *paths, int count, const char *mime, const char *title)
    {
        return sa_ios_share_files(paths, count, mime, title);
    }
}

namespace sa_ios
{
    bool runLauncher(std::string &discPath)
    {
        // the disc picked last time (or put into Documents) is what the launcher finds first: its access is opened here,
        // and the launcher's own scan of Documents finds a copy of one
        if (NSURL *url = resolveDiscBookmark(); url && [NSFileManager.defaultManager fileExistsAtPath:url.path])
            setenv("SA_ISO", url.path.UTF8String, 0);
        sa_launcher_host host = {};
        host.pick = &pick;
        host.share = &share;
        sa_launcher_result result = {};
        const int code = sa_launcher_run(&host, &result);
        if (code != 0)
        {
            std::fprintf(stderr, "[ios] the launcher could not start (%d)\n", code);
            return false;
        }
        discPath = result.disc;
        return result.play != 0;
    }
}
