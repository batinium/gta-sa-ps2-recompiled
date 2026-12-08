// [ios] RETIRED: the UIKit launcher (a view controller over the SDL window: the disc, choosing or copying one, Mods, Play).
// The shared C++ launcher (launcher/, ios_launcher.mm) replaced it; this stays only behind -DSA_IOS_LEGACY_LAUNCHER=ON
// (`tools/ios.py build --legacy-launcher`) until the new one is verified on a device, and is then deleted (docs/IOS.md,
// docs/PLATFORM_RULES.md rule 7).
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <SDL3/SDL.h>

#include "disc/iso_image.h"
#include "ios/ios_app.h"

#include <os/proc.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

namespace
{
    constexpr const char *kElfName = "SLUS_209.46"; // the USA disc the recompiled code was made from (main.cpp checks its sha1)

    // The disc as the launcher shows it
    struct Disc
    {
        std::string path;
        std::string label;   // its name and size
        std::string status;  // what was found on it, or why it can't be used
        bool usable = false;
        NSURL *scoped = nil; // the picked file, its security-scoped access started (kept until the app ends)
    };

    void checkDisc(Disc &d)
    {
        NSDictionary *attrs = [NSFileManager.defaultManager attributesOfItemAtPath:@(d.path.c_str()) error:nil];
        const double gb = attrs ? [attrs fileSize] / 1e9 : 0.0;
        char size[32];
        std::snprintf(size, sizeof(size), "  (%.2f GB)", gb);
        d.label = std::string(@(d.path.c_str()).lastPathComponent.UTF8String) + size;
        gtasa::IsoImage iso;
        if (!iso.open(d.path))
        {
            d.status = "Can't open it: " + iso.error();
            d.usable = false;
            return;
        }
        gtasa::IsoEntry entry;
        if (!iso.find(kElfName, entry))
        {
            d.status = std::string("Not the USA disc (no ") + kElfName + " on it)";
            d.usable = false;
            return;
        }
        d.status = std::string("USA disc (") + kElfName + ")";
        d.usable = true;
    }

    std::string firstIsoInDocuments()
    {
        NSString *docs = @(sa_ios::documentsDir().c_str());
        for (NSString *name in [NSFileManager.defaultManager contentsOfDirectoryAtPath:docs error:nil])
            if ([name.pathExtension.lowercaseString isEqualToString:@"iso"])
                return [docs stringByAppendingPathComponent:name].UTF8String;
        return {};
    }

    Disc findDisc()
    {
        Disc d;
        if (NSURL *url = sa_ios::resolveDiscBookmark(); url && [NSFileManager.defaultManager fileExistsAtPath:url.path])
        {
            d.path = url.path.UTF8String;
            d.scoped = url;
        }
        else if (std::string local = firstIsoInDocuments(); !local.empty())
            d.path = local;
        if (d.path.empty())
        {
            d.status = "No disc yet: choose your disc image (.iso)";
            return d;
        }
        checkDisc(d);
        return d;
    }
}

@interface SALauncher : UIViewController <UIDocumentPickerDelegate>
@property(nonatomic) BOOL play;
@property(nonatomic) BOOL copying;
@end

@implementation SALauncher
{
    Disc _disc;
    UILabel *_discLabel, *_statusLabel, *_infoLabel;
    UIButton *_playButton, *_chooseButton, *_copyButton, *_forgetButton, *_modsButton;
    BOOL _pickToCopy;
}

- (Disc &)disc { return _disc; }

- (UIButton *)button:(NSString *)title primary:(BOOL)primary action:(SEL)action
{
    UIButtonConfiguration *c = primary ? UIButtonConfiguration.filledButtonConfiguration : UIButtonConfiguration.grayButtonConfiguration;
    c.title = title;
    c.buttonSize = UIButtonConfigurationSizeLarge;
    c.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    UIButton *b = [UIButton buttonWithConfiguration:c primaryAction:nil];
    [b addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    return b;
}

- (UILabel *)label:(CGFloat)size weight:(UIFontWeight)weight
{
    UILabel *l = [UILabel new];
    l.font = [UIFont systemFontOfSize:size weight:weight];
    l.textColor = UIColor.whiteColor;
    l.numberOfLines = 0;
    l.textAlignment = NSTextAlignmentCenter;
    return l;
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark; // light text and grey buttons on the dark background
    self.view.backgroundColor = [UIColor colorWithRed:0.06 green:0.07 blue:0.09 alpha:1];
    UILabel *title = [self label:34 weight:UIFontWeightBold];
    title.text = @"GTA San Andreas Recompiled";
    UILabel *sub = [self label:15 weight:UIFontWeightRegular];
    sub.textColor = UIColor.secondaryLabelColor;
    sub.text = @"Your own disc, played natively. Nothing from the disc is copied unless you choose to.";
    _discLabel = [self label:20 weight:UIFontWeightSemibold];
    _statusLabel = [self label:16 weight:UIFontWeightRegular];
    _infoLabel = [self label:13 weight:UIFontWeightRegular];
    _infoLabel.textColor = UIColor.tertiaryLabelColor;
    _playButton = [self button:@"Play" primary:YES action:@selector(onPlay)];
    _chooseButton = [self button:@"Choose disc image…" primary:NO action:@selector(onChoose)];
    _copyButton = [self button:@"Copy a disc into the app…" primary:NO action:@selector(onCopy)];
    _forgetButton = [self button:@"Forget this disc" primary:NO action:@selector(onForget)];
    _modsButton = [self button:@"Mods…" primary:NO action:@selector(onMods)]; // ios_mods.mm
    UIStackView *buttons = [[UIStackView alloc] initWithArrangedSubviews:@[ _chooseButton, _copyButton, _forgetButton, _modsButton ]];
    buttons.axis = UILayoutConstraintAxisHorizontal;
    buttons.spacing = 12;
    UIStackView *stack = [[UIStackView alloc] initWithArrangedSubviews:@[ title, sub, _discLabel, _statusLabel, _playButton,
                                                                          buttons, _infoLabel ]];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.alignment = UIStackViewAlignmentCenter;
    stack.spacing = 18;
    [stack setCustomSpacing:36 afterView:sub];
    [stack setCustomSpacing:28 afterView:_statusLabel];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:stack];
    UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [stack.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
        [stack.centerYAnchor constraintEqualToAnchor:safe.centerYAnchor],
        [stack.widthAnchor constraintLessThanOrEqualToAnchor:safe.widthAnchor multiplier:0.9],
        [_playButton.widthAnchor constraintGreaterThanOrEqualToConstant:260],
    ]];
    [self refresh];
}

- (void)refresh
{
    _discLabel.text = _disc.path.empty() ? @"No disc" : @(_disc.label.c_str());
    _statusLabel.text = @(_disc.status.c_str());
    _statusLabel.textColor = _disc.usable ? UIColor.systemGreenColor : UIColor.systemOrangeColor;
    _playButton.enabled = _disc.usable && !self.copying;
    _forgetButton.hidden = _disc.scoped == nil;
    _chooseButton.enabled = _copyButton.enabled = !self.copying;
    const double mem = sa_ios::availableMemoryMb(); // 0 in the simulator (no limit there)
    NSString *memText = mem > 0 ? [NSString stringWithFormat:@"Memory the system allows this app now: %.1f GB.", mem / 1024.0]
                                : @"Memory limit: none reported (simulator).";
    _infoLabel.text = [NSString stringWithFormat:@"Saves and settings stay in this app (deleting the app deletes them). "
                                                  "Files app: On My iPad > %@ holds the logs, env.txt and mods/.\n%@ "
                                                  "Mods (experimental): %s.",
                                                 [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleDisplayName"], memText,
                                                 sa_ios::modsLine().c_str()];
}

- (void)setDisc:(Disc)d
{
    if (_disc.scoped && _disc.scoped != d.scoped)
        [_disc.scoped stopAccessingSecurityScopedResource];
    _disc = d;
    [self refresh];
}

- (void)onPlay { self.play = YES; }

- (void)onMods
{
    __weak SALauncher *weakSelf = self;
    sa_ios::showModsMenu((__bridge void *)self, (__bridge void *)_modsButton, ^{ [weakSelf refresh]; });
}

- (void)presentPicker:(BOOL)asCopy
{
    _pickToCopy = asCopy;
    NSMutableArray<UTType *> *types = [NSMutableArray array];
    if (UTType *iso = [UTType typeWithFilenameExtension:@"iso"])
        [types addObject:iso];
    [types addObject:UTTypeDiskImage];
    [types addObject:UTTypeData]; // some providers don't type .iso files
    UIDocumentPickerViewController *picker = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types
                                                                                                         asCopy:asCopy];
    picker.delegate = self;
    picker.allowsMultipleSelection = NO;
    [self presentViewController:picker animated:YES completion:nil];
}

- (void)onChoose { [self presentPicker:NO]; }
- (void)onCopy { [self presentPicker:YES]; }

- (void)onForget
{
    sa_ios::forgetDiscBookmark();
    [self setDisc:findDisc()];
}

- (void)documentPicker:(UIDocumentPickerViewController *)controller didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls
{
    NSURL *url = urls.firstObject;
    if (!url)
        return;
    if (_pickToCopy)
    {
        // the system made a temporary copy: moved into Documents (the same volume, so no second copy of 4.5 GB)
        NSString *dest = [@(sa_ios::documentsDir().c_str()) stringByAppendingPathComponent:url.lastPathComponent];
        [NSFileManager.defaultManager removeItemAtPath:dest error:nil];
        NSError *err = nil;
        if (![NSFileManager.defaultManager moveItemAtPath:url.path toPath:dest error:&err])
        {
            Disc d;
            d.status = std::string("Copy failed: ") + err.localizedDescription.UTF8String;
            [self setDisc:d];
            return;
        }
        sa_ios::forgetDiscBookmark();
        Disc d;
        d.path = dest.UTF8String;
        checkDisc(d);
        [self setDisc:d];
        return;
    }
    if (![url startAccessingSecurityScopedResource])
        std::fprintf(stderr, "[ios] picked disc: no security-scoped access to %s\n", url.path.UTF8String);
    sa_ios::saveDiscBookmark(url);
    Disc d;
    d.path = url.path.UTF8String;
    d.scoped = url;
    checkDisc(d);
    [self setDisc:d];
}
@end

namespace sa_ios
{
    bool runLauncher(std::string &discPath)
    {
        SDL_Window *window = SDL_CreateWindow("GTA San Andreas Recompiled", 0, 0,
                                              SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!window)
        {
            std::fprintf(stderr, "[ios] launcher window: %s\n", SDL_GetError());
            return false;
        }
        UIWindow *ui = (__bridge UIWindow *)SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                                    SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr);
        SALauncher *launcher = [SALauncher new];
        [launcher setDisc:findDisc()];
        UIViewController *root = ui.rootViewController;
        [root addChildViewController:launcher];
        launcher.view.frame = root.view.bounds;
        launcher.view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        [root.view addSubview:launcher.view];
        [launcher didMoveToParentViewController:root];
        std::fprintf(stderr, "[ios] launcher: %s - %s\n", launcher.disc.path.c_str(), launcher.disc.status.c_str());

        bool quit = false;
        while (!launcher.play && !quit)
        {
            SDL_Event e;
            while (SDL_PollEvent(&e))
                if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_TERMINATING)
                    quit = true;
            SDL_Delay(16);
        }
        discPath = launcher.disc.path;
        static NSURL *keep = nil; // the picked disc's access stays open: the game reads it until the app ends
        keep = launcher.disc.scoped;
        [launcher willMoveToParentViewController:nil];
        [launcher.view removeFromSuperview];
        [launcher removeFromParentViewController];
        SDL_DestroyWindow(window);
        return !quit;
    }
}
