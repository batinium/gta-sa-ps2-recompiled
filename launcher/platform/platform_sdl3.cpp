// The launcher's platform layer on SDL3 (docs/LAUNCHER.md, "SDL3 backend"): the one backend a phone uses (SDLActivity on
// Android, UIKit on iOS) and a desktop can run for testing. Built instead of platform_macos.mm / _win32 / _linux when
// LAUNCHER_BACKEND=sdl3. What it adds to a desktop backend is the phone's part: real fingers (SDL_EVENT_FINGER_* into
// platform::touchFeed), the safe area, the soft keyboard, the app's lifecycle and the surface the renderer draws to.
//
// Sizes: SDL speaks points (a window's logical size) and 0..1 for fingers; the UI's client pixels are points times the
// window's pixel density. The window is created hidden; show() brings it up after the first frame.
#include "platform/platform.h"
#include "platform/pad.h"
#include "core/game.h"
#include "platform/platform_sdl3.h"
#include "util/str.h" // splitParts (the --sdl-test-script steps)
#include "util/env.h" // SA_LAUNCHER_KBD_RELEASE (the one env parser, docs/HELPERS.md)

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_metal.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>

extern "C" void sa_ios_fix_sdl_view_frame(SDL_Window *window); // platform_sdl3_uikit.mm (iOS only)

namespace platform
{
    Input input;
    Window window;

    namespace
    {
        SDL_Window *g_window = nullptr;
        SDL_MetalView g_metalView = nullptr;
        bool g_events = false;        // SDL's event system is up (a window, or a screenshot run's test script)
        Uint32 g_wakeEvent = 0;
        void (*g_modalFrame)() = nullptr;
        bool g_inModalFrame = false;
        SDL_Cursor *g_cursors[3] = {};
        Cursor g_cursor = Cursor::Arrow;
        bool g_textOn = false;        // SDL_StartTextInput is in effect
        TextKind g_textKind = TextKind::Plain; // the kind it was started with
        bool g_screenKeyboard = false; // this device raises a soft keyboard for text input
        bool g_keyboardShown = false;
        float g_lastTapY = 0;         // client pixels: where the finger last landed, the field it focused
        bool g_dummyDriver = false;
        bool g_embedded = false;      // the host goes on with SDL after the launcher (platform_sdl3.h)
        bool g_headlessEvents = false;
        sdl3::PickHook g_pickHook;
        bool g_padAttempted = false;
        bool g_padStarted = false;
        bool g_padScan = true;
        std::vector<SDL_Gamepad *> g_pads;

        void releaseLauncherPads()
        {
            for (auto *p : g_pads)
                SDL_CloseGamepad(p);
            g_pads.clear();
            if (g_padStarted)
                SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
            g_padStarted = g_padAttempted = false;
            g_padScan = true;
        }

        // fingers: SDL's 64-bit ids become the small ones touchFeed takes (0 for the first)
        struct Finger
        {
            SDL_FingerID sdl = 0;
            bool used = false;
        };
        Finger g_fingers[10];

        int fingerSlot(SDL_FingerID id, bool create)
        {
            for (int i = 0; i < 10; ++i)
                if (g_fingers[i].used && g_fingers[i].sdl == id)
                    return i;
            if (!create)
                return -1;
            for (int i = 0; i < 10; ++i)
                if (!g_fingers[i].used)
                {
                    g_fingers[i] = {id, true};
                    return i;
                }
            return -1;
        }

        float density() { return g_window ? std::max(SDL_GetWindowPixelDensity(g_window), 0.01f) : std::max(window.dpiScale, 0.01f); }

        // ---- keys ---------------------------------------------------------------------------------------------------
        int virtualKey(SDL_Keycode key)
        {
            if (key >= SDLK_A && key <= SDLK_Z)
                return 'A' + int(key - SDLK_A);
            if (key >= SDLK_0 && key <= SDLK_9)
                return '0' + int(key - SDLK_0);
            if (key >= SDLK_F1 && key <= SDLK_F12)
                return kKeyF1 + int(key - SDLK_F1);
            switch (key)
            {
            case SDLK_BACKSPACE: return kKeyBackspace;
            case SDLK_DELETE: return 0x2E; // VK_DELETE
            // what a mod's key can be besides (src/core/input/vk.h has the same numbers)
            case SDLK_INSERT: return 0x2D;
            case SDLK_SEMICOLON: return 0xBA;
            case SDLK_EQUALS: return 0xBB;
            case SDLK_COMMA: return 0xBC;
            case SDLK_MINUS: return 0xBD;
            case SDLK_PERIOD: return 0xBE;
            case SDLK_SLASH: return 0xBF;
            case SDLK_GRAVE: return 0xC0;
            case SDLK_LEFTBRACKET: return 0xDB;
            case SDLK_BACKSLASH: return 0xDC;
            case SDLK_RIGHTBRACKET: return 0xDD;
            case SDLK_APOSTROPHE: return 0xDE;
            case SDLK_KP_0: return 0x60;
            case SDLK_KP_1: return 0x61;
            case SDLK_KP_2: return 0x62;
            case SDLK_KP_3: return 0x63;
            case SDLK_KP_4: return 0x64;
            case SDLK_KP_5: return 0x65;
            case SDLK_KP_6: return 0x66;
            case SDLK_KP_7: return 0x67;
            case SDLK_KP_8: return 0x68;
            case SDLK_KP_9: return 0x69;
            case SDLK_KP_MULTIPLY: return 0x6A;
            case SDLK_KP_PLUS: return 0x6B;
            case SDLK_KP_MINUS: return 0x6D;
            case SDLK_KP_PERIOD: return 0x6E;
            case SDLK_KP_DIVIDE: return 0x6F;
            case SDLK_TAB: return kKeyTab;
            case SDLK_RETURN:
            case SDLK_KP_ENTER: return kKeyEnter;
            case SDLK_LSHIFT:
            case SDLK_RSHIFT: return kKeyShift;
            case SDLK_LCTRL:
            case SDLK_RCTRL:
            case SDLK_LGUI:
            case SDLK_RGUI: return kKeyControl; // as the Mac's backend: Command is Control
            case SDLK_LALT:
            case SDLK_RALT: return kKeyAlt;
            case SDLK_ESCAPE:
            case SDLK_AC_BACK: return kKeyEscape; // a phone's Back is the way out of a page, as Escape is
            case SDLK_SPACE: return kKeySpace;
            case SDLK_PAGEUP: return kKeyPageUp;
            case SDLK_PAGEDOWN: return kKeyPageDown;
            case SDLK_END: return kKeyEnd;
            case SDLK_HOME: return kKeyHome;
            case SDLK_LEFT: return kKeyLeft;
            case SDLK_UP: return kKeyUp;
            case SDLK_RIGHT: return kKeyRight;
            case SDLK_DOWN: return kKeyDown;
            default: return 0;
            }
        }

        void modifiers(SDL_Keymod mod)
        {
            input.ctrl = (mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
            input.shift = (mod & SDL_KMOD_SHIFT) != 0;
            input.alt = (mod & SDL_KMOD_ALT) != 0;
        }

        void appendTypedText(const char *s) // SDL text input (UTF-8) -> input.text code points, printable only
        {
            const unsigned char *p = reinterpret_cast<const unsigned char *>(s);
            while (*p)
            {
                char32_t cp = *p;
                int extra = 0;
                if (cp >= 0xF0)
                    cp &= 0x07, extra = 3;
                else if (cp >= 0xE0)
                    cp &= 0x0F, extra = 2;
                else if (cp >= 0xC0)
                    cp &= 0x1F, extra = 1;
                ++p;
                for (; extra > 0 && (*p & 0xC0) == 0x80; --extra, ++p)
                    cp = (cp << 6) | (*p & 0x3F);
                if (cp >= 32 && cp != 127) // printable only
                    input.text += cp;
            }
            window.needsRedraw = true;
        }

        // ---- the window's numbers ---------------------------------------------------------------------------------
        void refreshSafeArea()
        {
            if (!g_window)
                return;
            SDL_Rect r{};
            int w = 0, h = 0;
            if (!SDL_GetWindowSafeArea(g_window, &r) || r.w <= 0 || r.h <= 0)
                return;
            SDL_GetWindowSize(g_window, &w, &h);
            const float d = density();
            setSafeArea({float(r.y) * d, float(w - (r.x + r.w)) * d, float(h - (r.y + r.h)) * d, float(r.x) * d});
        }

        void refreshSize()
        {
            if (!g_window)
                return;
#if defined(SDL_PLATFORM_IOS)
            sa_ios_fix_sdl_view_frame(g_window); // SDL's view is turned on an iPad scene (platform_sdl3_uikit.mm)
#endif
            int w = 0, h = 0;
            SDL_GetWindowSizeInPixels(g_window, &w, &h);
            window.width = w;
            window.height = h;
            const float scale = SDL_GetWindowDisplayScale(g_window);
            if (scale > 0)
                window.dpiScale = scale;
            if (const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(g_window));
                mode && mode->refresh_rate >= 24)
                window.refreshHz = mode->refresh_rate;
            window.maximized = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_MAXIMIZED) != 0;
            refreshSafeArea();
            window.needsRedraw = true;
        }

        void refreshTheme() { window.darkMode = SDL_GetSystemTheme() != SDL_SYSTEM_THEME_LIGHT; }

        // ---- fingers ------------------------------------------------------------------------------------------------
        void finger(const SDL_TouchFingerEvent &e, Touch::Phase phase)
        {
            const bool create = phase == Touch::Down;
            const int id = fingerSlot(e.fingerID, create);
            if (id < 0)
                return;
            const float x = e.x * float(window.width), y = e.y * float(window.height);
            if (phase == Touch::Down)
                g_lastTapY = y;
            touchFeed(id, phase, x, y);
            if (phase == Touch::Up || phase == Touch::Cancel)
                g_fingers[id].used = false;
        }

        // ---- the events ---------------------------------------------------------------------------------------------
        void releaseMouse()
        {
            input.mouseInside = false;
            input.mouseX = input.mouseY = -1e6f;
        }

        void handle(const SDL_Event &e)
        {
            const float d = density();
            switch (e.type)
            {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_TERMINATING:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                window.quitRequested = true;
                window.needsRedraw = true;
                break;

            // lifecycle: a phone's app in the background draws nothing (minimized stops the frame loop)
            case SDL_EVENT_WILL_ENTER_BACKGROUND:
            case SDL_EVENT_DID_ENTER_BACKGROUND:
                window.minimized = true;
                window.focused = false;
                releaseLauncherPads();
                releaseInput();
                break;
            case SDL_EVENT_WILL_ENTER_FOREGROUND:
            case SDL_EVENT_DID_ENTER_FOREGROUND:
                window.minimized = false;
                window.focused = true;
                refreshSize();
                break;
            case SDL_EVENT_LOW_MEMORY:
                break;
            case SDL_EVENT_GAMEPAD_ADDED:
            case SDL_EVENT_GAMEPAD_REMOVED:
                g_padScan = true;
                break;

            case SDL_EVENT_WINDOW_RESIZED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
            case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
            case SDL_EVENT_WINDOW_MAXIMIZED:
            case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
            case SDL_EVENT_DISPLAY_ORIENTATION: // the size follows; portrait / size class are worked out from it each frame
                refreshSize();
                break;
            case SDL_EVENT_WINDOW_MINIMIZED:
                window.minimized = true;
                break;
            case SDL_EVENT_WINDOW_RESTORED:
                window.minimized = false;
                refreshSize();
                break;
            case SDL_EVENT_WINDOW_EXPOSED:
                window.needsRedraw = true;
                break;
            case SDL_EVENT_WINDOW_FOCUS_GAINED:
                window.focused = true;
                window.needsRedraw = true;
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                window.focused = false;
                releaseInput();
                break;
            case SDL_EVENT_WINDOW_MOUSE_LEAVE:
                releaseMouse();
                window.needsRedraw = true;
                break;
            case SDL_EVENT_SYSTEM_THEME_CHANGED:
                refreshTheme();
                window.needsRedraw = true;
                break;

            // the soft keyboard: SDL raises it for text input; the platform that shrinks the window (Android) or pans
            // the view (iOS, from the text input area below) makes the room itself
            case SDL_EVENT_SCREEN_KEYBOARD_SHOWN:
                g_keyboardShown = true;
                window.needsRedraw = true;
                break;
            case SDL_EVENT_SCREEN_KEYBOARD_HIDDEN:
                g_keyboardShown = false;
                setKeyboardHeight(0);
                window.needsRedraw = true;
                break;

            // fingers (SDL makes no mouse events of them: see init)
            case SDL_EVENT_FINGER_DOWN: finger(e.tfinger, Touch::Down); break;
            case SDL_EVENT_FINGER_MOTION: finger(e.tfinger, Touch::Move); break;
            case SDL_EVENT_FINGER_UP: finger(e.tfinger, Touch::Up); break;
            case SDL_EVENT_FINGER_CANCELED: finger(e.tfinger, Touch::Cancel); break;

            case SDL_EVENT_MOUSE_MOTION:
                if (e.motion.which == SDL_TOUCH_MOUSEID)
                    break;
                input.mouseInside = true;
                input.mouseMoved = input.mouseMoved || e.motion.x * d != input.mouseX || e.motion.y * d != input.mouseY;
                input.mouseX = e.motion.x * d;
                input.mouseY = e.motion.y * d;
                window.needsRedraw = true;
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
            {
                if (e.button.which == SDL_TOUCH_MOUSEID)
                    break;
                const int b = e.button.button == SDL_BUTTON_LEFT ? kMouseLeft : e.button.button == SDL_BUTTON_RIGHT ? kMouseRight
                              : e.button.button == SDL_BUTTON_MIDDLE ? kMouseMiddle : -1;
                if (b < 0)
                    break;
                input.mouseInside = true;
                input.mouseMoved = input.mouseMoved || e.button.x * d != input.mouseX || e.button.y * d != input.mouseY;
                input.mouseX = e.button.x * d;
                input.mouseY = e.button.y * d;
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
                {
                    input.down[b] = input.pressed[b] = true;
                    if (b == kMouseLeft)
                        input.clicks = std::max(1, std::min(int(e.button.clicks), 2));
                }
                else
                {
                    input.down[b] = false;
                    input.released[b] = true;
                }
                window.needsRedraw = true;
                break;
            }
            case SDL_EVENT_MOUSE_WHEEL:
                if (e.wheel.which == SDL_TOUCH_MOUSEID)
                    break;
                input.wheel += e.wheel.y;
                window.needsRedraw = true;
                break;

            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP:
            {
                modifiers(e.key.mod);
                const int vk = virtualKey(e.key.key);
                if (vk > 0 && vk < 256)
                {
                    input.keyDown[vk] = e.type == SDL_EVENT_KEY_DOWN;
                    if (e.type == SDL_EVENT_KEY_DOWN)
                        input.keyPressed[vk] = true; // a repeat is a press again, as Windows reports it
                }
                input.keyDown[kKeyControl] = input.ctrl;
                input.keyDown[kKeyShift] = input.shift;
                input.keyDown[kKeyAlt] = input.alt;
                window.needsRedraw = true;
                break;
            }
            case SDL_EVENT_TEXT_INPUT:
                appendTypedText(e.text.text);
                break;

            case SDL_EVENT_DROP_BEGIN:
                input.dragOver = true;
                window.needsRedraw = true;
                break;
            case SDL_EVENT_DROP_POSITION:
                input.dragX = e.drop.x * d;
                input.dragY = e.drop.y * d;
                window.needsRedraw = true;
                break;
            case SDL_EVENT_DROP_FILE:
                if (e.drop.data)
                    input.dropped.push_back(std::filesystem::path(std::string(e.drop.data))); // the OS's paths are UTF-8 bytes
                window.needsRedraw = true;
                break;
            case SDL_EVENT_DROP_COMPLETE:
                input.dragOver = false;
                window.needsRedraw = true;
                break;

            default:
                if (g_wakeEvent && e.type == g_wakeEvent)
                    window.needsRedraw = true; // wake(): somebody wants a frame
                break;
            }
        }

        void drain()
        {
            SDL_Event e;
            while (SDL_PollEvent(&e))
                handle(e);
        }

        // headless: only the event queue, no video (a screenshot run's test script: nothing may open a window or a Dock icon)
        bool startEvents(std::string &error, bool headless = false)
        {
            if (g_events)
                return true;
            // fingers stay fingers: no mouse events made of them (and none of the mouse as a finger: touchSimulate does that)
            SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
            SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
#ifdef __ANDROID__
            // SDL marks the end of each round of events with an event of its own, and on Android every event wakes the wait for
            // events: SDL_WaitEvent woke itself at once, for ever, and the open launcher kept a whole core busy (SDL 3.4)
            // (the hint, not SDL_SetEventEnabled: SDL_Init reads the hint and turns the event on again)
            SDL_SetHint(SDL_HINT_POLL_SENTINEL, "0");
#endif
            if (!SDL_Init(headless ? SDL_INIT_EVENTS : (SDL_INIT_VIDEO | SDL_INIT_EVENTS)))
            {
                error = std::string("SDL could not start: ") + SDL_GetError();
                return false;
            }
            g_events = true;
            g_headlessEvents = headless;
            g_wakeEvent = SDL_RegisterEvents(1);
            if (headless)
            {
                g_dummyDriver = true;
                return true;
            }
            const char *driver = SDL_GetCurrentVideoDriver();
            g_dummyDriver = driver && (!std::strcmp(driver, "dummy") || !std::strcmp(driver, "offscreen"));
            g_screenKeyboard = SDL_HasScreenKeyboardSupport();
            refreshTheme();
            return true;
        }

        // The soft keyboard follows what the UI asked for in the frame before (wantTextInput); a desktop with a real
        // keyboard has text input on all the time. The area tells SDL where the field is, so a platform that pans the
        // view (iOS) keeps it above the keyboard: a band at the finger's last landing.
        void syncTextInput()
        {
            if (!g_window)
                return;
            const bool want = g_screenKeyboard ? textInputWanted() : true;
            const TextKind kind = g_screenKeyboard && want ? textInputKind() : TextKind::Plain;
            if (want == g_textOn && (!want || kind == g_textKind))
                return;
            if (want && g_textOn)
                SDL_StopTextInput(g_window); // another field's kind (a name, then a password): the keyboard is set up again
            g_textOn = want;
            if (want)
            {
                const float d = density();
                const SDL_Rect area{0, int(g_lastTapY / d) - 24, int(float(window.width) / d), 48};
                SDL_SetTextInputArea(g_window, &area, 0);
                g_textKind = kind;
                if (kind == TextKind::Plain)
                    SDL_StartTextInput(g_window);
                else
                {
                    // no autocorrect, suggestions or capitals; the system's username / password types (iOS: the content
                    // types that let its password manager fill them in; Android's input types) - SDL's own mapping
                    const SDL_PropertiesID props = SDL_CreateProperties();
                    SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_TYPE_NUMBER,
                                          kind == TextKind::UserName ? SDL_TEXTINPUT_TYPE_TEXT_USERNAME
                                          : kind == TextKind::Password ? SDL_TEXTINPUT_TYPE_TEXT_PASSWORD_HIDDEN
                                                                       : SDL_TEXTINPUT_TYPE_TEXT_PASSWORD_VISIBLE);
                    SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_CAPITALIZATION_NUMBER, SDL_CAPITALIZE_NONE);
                    SDL_SetBooleanProperty(props, SDL_PROP_TEXTINPUT_AUTOCORRECT_BOOLEAN, false);
                    SDL_SetBooleanProperty(props, SDL_PROP_TEXTINPUT_MULTILINE_BOOLEAN, false);
                    SDL_StartTextInputWithProperties(g_window, props);
                    SDL_DestroyProperties(props);
                }
            }
            else
                SDL_StopTextInput(g_window);
        }

        // the dialog's answer arrives on another thread (SDL's callback, a phone's activity result): `done` publishes it
        struct DialogState
        {
            std::atomic<bool> done{false};
            bool ok = false;
            std::string path;
        };

        void dialogDone(void *user, const char *const *files, int)
        {
            DialogState *s = static_cast<DialogState *>(user);
            if (files && files[0])
            {
                s->ok = true;
                s->path = files[0];
            }
            s->done = true;
        }

        sdl3::DialogHook g_dialogHook;

        // the platform's own dialog (platform_sdl3.h), when it set one and it takes this kind of request
        bool hookDialog(DialogState &s, const sdl3::DialogRequest &request)
        {
            if (!g_dialogHook)
                return false;
            return g_dialogHook(request, [&s](const char *path) {
                if (path && *path)
                {
                    s.path = path;
                    s.ok = true;
                }
                s.done = true;
            });
        }

        std::vector<std::string> patternsOf(const std::vector<FileType> &types)
        {
            std::vector<std::string> out;
            for (const FileType &t : types)
                out.push_back(t.pattern ? t.pattern : "*");
            return out;
        }

        // blocks until the dialog's callback ran, drawing frames meanwhile (the main loop is not running)
        bool waitDialog(DialogState &s, std::filesystem::path &out)
        {
            while (!s.done)
            {
                SDL_PumpEvents();
                drain();
                if (g_modalFrame && !g_inModalFrame)
                {
                    g_inModalFrame = true;
                    g_modalFrame();
                    g_inModalFrame = false;
                }
                SDL_Delay(10);
            }
            releaseInput();
            if (!s.ok)
                return false;
            out = std::filesystem::path(s.path); // UTF-8 bytes, as the OS's paths are on every platform this backend is built for
            return true;
        }

        std::string pathText(const std::filesystem::path &p)
        {
            return p.string(); // UTF-8 bytes (this backend is for macOS, iOS and Android)
        }

        // "*.iso" -> "iso", "*" stays: SDL's patterns are extensions separated by ';'
        std::string sdlPattern(const char *pattern)
        {
            std::string p = pattern ? pattern : "*";
            if (p.rfind("*.", 0) == 0)
                p.erase(0, 2);
            return p.empty() ? "*" : p;
        }

        struct Filters
        {
            std::vector<std::string> names, patterns;
            std::vector<SDL_DialogFileFilter> list;
            explicit Filters(const std::vector<FileType> &types)
            {
                names.reserve(types.size());
                patterns.reserve(types.size());
                for (const FileType &t : types)
                {
                    names.push_back(t.name ? t.name : "");
                    patterns.push_back(sdlPattern(t.pattern));
                }
                for (size_t i = 0; i < types.size(); ++i)
                    list.push_back({names[i].c_str(), patterns[i].c_str()});
            }
        };

        // ---- the scripted finger (platform_sdl3.h) ----------------------------------------------------------------
        struct Step
        {
            double t;
            char kind; // d(own), m(ove), u(p)
            float x, y;
        };
        std::vector<Step> g_script;
        size_t g_scriptAt = 0;
        bool g_scriptDown = false;
    }

    // ---- the window --------------------------------------------------------------------------------------------------
    bool init(const char *title, int logicalWidth, int logicalHeight, int minLogicalWidth, int minLogicalHeight,
              std::string &error)
    {
        now();
#if defined(SDL_PLATFORM_MACOS)
        SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING, title);
#endif
        if (!startEvents(error))
            return false;
        SDL_WindowFlags flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
        flags |= SDL_WINDOW_FULLSCREEN; // the app owns the screen; the size asked for is ignored
#endif
#if defined(SDL_PLATFORM_APPLE)
        if (!g_dummyDriver)
            flags |= SDL_WINDOW_METAL; // the renderer draws into the layer of its view (nativeHandle)
#endif
        g_window = SDL_CreateWindow(title, logicalWidth, logicalHeight, flags);
        if (!g_window)
        {
            error = std::string("SDL could not make the window: ") + SDL_GetError();
            return false;
        }
        SDL_SetWindowMinimumSize(g_window, minLogicalWidth, minLogicalHeight);
#if defined(SDL_PLATFORM_APPLE)
        if (!g_dummyDriver)
            g_metalView = SDL_Metal_CreateView(g_window);
#endif
        refreshSize();
        refreshTheme();
        syncTextInput();
        return true;
    }

    void show()
    {
        if (g_window)
            SDL_ShowWindow(g_window);
    }

    void shutdown()
    {
        releaseLauncherPads(); // balance only our reference before handing SDL over to the game
        for (SDL_Cursor *&c : g_cursors)
            if (c)
                SDL_DestroyCursor(c), c = nullptr;
        if (g_metalView)
            SDL_Metal_DestroyView(g_metalView), g_metalView = nullptr;
        if (g_window)
        {
            // [sa] IPADKBD: text input stopped and (iOS) the view controller let go of before the window is freed: SDL's
            // UIKit controller outlived the launcher's window and crashed on a keyboard notification in the game
            // (platform_sdl3_uikit.mm). SA_LAUNCHER_KBD_RELEASE=0: the old order (destroyed with text input still on).
            const bool release = sa_env::defaultOn("SA_LAUNCHER_KBD_RELEASE");
            if (sa_env::firstIs("SA_IOS_KBD_SELFTEST", '2')) // the test (src/ios/ios_main.mm): a field focused at Play
                SDL_StartTextInput(g_window);
            if (g_textOn || SDL_TextInputActive(g_window))
            {
                std::fprintf(stderr, "[launcher] text input was on when the window closed%s\n", release ? ": stopped" : "");
                if (release)
                    SDL_StopTextInput(g_window), g_textOn = false;
            }
#if defined(SDL_PLATFORM_IOS)
            sdl3::releaseWindowForHandover(g_window, release);
#endif
            SDL_DestroyWindow(g_window), g_window = nullptr;
        }
        if (g_events)
        {
            if (g_embedded)
                SDL_QuitSubSystem(g_headlessEvents ? SDL_INIT_EVENTS : (SDL_INIT_VIDEO | SDL_INIT_EVENTS));
            else
                SDL_Quit();
            g_events = false;
        }
    }

    // What a renderer presents to: Apple: the CAMetalLayer; Android: the ANativeWindow. Null without a window or when the
    // video driver is a dummy.
    void *nativeHandle()
    {
        if (!g_window)
            return nullptr;
#if defined(SDL_PLATFORM_APPLE)
        return g_metalView ? SDL_Metal_GetLayer(g_metalView) : nullptr;
#elif defined(SDL_PLATFORM_ANDROID)
        return SDL_GetPointerProperty(SDL_GetWindowProperties(g_window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
#else
        return nullptr;
#endif
    }

    void errorBox(const std::string &text)
    {
        std::fprintf(stderr, "error: %s\n", text.c_str());
        if (g_events && !g_dummyDriver)
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, core::kGame.name, text.c_str(), g_window);
    }

    // ---- events ------------------------------------------------------------------------------------------------------
    unsigned gamepadButtons()
    {
        if (!g_window || g_headlessEvents || !window.focused || window.minimized)
            return 0;
        // Optional: a controller failure must not prevent touch and keyboard use. Start only when the
        // visible launcher's input loop asks. Embedded hosts may already have initialized the subsystem.
        if (!g_padAttempted)
        {
            g_padAttempted = true;
            g_padStarted = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        }
        if (!g_padStarted)
            return 0;
        if (g_padScan)
        {
            g_padScan = false;
            // SDL may report already connected controllers again at startup. Preserve our handles,
            // and never close an SDL handle that the host opened on its own.
            std::erase_if(g_pads, [](SDL_Gamepad *p) {
                if (SDL_GamepadConnected(p))
                    return false;
                SDL_CloseGamepad(p);
                return true;
            });
            int count = 0;
            SDL_JoystickID *ids = SDL_GetGamepads(&count);
            for (int i = 0; ids && i < count; ++i)
                if (std::none_of(g_pads.begin(), g_pads.end(), [&](SDL_Gamepad *p) { return SDL_GetGamepadID(p) == ids[i]; }))
                    if (auto *p = SDL_OpenGamepad(ids[i]))
                        g_pads.push_back(p);
            SDL_free(ids);
        }
        unsigned mask = 0;
        for (auto *p : g_pads)
        {
            const auto button = [&](SDL_GamepadButton b, unsigned bit) { return SDL_GetGamepadButton(p, b) ? bit : 0u; };
            mask |= button(SDL_GAMEPAD_BUTTON_SOUTH, pad::kA) | button(SDL_GAMEPAD_BUTTON_EAST, pad::kB) |
                    button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, pad::kPrevious) | button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, pad::kNext) |
                    button(SDL_GAMEPAD_BUTTON_DPAD_UP, pad::kUp) | button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, pad::kDown) |
                    button(SDL_GAMEPAD_BUTTON_DPAD_LEFT, pad::kLeft) | button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, pad::kRight);
            mask |= pad::stickButtons(float(SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX)) / 32768.0f,
                                      float(SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY)) / 32768.0f);
        }
        return mask;
    }

    void pumpEvents()
    {
        if (!g_events)
            return;
        SDL_PumpEvents();
        drain();
    }

    void waitForEvents(double timeoutSeconds)
    {
        if (!g_events)
            return;
        SDL_Event e;
        const bool got = timeoutSeconds < 0 ? SDL_WaitEvent(&e)
                                            : SDL_WaitEventTimeout(&e, Sint32(std::ceil(std::min(timeoutSeconds, 1e6) * 1000.0)));
        if (got)
            handle(e);
    }

    void wake()
    {
        if (!g_wakeEvent)
            return;
        SDL_Event e;
        SDL_zero(e);
        e.type = g_wakeEvent;
        SDL_PushEvent(&e); // safe from any thread
    }

    void endFrame()
    {
        for (int i = 0; i < 3; ++i)
            input.pressed[i] = input.released[i] = false;
        input.clicks = 0;
        input.wheel = 0;
        input.mouseMoved = false;
        std::fill(std::begin(input.keyPressed), std::end(input.keyPressed), false);
        input.text.clear();
        input.dropped.clear();
        syncTextInput(); // wantTextInput was set during this frame
    }

    void setModalFrame(void (*frame)()) { g_modalFrame = frame; }

    void setCursor(Cursor cursor)
    {
        if (cursor == g_cursor || !g_window || g_screenKeyboard)
            return;
        g_cursor = cursor;
        SDL_Cursor *&c = g_cursors[int(cursor)];
        if (!c)
            c = SDL_CreateSystemCursor(cursor == Cursor::Hand ? SDL_SYSTEM_CURSOR_POINTER
                                       : cursor == Cursor::Text ? SDL_SYSTEM_CURSOR_TEXT : SDL_SYSTEM_CURSOR_DEFAULT);
        if (c)
            SDL_SetCursor(c);
    }

    void minimize()
    {
#if defined(__ANDROID__)
        // SDL's minimize on Android starts the home screen: after Play that hid the game's new task too (the game ran
        // behind the home screen until picked from recents). The game's own activity covers the launcher anyway.
        return;
#else
        if (g_window)
            SDL_MinimizeWindow(g_window);
#endif
    }

    void toggleMaximize()
    {
        if (!g_window)
            return;
        if (SDL_GetWindowFlags(g_window) & SDL_WINDOW_MAXIMIZED)
            SDL_RestoreWindow(g_window);
        else
            SDL_MaximizeWindow(g_window);
    }

    // a phone's game replaces the launcher another way (docs/LAUNCHER.md "How Play starts the game")
    // dup-ok: one platform:: interface function, one implementation per platform backend (only one is linked)
    bool canTradePlaces() { return false; }
    // dup-ok: one platform:: interface function, one implementation per platform backend (only one is linked)
    launcher_link::Place framePlace() { return {}; }
    // dup-ok: one platform:: interface function, one implementation per platform backend (only one is linked)
    void moveFrame(const launcher_link::Place &) {}
    // dup-ok: one platform:: interface function, one implementation per platform backend (only one is linked)
    void letGameForward() {}
    // dup-ok: one platform:: interface function, one implementation per platform backend (only one is linked)
    void stepOut(long) {}
    // dup-ok: one platform:: interface function, one implementation per platform backend (only one is linked)
    void stepIn() {}

    void restoreAndRaise()
    {
        if (!g_window)
            return;
        SDL_RestoreWindow(g_window);
        SDL_ShowWindow(g_window);
        SDL_RaiseWindow(g_window);
    }

    // dup-ok: one platform:: interface function, one implementation per platform backend (only one is linked)
    void setWindowIcon(const uint32_t *argb, int width, int height)
    {
        // desktop only: SDL sets the window's icon (and, on a Mac, the Dock's); a phone has no window icon
#if !defined(SDL_PLATFORM_ANDROID) && !defined(SDL_PLATFORM_IOS)
        if (!g_window || !argb || width <= 0 || height <= 0)
            return;
        SDL_Surface *s = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_ARGB8888, const_cast<uint32_t *>(argb), width * 4);
        if (s)
        {
            SDL_SetWindowIcon(g_window, s);
            SDL_DestroySurface(s);
        }
#else
        (void)argb, (void)width, (void)height;
#endif
    }

    // The system draws the frame here (the UI's own title bar is a desktop backend's business): nothing to colour or hit-test.
    void setDarkFrame(bool) {}
    void setChrome(const Chrome &) {}

    void releaseInput()
    {
        resetTouchPointer();
        for (auto &finger : g_fingers)
            finger.used = false;
        for (int i = 0; i < 3; ++i)
            input.down[i] = false;
        std::fill(std::begin(input.keyDown), std::end(input.keyDown), false);
        input.ctrl = input.shift = input.alt = false;
        window.needsRedraw = true;
    }

    double now()
    {
        static Uint64 start = SDL_GetTicksNS();
        return double(SDL_GetTicksNS() - start) * 1e-9;
    }

    void sleepFor(double seconds)
    {
        if (seconds > 0)
            SDL_DelayPrecise(Uint64(seconds * 1e9));
    }

    // ---- file dialogs: SDL's (an Android build gets the document picker, and content:// URIs for what it picks) ------
    // the host's own picker (sdl3::setPickHook), when it has one: `used` says whether it answered
    namespace
    {
        bool hostPick(bool folder, const char *title, const std::vector<std::string> &extensions, std::filesystem::path &out,
                      bool &used)
        {
            used = bool(g_pickHook);
            if (!used)
                return false;
            DialogState s;
            g_pickHook(folder, title ? title : "", extensions, [&s](const std::string &path) {
                s.ok = !path.empty();
                s.path = path;
                s.done = true;
            });
            return waitDialog(s, out);
        }

        // "*.iso", "*.zip;*.7z" -> iso, zip, 7z
        std::vector<std::string> extensionsOf(const std::vector<FileType> &types)
        {
            std::vector<std::string> out;
            for (const FileType &t : types)
            {
                const std::string all = sdlPattern(t.pattern);
                for (size_t at = 0; at < all.size();)
                {
                    size_t end = all.find(';', at);
                    if (end == std::string::npos)
                        end = all.size();
                    std::string one = all.substr(at, end - at);
                    if (one.rfind("*.", 0) == 0)
                        one.erase(0, 2);
                    if (!one.empty() && one != "*")
                        out.push_back(one);
                    at = end + 1;
                }
            }
            return out;
        }
    }

    bool openFileDialog(std::filesystem::path &out, const char *title, const std::vector<FileType> &types)
    {
        bool used = false;
        const bool picked = hostPick(false, title, extensionsOf(types), out, used);
        if (used)
            return picked;
        DialogState s;
        if (hookDialog(s, {sdl3::DialogRequest::OpenFile, title ? title : "", "", patternsOf(types)}))
            return waitDialog(s, out);
        Filters f(types);
        SDL_PropertiesID p = SDL_CreateProperties();
        SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, f.list.empty() ? nullptr : f.list.data());
        SDL_SetNumberProperty(p, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, Sint64(f.list.size()));
        SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, g_window);
        SDL_SetStringProperty(p, SDL_PROP_FILE_DIALOG_TITLE_STRING, title);
        SDL_ShowFileDialogWithProperties(SDL_FILEDIALOG_OPENFILE, dialogDone, &s, p);
        SDL_DestroyProperties(p);
        return waitDialog(s, out);
    }

    bool saveFileDialog(std::filesystem::path &out, const char *title, const std::filesystem::path &suggested,
                        const std::vector<FileType> &types, const char *)
    {
        DialogState s;
        const std::string start = pathText(suggested);
        if (hookDialog(s, {sdl3::DialogRequest::SaveFile, title ? title : "", start, patternsOf(types)}))
            return waitDialog(s, out);
        Filters f(types);
        SDL_PropertiesID p = SDL_CreateProperties();
        SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, f.list.empty() ? nullptr : f.list.data());
        SDL_SetNumberProperty(p, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, Sint64(f.list.size()));
        SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, g_window);
        SDL_SetStringProperty(p, SDL_PROP_FILE_DIALOG_TITLE_STRING, title);
        SDL_SetStringProperty(p, SDL_PROP_FILE_DIALOG_LOCATION_STRING, start.empty() ? nullptr : start.c_str());
        SDL_ShowFileDialogWithProperties(SDL_FILEDIALOG_SAVEFILE, dialogDone, &s, p);
        SDL_DestroyProperties(p);
        return waitDialog(s, out);
    }

    bool openFolderDialog(std::filesystem::path &out, const char *title, const std::filesystem::path &start)
    {
        bool used = false;
        const bool picked = hostPick(true, title, {}, out, used);
        if (used)
            return picked;
        DialogState s;
        const std::string location = pathText(start);
        if (hookDialog(s, {sdl3::DialogRequest::OpenFolder, title ? title : "", location, {}}))
            return waitDialog(s, out);
        SDL_PropertiesID p = SDL_CreateProperties();
        SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, g_window);
        SDL_SetStringProperty(p, SDL_PROP_FILE_DIALOG_TITLE_STRING, title);
        SDL_SetStringProperty(p, SDL_PROP_FILE_DIALOG_LOCATION_STRING, location.empty() ? nullptr : location.c_str());
        SDL_ShowFileDialogWithProperties(SDL_FILEDIALOG_OPENFOLDER, dialogDone, &s, p);
        SDL_DestroyProperties(p);
        return waitDialog(s, out);
    }
}

namespace platform::sdl3
{
    void setDialogHook(DialogHook hook) { g_dialogHook = std::move(hook); }

    std::string clipboardText()
    {
        char *t = SDL_GetClipboardText();
        std::string s = t ? t : "";
        SDL_free(t);
        return s;
    }

    bool setClipboardText(const std::string &utf8) { return SDL_SetClipboardText(utf8.c_str()); }

    void setPickHook(PickHook hook) { g_pickHook = std::move(hook); }
    void setEmbedded(bool on) { g_embedded = on; }

    bool testScript(const std::string &text, std::string &error)
    {
        g_script.clear();
        g_scriptAt = 0;
        for (const std::string &part : sa_util::splitParts(text, ';'))
        {
            char kind = 0;
            float x = 0, y = 0;
            double t = 0;
            if (std::sscanf(part.c_str(), " %c:%f,%f@%lf", &kind, &x, &y, &t) != 4 || (kind != 'd' && kind != 'm' && kind != 'u'))
            {
                error = "--sdl-test-script: steps like d:200,500@0.5 (d, m or u; dp; seconds), got '" + part + "'";
                return false;
            }
            g_script.push_back({t, kind, x, y});
        }
        return startEvents(error, true);
    }

    bool testScriptActive() { return !g_script.empty(); }

    void testFeed(double seconds)
    {
        if (!g_events)
            return;
        const float scale = window.dpiScale, w = float(std::max(window.width, 1)), h = float(std::max(window.height, 1));
        while (g_scriptAt < g_script.size() && g_script[g_scriptAt].t <= seconds)
        {
            const Step &step = g_script[g_scriptAt++];
            SDL_Event e;
            SDL_zero(e);
            e.type = step.kind == 'd' ? SDL_EVENT_FINGER_DOWN : step.kind == 'u' ? SDL_EVENT_FINGER_UP : SDL_EVENT_FINGER_MOTION;
            e.tfinger.touchID = 1;
            e.tfinger.fingerID = 1;
            e.tfinger.x = step.x * scale / w;
            e.tfinger.y = step.y * scale / h;
            e.tfinger.pressure = step.kind == 'u' ? 0.0f : 1.0f;
            if (step.kind == 'm' && !g_scriptDown)
                continue; // a move without a finger down
            g_scriptDown = step.kind != 'u';
            SDL_PushEvent(&e);
        }
        pumpEvents();
    }
}

#ifndef SA_LAUNCHER_LIBRARY // a host that embeds the launcher (the iOS app) has its own main and calls launcherMain
int main(int argc, char **argv)
{
#ifdef SIGPIPE
    std::signal(SIGPIPE, SIG_IGN); // a tool that exits while we write to it is not our end
#endif
    // the builds this launcher starts never wait in the developers' build queue (tools/slots.py)
#ifdef _WIN32
    if (!std::getenv("SA_NO_SLOT"))
        _putenv_s("SA_NO_SLOT", "1");
#else
    setenv("SA_NO_SLOT", "1", 0);
#endif
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i)
        args.push_back(argv[i]);
    return launcherMain(args);
}
#endif
