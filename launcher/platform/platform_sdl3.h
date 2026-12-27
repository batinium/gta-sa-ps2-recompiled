// What the SDL3 backend (platform_sdl3.cpp) offers beyond platform.h. Only that backend defines these: a screen never
// calls them, and the native backends have no twin. Built when LAUNCHER_BACKEND=sdl3 (docs/LAUNCHER.md, "SDL3 backend").
#pragma once

#include <functional>
#include <string>
#include <vector>

struct SDL_Window; // SDL3's window (SDL_video.h)

namespace platform
{
    // Current launcher pad.h mask across connected SDL controllers. Called after pumping events.
    unsigned gamepadButtons();
}

namespace platform::sdl3
{
    // A host that embeds the launcher (the iOS app: SDL has no file dialog there) answers the open-file and open-folder
    // dialogs itself. The hook calls `done` once, on the main thread, with the chosen path, or an empty string when the
    // player cancelled; it may do so before it returns or later, while the launcher keeps drawing. `extensions` are the
    // file types without dots ("iso", "zip"); empty: any file.
    using PickDone = std::function<void(const std::string &path)>;
    using PickHook = std::function<void(bool folder, const std::string &title, const std::vector<std::string> &extensions,
                                        PickDone done)>;
    void setPickHook(PickHook hook);
    // The launcher runs inside a host that goes on to use SDL (the iOS game starts in the same process): shutdown() then
    // quits the video and event systems the launcher started, not SDL as a whole.
    void setEmbedded(bool on);
    // [sa] IPADKBD, iOS only (platform_sdl3_uikit.mm): before shutdown() destroys the launcher's window, its UIKit view
    // controller gives up the keyboard and stops observing keyboard notifications, so one that outlives the freed SDL_Window
    // is never called into by the game's keyboard events. release false (SA_LAUNCHER_KBD_RELEASE=0): the old shutdown, only
    // the log line 2 s later saying whether the controller outlived its window.
    void releaseWindowForHandover(SDL_Window *window, bool release);

    // A platform's own file dialog in place of SDL's (Android: the Java picker that keeps a grant and hands over a document
    // by address; platform_sdl3.cpp asks it for every open / save / folder request). The hook starts the dialog and returns
    // true, then calls `done` once, from any thread, with the chosen path or a document's address (null: cancelled); false:
    // not handled, SDL's dialog opens. platform.h's blocking call, the frames drawn meanwhile and the rest stay as they are.
    struct DialogRequest
    {
        enum Kind
        {
            OpenFile,
            OpenFolder,
            SaveFile,
        } kind;
        std::string title;
        std::string start;                  // where to begin (a folder or a suggested file), may be empty
        std::vector<std::string> patterns;  // the file types of an open / save request: "*.iso", "*"
    };
    using DialogHook = std::function<bool(const DialogRequest &, std::function<void(const char *path)> done)>;
    void setDialogHook(DialogHook hook);

    // The system clipboard as UTF-8 (an empty string when it holds no text).
    std::string clipboardText();
    bool setClipboardText(const std::string &utf8);

    // A scripted finger through SDL's own event queue (--sdl-test-script): the same path a phone's touches take, from
    // SDL_EVENT_FINGER_* to platform::touchFeed. The text is the --touch-script form, "d:200,500@0.5;m:200,400@0.55;
    // u:200,400@0.6" (dp, then seconds on the caller's clock). False for a script that does not parse.
    bool testScript(const std::string &text, std::string &error);
    // Pushes the steps due by `seconds` as SDL events and pumps them; a frame calls it before platform::touchFrame().
    // Works without a window (a screenshot run): positions are taken from platform::window's size.
    void testFeed(double seconds);
    bool testScriptActive();
}
