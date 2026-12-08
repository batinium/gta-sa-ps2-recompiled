// [ios] RETIRED with the UIKit launcher (ios_launcher_legacy.mm; built only with SA_IOS_LEGACY_LAUNCHER): its Mods
// button (ios_app.h, docs/MODS.md "On Android and iPad"): install a mod from the document picker
// (a .zip, a folder, or one mod file, opened in place), switch installed mods on / off, remove one. A thin shim: the
// checks, the layout, the list and the switch are the shared installer's (src/game/sa_mod_install.h), the same code the
// Android launcher calls. The mods folder is Documents/mods, so the Files app shows it too and a mod folder can simply be
// dropped there.
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "game/sa_mod_install.h"
#include "ios/ios_app.h"
#include "platform/platform.h"

#include <cstdlib>
#include <string>
#include <vector>

namespace mi = gtasa::modinstall;

namespace
{
    NSString *const kWarning =
        @"Mods are experimental on phones and tablets.\n\n"
         "• A mod changes the game's models, textures, data or scripts. It can make the game look wrong, crash, or run out of "
         "memory: an iPad has far less memory for the game than a PC.\n"
         "• PC-format models are drawn by this app in place of the game's own; big model packs cost memory and speed.\n"
         "• CLEO scripts run through an experimental, checked layer; many PC scripts need commands it doesn't have.\n"
         "• Programs and plug-ins in a mod (.asi, .dll, .exe, libraries) are never installed or run.\n"
         "• Install mods only from sources you trust. Your saves and the disc are not changed.\n\n"
         "The mods folder is in the Files app: On My iPad > GTA SA Recomp > mods. Changes apply the next time the game starts.";

    mi::Result installPath(const std::string &path, const std::string &name)
    {
        mi::Options o;
        o.sourceName = name;
        o.inflate = [](const uint8_t *d, size_t n, size_t limit, std::vector<uint8_t> &out) { return platform::inflate(d, n, true, limit, out); };
        return mi::install(path, sa_ios::modsDir(), o);
    }

    void alert(UIViewController *vc, NSString *title, NSString *text)
    {
        UIAlertController *a = [UIAlertController alertControllerWithTitle:title message:text preferredStyle:UIAlertControllerStyleAlert];
        [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
        [vc presentViewController:a animated:YES completion:nil];
    }
}

@interface SAModsMenu : NSObject <UIDocumentPickerDelegate>
@property(nonatomic, weak) UIViewController *host;
@property(nonatomic, copy) void (^changed)(void);
@end

@implementation SAModsMenu

- (void)sheet:(UIAlertController *)a from:(UIView *)anchor
{
    a.popoverPresentationController.sourceView = anchor; // iPad: an action sheet needs an anchor
    a.popoverPresentationController.sourceRect = anchor.bounds;
    [self.host presentViewController:a animated:YES completion:nil];
}

- (void)showFrom:(UIView *)anchor
{
    const std::vector<mi::ModEntry> mods = mi::list(sa_ios::modsDir());
    NSString *where = @"Files app > On My iPad > GTA SA Recomp > mods: copy .zip / .7z / .rar files (or mod folders) into mods/_install "
                       "and they install when the game starts.";
    NSString *head = mods.empty() ? [@"No mods installed yet.\n" stringByAppendingString:where]
                                  : [NSString stringWithFormat:@"%zu installed. Tap one to switch it on or off (applies the next time the game "
                                                                "starts).\n%@", mods.size(), where];
    UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Mods (experimental)" message:head
                                                        preferredStyle:UIAlertControllerStyleActionSheet];
    [a addAction:[UIAlertAction actionWithTitle:@"Install a mod…" style:UIAlertActionStyleDefault handler:^(UIAlertAction *) {
           [self warnThenPick];
       }]];
    for (const mi::ModEntry &m : mods)
    {
        const std::string name = m.name; // copies: the block keeps them, not the list
        const bool wasOn = m.enabled;
        NSString *t = [NSString stringWithFormat:@"%@ %@", wasOn ? @"●" : @"○", @(m.title.c_str())];
        [a addAction:[UIAlertAction actionWithTitle:t style:UIAlertActionStyleDefault handler:^(UIAlertAction *) {
               std::string err;
               if (!mi::setEnabled(sa_ios::modsDir(), name, !wasOn, err))
                   alert(self.host, @"Not changed", @(err.c_str()));
               if (self.changed)
                   self.changed();
           }]];
    }
    if (!mods.empty())
        [a addAction:[UIAlertAction actionWithTitle:@"Remove a mod…" style:UIAlertActionStyleDestructive handler:^(UIAlertAction *) {
               [self removeFrom:anchor];
           }]];
    [a addAction:[UIAlertAction actionWithTitle:@"About mods" style:UIAlertActionStyleDefault handler:^(UIAlertAction *) {
           alert(self.host, @"Mods (experimental)", kWarning);
       }]];
    [a addAction:[UIAlertAction actionWithTitle:@"Close" style:UIAlertActionStyleCancel handler:nil]];
    [self sheet:a from:anchor];
}

- (void)removeFrom:(UIView *)anchor
{
    UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Remove which mod?" message:nil
                                                        preferredStyle:UIAlertControllerStyleActionSheet];
    for (const mi::ModEntry &m : mi::list(sa_ios::modsDir()))
    {
        const std::string name = m.name;
        NSString *title = @(m.title.c_str());
        [a addAction:[UIAlertAction actionWithTitle:title style:UIAlertActionStyleDestructive handler:^(UIAlertAction *) {
               UIAlertController *c = [UIAlertController
                   alertControllerWithTitle:[NSString stringWithFormat:@"Remove %@?", title]
                                    message:@"Its folder is deleted from the app. This can't be undone (install it again to get it back)."
                             preferredStyle:UIAlertControllerStyleAlert];
               [c addAction:[UIAlertAction actionWithTitle:@"Remove" style:UIAlertActionStyleDestructive handler:^(UIAlertAction *) {
                      std::string err;
                      if (!mi::remove(sa_ios::modsDir(), name, err))
                          alert(self.host, @"Not removed", @(err.c_str()));
                      if (self.changed)
                          self.changed();
                  }]];
               [c addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
               [self.host presentViewController:c animated:YES completion:nil];
           }]];
    }
    [a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
    [self sheet:a from:anchor];
}

- (void)warnThenPick
{
    NSUserDefaults *d = NSUserDefaults.standardUserDefaults;
    if ([d boolForKey:@"mods.warned"])
    {
        [self pick];
        return;
    }
    UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Mods (experimental)" message:kWarning
                                                        preferredStyle:UIAlertControllerStyleAlert];
    [a addAction:[UIAlertAction actionWithTitle:@"Choose a mod" style:UIAlertActionStyleDefault handler:^(UIAlertAction *) {
           [d setBool:YES forKey:@"mods.warned"];
           [self pick];
       }]];
    [a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
    [self.host presentViewController:a animated:YES completion:nil];
}

- (void)pick
{
    NSArray<UTType *> *types = @[ UTTypeZIP, UTTypeFolder, UTTypeData ];
    UIDocumentPickerViewController *p = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types asCopy:NO];
    p.delegate = self;
    p.allowsMultipleSelection = YES;
    [self.host presentViewController:p animated:YES completion:nil];
}

- (void)documentPicker:(UIDocumentPickerViewController *)controller didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls
{
    NSArray<NSURL *> *picked = [urls copy];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSMutableString *report = [NSMutableString string];
        BOOL any = NO;
        for (NSURL *url in picked)
        {
            const BOOL scoped = [url startAccessingSecurityScopedResource];
            const mi::Result r = installPath(url.path.UTF8String, url.lastPathComponent.UTF8String);
            if (scoped)
                [url stopAccessingSecurityScopedResource];
            any |= r.ok;
            [report appendFormat:@"%@%s\n\n", picked.count > 1 ? [url.lastPathComponent stringByAppendingString:@": "] : @"", r.message.c_str()];
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            alert(self.host, any ? @"Mod installed" : @"The mod was not installed",
                  [report stringByAppendingString:any ? @"It is on, and applies the next time the game starts." : @""]);
            if (self.changed)
                self.changed();
        });
    });
}
@end

namespace sa_ios
{
    std::string modsLine()
    {
        const std::vector<mi::ModEntry> mods = mi::list(modsDir());
        size_t on = 0;
        for (const mi::ModEntry &m : mods)
            on += m.enabled;
        return mods.empty() ? "No mods" : std::to_string(mods.size()) + " mods, " + std::to_string(on) + " on";
    }

    void showModsMenu(void *viewController, void *anchorView, void (^changed)(void))
    {
        static SAModsMenu *menu = nil; // kept: it is the document picker's delegate
        if (!menu)
            menu = [SAModsMenu new];
        menu.host = (__bridge UIViewController *)viewController;
        menu.changed = changed;
        [menu showFrom:(__bridge UIView *)anchorView];
    }
}
