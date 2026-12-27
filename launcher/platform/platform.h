// The platform layer: one window, its input, and the OS services the UI needs (time, waiting, cursors, file dialogs,
// drag and drop). The OS-independent state lives here; platform_win32.cpp implements it for Windows, platform_linux.cpp
// (+ x11.cpp, wayland.cpp: picked at startup) for Linux (docs/LAUNCHER.md, "Linux").
//
// Sizes are physical pixels; `window.dpiScale` converts logical units. Keys are Windows virtual-key values on every
// platform (others translate to them). Text is UTF-8.
#pragma once

#include "core/math.h"
#include "util/launcher_link.h" // Place

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace platform
{
    enum Key : int
    {
        kKeyBackspace = 0x08,
        kKeyTab = 0x09,
        kKeyEnter = 0x0D,
        kKeyShift = 0x10,
        kKeyControl = 0x11,
        kKeyAlt = 0x12,
        kKeyEscape = 0x1B,
        kKeySpace = 0x20,
        kKeyPageUp = 0x21,
        kKeyPageDown = 0x22,
        kKeyEnd = 0x23,
        kKeyHome = 0x24,
        kKeyLeft = 0x25,
        kKeyUp = 0x26,
        kKeyRight = 0x27,
        kKeyDown = 0x28,
        kKeyF1 = 0x70,
        kKeyF12 = 0x7B,
    };

    enum MouseButton
    {
        kMouseLeft,
        kMouseRight,
        kMouseMiddle,
    };

    enum class Cursor
    {
        Arrow,
        Hand,
        Text,
    };

    // One finger. `id` tells the fingers of a gesture apart (0 for the first). A backend with real touch (a phone) feeds
    // them through touchFeed(), as does a primary Win32 touch. The touch layer also makes them from the mouse
    // when asked (touchSimulate). Positions are client pixels.
    struct Touch
    {
        enum Phase
        {
            Down,
            Move,
            Up,
            Cancel,
        } phase = Down;
        int id = 0;
        float x = 0, y = 0;
    };

    struct Input
    {
        float mouseX = -1e6f, mouseY = -1e6f;
        bool mouseInside = false;
        bool mouseMoved = false;           // since last frame
        bool down[3] = {}, pressed[3] = {}, released[3] = {};
        int clicks = 0;                    // on a left press: 1, or 2 for a double click
        float wheel = 0;                   // notches, positive away from the user
        bool padActivate = false; // retained until pending file dialogs have been dispatched
        bool padStep = false;     // shoulder traversal, separate from typing Tab
        int padDirection = 0; // directional navigation, separate from keyboard and file-list arrows
        bool keyDown[256] = {}, keyPressed[256] = {}; // pressed: this frame, auto-repeat included
        std::u32string text;               // typed characters
        bool ctrl = false, shift = false, alt = false;

        // files dragged from Explorer: over the window, and dropped this frame
        bool dragOver = false;
        float dragX = 0, dragY = 0;
        std::vector<std::filesystem::path> dropped;

        // the fingers' events of this frame, in order (touch.cpp). The first finger down also drives the pointer above:
        // mouseX / mouseY, down[kMouseLeft] and the presses, so a widget needs no touch code to take a tap; it is
        // `inside` only while the finger is on the glass (a finger does not hover). Everything else (a second finger,
        // a gesture) reads this list.
        std::vector<Touch> touches;

        bool key(int vk) const { return vk >= 0 && vk < 256 && keyPressed[vk]; }
    };

    // The room a notch, rounded corners, the system bars and a gesture bar take from the window's edges, in pixels:
    // what the UI keeps its controls out of (the background still runs under it).
    struct Insets
    {
        float top = 0, right = 0, bottom = 0, left = 0;
    };

    // Width class of the window in dp (logical units): a phone held upright is Compact, a phone on its side or a small
    // tablet Medium, a tablet or a desktop window Expanded (the breakpoints of Material's window size classes).
    enum class SizeClass
    {
        Compact,  // < 600 dp
        Medium,   // < 840 dp
        Expanded,
    };

    struct Window
    {
        int width = 0, height = 0;   // client area, pixels
        float dpiScale = 1;
        float refreshHz = 60;
        bool minimized = false, maximized = false, focused = true;
        bool quitRequested = false;  // the close button, Alt+F4: the UI decides
        bool steppedOut = false;     // the game has our window's place (stepOut): nothing is drawn
        bool sessionEnding = false;  // the computer shuts down or the player logs off
        bool needsRedraw = true;     // input or an OS event since the last frame
        bool reducedMotion = false;  // Windows' "Show animations in Windows" is off
        bool darkMode = true;        // Windows' app mode is dark
        float doubleClickSeconds = 0.5f;

        // touch (touch.cpp; the backend of a phone sets the first two, the desktop ones leave them alone)
        Insets safeArea;             // pixels: the notch, the bars, the gesture bar
        float keyboardHeight = 0;    // pixels the soft keyboard covers from the bottom (0: none shown)
        bool touchPointer = false;   // the pointer is a finger (a phone, or --touch on a desktop): no hover, no cursor
        bool portrait = false;       // taller than wide; refreshed every frame by touchFrame()
        SizeClass sizeClass = SizeClass::Expanded; // by the width in dp, the same
    };

    extern Input input;
    extern Window window;

    // ---- touch (touch.cpp: OS-independent, one copy for every backend) ----------------------------------------------
    // A real finger, from a backend that has touch. Down moves the pointer first and presses a frame later, as a mouse
    // arrives before it clicks: widgets decide what is under the pointer one frame behind, and this keeps that true
    // for a tap.
    void touchFeed(int id, Touch::Phase phase, float x, float y);
    // The mouse is a finger (left button = touch, no hover): how a test drives the touch UI without a phone.
    void touchSimulate(bool on);
    // Focus loss or a modal picker can swallow finger-up. Discard pending taps and the captured contact.
    void resetTouchPointer();
    // Once per frame, after the events were pumped and before the UI reads input: turns fingers (or the simulated
    // mouse) into the pointer and the frame's events, and refreshes portrait / sizeClass. Keeps frames coming while
    // a tap is still on its way.
    void touchFrame();
    // The UI wants the soft keyboard (a text field has focus). A phone shows it and reports its height with
    // setKeyboardHeight; the desktop pretends with touchSimulateKeyboard (--keyboard-height).
    // `kind` is what the soft keyboard is for: a name or a password gets no autocorrect, suggestions or capitals, and the
    // password the system's hidden-input type (the keyboard keeps it out of its own history and suggestions). Where two
    // fields ask in one frame the more secret one wins.
    enum class TextKind
    {
        Plain,
        UserName,
        Password,
        PasswordVisible, // a password shown on screen (its "show" button is on): still no suggestions or learning
    };
    void wantTextInput(bool want, TextKind kind = TextKind::Plain);
    bool textInputWanted();
    TextKind textInputKind();
    void setKeyboardHeight(float pixels);
    void touchSimulateKeyboard(float pixels);
    void setSafeArea(const Insets &pixels);
    SizeClass sizeClassFor(float widthPixels, float scale);

    // The title bar the UI draws (client pixels): dragging the caption moves the window (and double-click maximises,
    // right-click opens the system menu); the button rects inside it stay clickable; the maximise button is reported
    // as one to Windows 11 (its snap layouts flyout). Set every frame.
    struct Chrome
    {
        core::Rect caption;
        core::Rect maximizeButton;
        std::vector<core::Rect> buttons;
    };
    void setChrome(const Chrome &chrome);

    // A window of logical size, centred on the monitor it lands on, created hidden: show() once the first frame is
    // drawn, so it never flashes empty.
    bool init(const char *title, int logicalWidth, int logicalHeight, int minLogicalWidth, int minLogicalHeight,
              std::string &error);
    void show();
    void shutdown();
    // What a renderer presents to. Windows: the HWND. Linux: a NativeSurface.
    void *nativeHandle();
    struct NativeSurface
    {
        enum System
        {
            X11,     // display: Display*, window: the X window id
            Wayland, // display: wl_display*, surface: wl_surface*
        } system;
        void *display;
        void *surface;
        unsigned long window;
    };
    // An error before (or instead of) the window: a message box; Linux: stderr, and a zenity / kdialog box when no
    // terminal shows it
    void errorBox(const std::string &text);

    void pumpEvents();                       // every pending OS message, without blocking
    void waitForEvents(double timeoutSeconds); // sleep until input, a wake() or the timeout (negative: none)
    void wake();                             // from any thread
    void endFrame();                         // clears this frame's presses, wheel, text and drops

    // Frames while the OS runs a modal loop of its own (the window being moved or resized, a file dialog): the main
    // loop is starved then, so the platform calls this to keep drawing. Never inside a frame.
    void setModalFrame(void (*frame)());

    void setCursor(Cursor cursor);
    void minimize();
    void toggleMaximize();
    void restoreAndRaise();  // back from the game
    // One window with the game (screens/game_window.cpp, docs/LAUNCHER.md "The game's way back"). Places are the window's visible frame.
    bool canTradePlaces();                          // false where no program may place or raise its window (Wayland, Steam's Game Mode)
    launcher_link::Place framePlace();              // while maximized: the frame it goes back to
    // at `place`, kept on its monitor's free area; a place in full screen or maximized: on that monitor, at our own size
    void moveFrame(const launcher_link::Place &place);
    void stepOut(long game); // hidden, out of the taskbar and the Dock; the game's process gets the focus
    void stepIn();           // shown again, in front, with the focus
    void letGameForward();   // Windows: only the program in front may let another one take the focus
    void setDarkFrame(bool dark); // the window's frame, border and menus to match the palette
    // The window's / Dock's / taskbar's icon, replaced while running: width x height pixels, 0xAARRGGBB (straight alpha).
    // The icon the app was built with stays what the file shows; this is the running window's. A backend that cannot
    // (a phone, a window system without the call) ignores it.
    void setWindowIcon(const uint32_t *argb, int width, int height);
    void releaseInput();     // everything held is let go (a dialog took the keyboard and mouse)

    double now();            // seconds, monotonic
    void sleepFor(double seconds);

    // File dialogs. They block until closed (frames keep coming through the modal frame), so call them between
    // frames, never from inside one. False when cancelled.
    struct FileType
    {
        const char *name;
        const char *pattern; // "*.iso"
    };
    bool openFileDialog(std::filesystem::path &out, const char *title, const std::vector<FileType> &types);
    bool saveFileDialog(std::filesystem::path &out, const char *title, const std::filesystem::path &suggested,
                        const std::vector<FileType> &types, const char *defaultExtension);
    bool openFolderDialog(std::filesystem::path &out, const char *title, const std::filesystem::path &start);

    // The in-window dialog for gamepad actions on native desktop backends. Linux also
    // uses it in Game Mode or without a desktop picker (SA_LAUNCHER_PICKER=own / system).
    struct PickRequest
    {
        enum class Kind
        {
            Open,
            Save,
            Folder
        };
        Kind kind = Kind::Open;
        const char *title = "";
        std::vector<FileType> types;
        std::filesystem::path start; // a folder; Save: the suggested file
    };
    using PickCallback = bool (*)(const PickRequest &, std::filesystem::path &);
    inline PickCallback ownPickerCallback = nullptr;
    inline void setOwnPicker(PickCallback pick) { ownPickerCallback = pick; }
#if defined(_WIN32) && !defined(SA_LAUNCHER_SDL3)
    unsigned pickerDriveMask();
#endif
}

namespace platform
{
    // moveFrame's arithmetic, one copy for every backend: `own` is our frame now, minW x minH the smallest it may be, x0, y0 .. x1, y1
    // the free area of the monitor `place` is on
    inline launcher_link::Place placeOnMonitor(const launcher_link::Place &place, const launcher_link::Place &own, int minW, int minH, int x0, int y0,
                                               int x1, int y1)
    {
        const bool middle = place.fullscreen || place.maximized; // no frame to take over: our own size, in the monitor's middle
        const int cx = own.x + own.w / 2, cy = own.y + own.h / 2;
        if (middle && cx >= x0 && cx < x1 && cy >= y0 && cy < y1)
            return own; // on that monitor already
        launcher_link::Place p;
        p.w = std::min(middle ? own.w : std::max(place.w, minW), x1 - x0);
        p.h = std::min(middle ? own.h : std::max(place.h, minH), y1 - y0);
        p.x = std::clamp(middle ? x0 + (x1 - x0 - p.w) / 2 : place.x, x0, x1 - p.w);
        p.y = std::clamp(middle ? y0 + (y1 - y0 - p.h) / 2 : place.y, y0, y1 - p.h);
        return p;
    }
}

// The program (main.cpp), called by the platform's entry point (wWinMain / main) with the arguments in UTF-8.
int launcherMain(const std::vector<std::string> &args);
