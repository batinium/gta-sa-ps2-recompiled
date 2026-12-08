// [sa] IPADKBD: the launcher's SDL window on iOS, let go of cleanly before the game makes its own in the same process
// (platform_sdl3.h, releaseWindowForHandover). Objective-C++ with ARC, built only for iOS (launcher/CMakeLists.txt).
//
// Why: SDL's UIKit view controller (SDL_uikitviewcontroller, SDL 3.4.18) observes the system's keyboard notifications and
// keeps a plain pointer to its SDL_Window; -updateKeyboard reads window->internal. SDL_DestroyWindow frees the SDL_Window
// but leaves the controller registered, so a controller that outlives its window (UIKit still holds it: the hidden text
// field kept as first responder, an appearance transition in flight) crashes on the next keyboard notification. iPad
// Pro M4, LTO27: SIGSEGV in -[SDL_uikitviewcontroller updateKeyboard] 22 s into the game (build/scratch/ipad_crash_1204).
// Here, before the window goes: the text field gives up the keyboard, a sheet still up is closed, and the controller stops
// observing the keyboard; a weak reference reports whether it was still alive 2 s into the game.
#include "platform/platform_sdl3.h"

#include <SDL3/SDL.h>

#import <UIKit/UIKit.h>

#include <cstdio>

namespace platform::sdl3
{
    void releaseWindowForHandover(SDL_Window *window, bool release)
    {
        if (!window)
            return;
        UIWindow *uiwindow = (__bridge UIWindow *)SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                                          SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr);
        UIViewController *vc = uiwindow.rootViewController;
        if (!vc)
            return;
        if (release)
        {
            [uiwindow endEditing:YES]; // the hidden text field resigns: the keyboard is not left on a window that is going
            if (vc.presentedViewController) // a picker or share sheet still up would keep the controller alive
                [vc dismissViewControllerAnimated:NO completion:nil];
            // the five observers SDL's controller adds in -initKeyboard (its -dealloc removes the same ones)
            NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
            for (NSNotificationName name in @[ UIKeyboardWillShowNotification, UIKeyboardDidShowNotification,
                                               UIKeyboardWillHideNotification, UIKeyboardDidHideNotification,
                                               UITextFieldTextDidChangeNotification ])
                [center removeObserver:vc name:name object:nil];
        }
        __weak UIViewController *weakVc = vc;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            std::fprintf(stderr, "[launcher] the launcher's view controller is %s 2 s after its window closed\n",
                         !weakVc   ? "gone"
                         : release ? "still alive (keyboard observers removed)"
                                   : "still alive and observing the keyboard (SA_LAUNCHER_KBD_RELEASE=0)");
        });
    }
}

// [sa] IPADWINDOW: SDL's UIKit view, kept the size of the window it is in.
//
// Why: SDL (UIKit_ComputeViewFrame, 3.4.18) sets its view's frame from the window's bounds, then turns it 90 degrees when
// UIApplication.statusBarOrientation disagrees with the frame's shape. On an iPad that is a resizable scene
// (UIRequiresFullScreen = NO, iPadOS 26) statusBarOrientation is UIInterfaceOrientationUnknown (0) whatever way the
// device is held, so a landscape 1600x1200 window gets a 1200x1600 view: the launcher draws a portrait page into a
// landscape screen (right quarter black, bottom cut off), and the game's picture shrinks after the notification bar or
// Control Centre is pulled (SDL re-sets the frame then). Measured on iPad Pro 13" M4: window 1600x1200, scene 1600x1200,
// SDL view 1200x1600.
// What: the view's size goes back to the UIWindow's bounds (its origin stays: the keyboard moves it); the view's layout then
// sends SDL the right size. Called on every SDL size event, launcher and game.
// extern "C" and visible: the launcher is sealed with this one more symbol exported (launcher/CMakeLists.txt), the game calls it
extern "C" __attribute__((visibility("default"))) void sa_ios_fix_sdl_view_frame(SDL_Window *window)
{
    {
        if (!window)
            return;
        UIWindow *uiwindow = (__bridge UIWindow *)SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                                          SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr);
        UIView *view = uiwindow.rootViewController.view;
        if (!view || uiwindow.bounds.size.width <= 0 || uiwindow.bounds.size.height <= 0)
            return;
        const CGSize want = uiwindow.bounds.size;
        if (CGSizeEqualToSize(view.frame.size, want))
            return;
        std::fprintf(stderr, "[ios] window view %.0fx%.0f put back to the window's %.0fx%.0f\n", view.frame.size.width,
                     view.frame.size.height, want.width, want.height);
        CGRect f = view.frame;
        f.size = want;
        view.frame = f;
        [view setNeedsLayout];
        [view layoutIfNeeded];
    }
}
