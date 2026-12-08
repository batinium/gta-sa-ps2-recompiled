// [ios] The share sheet for files (platform/share.h): a UIActivityViewController over the topmost view controller, as a popover
// on an iPad (it crashes without a source view there). A shim: it only names the files and shows the system's sheet.
#import <UIKit/UIKit.h>

#include <dispatch/dispatch.h>

namespace
{
    UIViewController *topController()
    {
        UIWindow *window = nil;
        for (UIScene *scene in UIApplication.sharedApplication.connectedScenes)
        {
            if (![scene isKindOfClass:UIWindowScene.class] || scene.activationState != UISceneActivationStateForegroundActive)
                continue;
            for (UIWindow *w in static_cast<UIWindowScene *>(scene).windows)
                if (w.isKeyWindow)
                    window = w;
            if (!window)
                window = static_cast<UIWindowScene *>(scene).windows.firstObject;
        }
        UIViewController *vc = window.rootViewController;
        while (vc.presentedViewController)
            vc = vc.presentedViewController;
        return vc;
    }
}

namespace
{
    // main thread: the sheet, or false when there is nothing to show it over
    bool present(NSArray<NSURL *> *urls, NSString *subject)
    {
        UIViewController *top = topController();
        if (!top)
            return false;
        UIActivityViewController *sheet = [[UIActivityViewController alloc] initWithActivityItems:urls applicationActivities:nil];
        [sheet setValue:subject forKey:@"subject"];
        UIPopoverPresentationController *popover = sheet.popoverPresentationController;
        if (popover)
        {
            popover.sourceView = top.view;
            popover.sourceRect = CGRectMake(CGRectGetMidX(top.view.bounds), CGRectGetMidY(top.view.bounds), 1, 1);
            popover.permittedArrowDirections = 0;
        }
        [top presentViewController:sheet animated:YES completion:nil];
        return true;
    }
}

// 1 when the sheet is up (or queued to the main thread), 0 when there is nothing to show it over. Any thread.
extern "C" int sa_ios_share_files(const char *const *paths, int count, const char *mime, const char *title)
{
    (void)mime; // the system derives the types from the files
    NSMutableArray<NSURL *> *urls = [NSMutableArray array];
    for (int i = 0; i < count; ++i)
        [urls addObject:[NSURL fileURLWithPath:@(paths[i])]];
    if (urls.count == 0)
        return 0;
    NSString *subject = title && *title ? @(title) : @"GTA San Andreas Recompiled: debug files";
    if (NSThread.isMainThread)
        return present(urls, subject) ? 1 : 0;
    dispatch_async(dispatch_get_main_queue(), ^{ present(urls, subject); });
    return 1;
}
