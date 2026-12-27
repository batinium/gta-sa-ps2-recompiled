// SDL3 implementation of platform.h.
#include "platform/platform.h"
#include "platform/key_name.h"
#include "platform/launcher_link.h" // [shared] one window with the launcher
#include "platform/second_screen.h" // [sa] a two-screen handheld's other display
#include "util/clock.h" // sa_clock: the one steady clock
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#if !defined(_WIN32) && !defined(__APPLE__)
#include "util/exe_path.h"
#endif
#include "platform/ui_font.h"
#include "platform/pad_assign.h" // [sa] PADASSIGN: which controller plays which player
#include "platform/gyro_aim.h" // [sa] GYRO: the pad's / the phone's gyroscope as a camera turn
#include "platform/wheel_decode.h" // [sa] wheel events -> notches (Shift + wheel on macOS, touchpad swipes)

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#if defined(__APPLE__)
#include <SDL3/SDL_metal.h>
namespace platform
{
    namespace
    {
        SDL_MetalView g_metalView = nullptr; // the Metal renderer's view and layer (metalLayer)
    }
}
#endif

#if defined(__ANDROID__)
#include "android/gamepads.h"       // [android] which controller is read (the chooser)
#include "android/device_status.h"  // [android] a failure's message and report
#include "android/gpu_driver.h"     // [android] a custom GPU driver's own window surface
#include "android/power.h"          // [android] power and heat: ADPF hints, thermal readings
#include "android/stats.h"          // [android] the log's frame line, the GPU's time: frames counted
#include "android/touch_controls.h" // [android] the on-screen controls: a virtual pad and camera drags
#include <android/native_window.h>
#include <cerrno>
#include <dlfcn.h>
#include <time.h>
#endif

#include "platform/input_router.h" // the virtual pad (touch controls), camera drags (docs/PLATFORM_RULES.md)
#include "platform/touch/touch.h"   // the on-screen touch controls, every platform

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include <zlib.h>
#include "util/bytes.h"   // putBe32 (the PNG writer)
#include "util/crc32.h"   // the PNG chunks' CRC
#include "util/png.h"     // pngChunk (the PNG writer)
#include "util/zlib_util.h" // platform::inflate

#include <algorithm>
#include <array>
#include <cmath>
#include <atomic>
#if !defined(_WIN32)
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(SDL_PLATFORM_IOS)
extern "C" void sa_ios_fix_sdl_view_frame(SDL_Window *window); // launcher/platform/platform_sdl3_uikit.mm (exported by the sealed launcher)
#endif

namespace platform
{
    namespace
    {
        SDL_Window *g_window = nullptr;
        bool g_quit = false;
        uint32_t g_surfaceGeneration = 0; // [android] surfaceGeneration
        bool g_inBackground = false;      // [android] inBackground
        std::atomic<bool> g_windowAway{false}; // [shared] windowAway
        void *g_nativeWindow = nullptr;   // [android] the ANativeWindow the surface was made on (watchNativeWindow)
        bool g_nativeWindowGone = false;  // [android] seen without one since
        std::atomic<int> g_nativeWidth{0}, g_nativeHeight{0}; // [android] its size as last seen (windowSize)
        int g_backHold = 0;               // [android] frames Escape stays down after a Back press (pumpEvents)
        bool g_padManual = false;         // [android] Dear ImGui told which pad to read (pumpEvents)
        bool g_imgui = false;
        // The touch controls (platform/touch): SDL's fingers go to them first; a finger they do not take is the mouse
        // (SDL's own touch -> mouse events are off, so a finger on a button is never also a click). SA_TOUCH_CORE=0:
        // none of this (SDL's own mouse from touches, as before).
        const bool g_touchCore = sa_env::defaultOn("SA_TOUCH_CORE");
        constexpr SDL_TouchID kSyntheticTouch = 0x5A70C4; // injectTouch's device (the control channel)
        SDL_FingerID g_mouseFinger = 0;                   // the finger that is the mouse now (0: none)
        bool g_touchMouseDown = false;                    // ...held
        float g_touchMouseX = 0.0f, g_touchMouseY = 0.0f; // where, window coordinates
        SDL_Haptic *g_haptic = nullptr;                   // the phone's vibrator (touch controls' presses)
        bool g_hapticTried = false;
        bool g_headless = false;                // [stories] PS2X_HEADLESS (init): no window, no events
        int g_headlessW = 640, g_headlessH = 448; // [stories] its size (windowSize)
        uint64_t g_nextFrameNs = 0;
        std::atomic<uint64_t> g_framePeriodNs{1000000000ull / 60u}; // setFrameRate
        std::atomic<bool> g_frameGrid{false};                       // setFrameRate: keepGrid

        // [shared] SDL never puts the app events (WILL_ENTER_BACKGROUND ...) into the queue: only a watcher sees them, in the call that makes
        // them, before a phone's main thread sleeps through the pause. A minimised window is away too. A window that only lost the focus is not.
        bool SDLCALL watchAway(void *, SDL_Event *e)
        {
            switch (e->type)
            {
            case SDL_EVENT_WILL_ENTER_BACKGROUND:
            case SDL_EVENT_DID_ENTER_BACKGROUND:
            case SDL_EVENT_WINDOW_MINIMIZED:
                if (!g_windowAway.exchange(true))
                    std::fprintf(stderr, "[platform] %.1f s: the window is away\n", SDL_GetTicks() / 1000.0);
                break;
            case SDL_EVENT_DID_ENTER_FOREGROUND:
            case SDL_EVENT_WINDOW_RESTORED:
            case SDL_EVENT_WINDOW_MAXIMIZED:
            case SDL_EVENT_WINDOW_FOCUS_GAINED:
                if (g_windowAway.exchange(false))
                    std::fprintf(stderr, "[platform] %.1f s: the window is back\n", SDL_GetTicks() / 1000.0);
                break;
            default:
                break;
            }
            return true;
        }

        std::array<std::atomic<bool>, KEY_COUNT> g_keys{};
        std::array<bool, KEY_COUNT> g_keysPrev{}; // main thread
        std::array<bool, KEY_COUNT> g_keysPressed{};
        std::array<std::atomic<bool>, MOUSE_BUTTON_COUNT> g_mouse{};
        std::atomic<float> g_mouseX{0.0f}, g_mouseY{0.0f}; // mousePosition
        std::atomic<bool> g_mouseOver{false};
        std::array<std::atomic<bool>, GAMEPAD_BUTTON_COUNT> g_padButtons{};
        std::array<std::atomic<bool>, GAMEPAD_BUTTON_COUNT> g_realButtons{}; // [sa] PADMAP: the real pad only
        std::array<std::atomic<float>, AXIS_COUNT> g_realAxes{};
        std::array<std::atomic<float>, AXIS_COUNT> g_padAxes{};
        std::atomic<bool> g_padConnected{false};
        std::atomic<int> g_padFamily{0}; // GamepadFamily
        SDL_Gamepad *g_gamepad = nullptr;
        // [sa] the second controller (player 2 of the game's two-player mode): any other pad (Android: gamepads.cpp)
        SDL_Gamepad *g_gamepad2 = nullptr;
        std::array<std::atomic<bool>, GAMEPAD_BUTTON_COUNT> g_pad2Buttons{};
        std::array<std::atomic<float>, AXIS_COUNT> g_pad2Axes{};
        std::atomic<bool> g_pad2Connected{false};
        std::atomic<int> g_padRoles{0}; // setGamepadRoles
#if defined(__ANDROID__)
        constexpr bool kPadPairShares = true; // padassign::route
#else
        constexpr bool kPadPairShares = false;
#endif
        std::atomic<bool> g_seatHoldGame{false}, g_seatHoldMenu{false}; // setGamepadSeatHold
        std::atomic<int64_t> g_touchPadNs{0};                           // lastTouchPadNs
        bool g_chosen1 = false, g_chosen2 = false;                      // main thread: the seat's pad was chosen for it
        // [sa] pads plugged in / out (takeGamepadChanges), a stand-in pad for test runs (setTestGamepad), when the keyboard /
        // mouse and the first pad were last used (lastKeyboardMouseNs / lastGamepadUseNs)
        std::mutex g_padChangeMutex;
        std::vector<GamepadChange> g_padChanges;
        struct TestPad
        {
            bool on = false;
            std::string name;
            uint32_t buttons = 0;
            float axes[AXIS_COUNT] = {};
        };
        std::mutex g_testPadMutex;
        TestPad g_testPad;             // written by any thread, copied by pumpEvents
        TestPad g_testPadSnap;         // main thread: this pump's copy
        std::atomic<int> g_padCount{0};
        std::string g_padNames[2];     // main thread: the pads in order (first, second)
        // [sa] PADASSIGN: every controller opened (not on Android: gamepads.cpp keeps its own list), the player's choices
        // (setGamepadChoices) and the last assignment as gamepadDevices() reports it
        struct OpenPad
        {
            SDL_Gamepad *pad = nullptr;
            padassign::Device dev;
        };
        std::vector<OpenPad> g_openPads;          // main thread
        std::mutex g_assignMutex;
        padassign::Rules g_padRules;              // g_assignMutex
        std::vector<GamepadDevice> g_padDevices;  // g_assignMutex: as of the last pump
        uint64_t g_testPadAddedNs = 0;            // main thread: when the test pad came (its place in the order)
        int g_testSlot = -1;                      // main thread: the test pad plays player 1 (0) / player 2 (1), -1 neither
        std::atomic<int64_t> g_kbMouseNs{0}, g_padUseNs{0};
        void notePadChange(bool added, const char *name)
        {
            std::lock_guard<std::mutex> lock(g_padChangeMutex);
            if (g_padChanges.size() < 16)
                g_padChanges.push_back({added, name ? name : ""});
        }

        SDL_AudioStream *g_audio = nullptr;
        AudioFill g_audioFill = nullptr;
        std::vector<int16_t> g_audioScratch;

        // window placement (setStartPlacement / onPlacementChanged); main thread
        WindowPlacement g_startPlacement;
        bool g_hasStartPlacement = false;
        PlacementChanged g_placementChanged = nullptr;
        bool g_trackPlacement = false;   // a visible window
        SDL_Rect g_normalRect{};         // the last restored (not maximized / minimized) client area, screen coordinates
        bool g_maximized = false;
        uint64_t g_placementDirtyNs = 0; // time of the last move / resize not reported yet
        WindowPlacement g_reported;      // what the callback last saw (or what the window opened with)
        constexpr uint64_t kPlacementSettleNs = 500000000ull;

        // full screen (setFullscreen); main thread
        bool g_fullscreen = false;
        bool g_hiddenWindow = false;
        bool g_heldWindow = false;   // not opened yet: the launcher shows until there is a picture (offerPicture)
        bool g_wantsPicture = false; // the launcher waits to hear of the first one
        bool g_tellShown = false;    // ... which the next present shows
        uint64_t g_heldSinceNs = 0;  // the loop's first frame while it waits
        std::atomic<int64_t> g_snapshotNs{0}; // inputSnapshotNs
        // frame lead (setFrameLead), main thread
        uint64_t g_leadNs = 0;
        FrameLead g_atLead = nullptr;
        bool g_leadRan = false;
        bool g_slept = false; // the last waitNextFrame waited (frameSlept)
        // keyPressed edges seen by input refreshes between frames, reported at the next frame-start pump
        std::array<bool, KEY_COUNT> g_edgesPending{};
        uint64_t g_mouseMovedNs = 0;
        std::atomic<float> g_realMouseActivity{0.0f}; // [sa] takeRealMouseActivity
        bool g_cursorHidden = false;
        constexpr uint64_t kCursorIdleNs = 2000000000ull;

        // mouse capture and wheel notches (main thread); motion for takeMouseMotion (any thread)
        bool g_wantCapture = false;
        bool g_captured = false;
        // [shared] KBMPHONE (setKeyboardMouseMode): the player's choice, Auto's state (a key or the mouse used since the
        // last finger on the screen), whether the system holds the pointer now (g_captured is the game's wish, which the
        // touch camera drags need too, also with no mouse), and a few lines for the log. SA_KBM_PHONE_OLD=1: as before
        // (the pointer held whenever the game captures, the controls stay).
        std::atomic<int> g_kbmMode{0};
        std::atomic<bool> g_kbmActive{false};
        std::atomic<bool> g_kbmUsed{false};      // a key or the mouse used since the last such device went: it is there, whatever the lists say
        std::atomic<bool> g_kbmConnected{false}; // noteKbmDevices
        std::atomic<bool> g_kbmTouchScreen{false}; // a phone or tablet (uiScreen's touchDevice), for any thread
        bool g_osCaptured = false;
        int g_kbmLogged = 0;
        const bool g_kbmOld = sa_env::is1("SA_KBM_PHONE_OLD");
        std::mutex g_motionMutex;
        float g_motionX = 0.0f, g_motionY = 0.0f;
        // [sa] GYRO: samples of the pad's gyroscope (player 1) or, with none, the phone's own, summed as angles (gyro_aim.h)
        std::mutex g_gyroMutex;
        gyro::Integrator g_gyroSum;                  // under g_gyroMutex
        std::atomic<bool> g_gyroWanted{false};       // setGyroWanted: the sensors run only while a setting asks for them
        SDL_Sensor *g_phoneGyro = nullptr;           // the phone's own gyroscope (mobile builds), main thread
        bool g_phoneGyroOn = false, g_sensorsUp = false; // main thread: it was asked for; SDL's sensors are started
        SDL_JoystickID g_gyroPad = 0;                // main thread: the pad whose gyroscope runs (0: none)
        struct WheelPulses // one direction's notches, played out as short presses
        {
            int pending = 0;
            uint64_t phaseEndNs = 0; // end of the current down or up half
            bool down = false;
            uint64_t queuedNs = 0; // [sa] when the newest queued notch arrived (SA_WHEEL_QUEUE)
        };
        WheelPulses g_wheel[2]; // up, down
        constexpr uint64_t kWheelHalfNs = 50000000ull;
        // [sa] wheel queue (SA_WHEEL_QUEUE=0: the old one, 8 notches per direction played out at 100 ms each, so a flick or
        // trackpad inertia kept changing the weapon / radio up to ~1.4 s after the hand stopped): at most kWheelMaxPending
        // notches wait per direction, a notch the other way drops the waiting ones, and one that waited longer than
        // kWheelStaleNs (a frame hitch, a menu change: the pulses only advance in pumpEvents) is dropped, not released late
        const bool g_wheelQueue = sa_env::defaultOn("SA_WHEEL_QUEUE");
        constexpr int kWheelMaxPending = 2;
        constexpr uint64_t kWheelStaleNs = 300000000ull;
        // [sa] wheel decode (platform/wheel_decode.h): SA_WHEEL_SHIFT_X=0 / SA_WHEEL_ACCUM=0 = the old y-only, round-up decode
        const bool g_wheelShiftX = sa_env::defaultOn("SA_WHEEL_SHIFT_X");
        const bool g_wheelAccum = sa_env::defaultOn("SA_WHEEL_ACCUM");
        wheeldecode::Decoder g_wheelDecoder;
        // [sa] injectWheel's events (the control channel's `wheel`): decoded the same way into pulses of their own, which
        // ps2control::keyDown counts like injected keys (hidden runs ignore the physical ones)
        constexpr SDL_MouseID kSyntheticMouse = 0x5A70C5;
        WheelPulses g_wheelInj[2];
        wheeldecode::Decoder g_wheelInjDecoder;
        std::atomic<bool> g_wheelInjShift{false}; // Shift as the injecting side saw it
        std::atomic<bool> g_wheelInjDown[2]{};

        // vibration (gamepadRumble): wanted motor levels 0..65535, applied by pumpEvents
        std::atomic<uint32_t> g_rumbleWanted{0}; // low << 16 | high
        uint32_t g_rumbleSent = 0;
        uint64_t g_rumbleSentNs = 0;

        struct ScanKey
        {
            SDL_Scancode scancode;
            int key;
        };

        // SDL scancodes (physical positions) for the keys platform.h names.
        const std::vector<ScanKey> &scanKeys()
        {
            static const std::vector<ScanKey> keys = [] {
                std::vector<ScanKey> k = {
                    {SDL_SCANCODE_SPACE, KEY_SPACE}, {SDL_SCANCODE_APOSTROPHE, KEY_APOSTROPHE}, {SDL_SCANCODE_COMMA, KEY_COMMA},
                    {SDL_SCANCODE_MINUS, KEY_MINUS}, {SDL_SCANCODE_PERIOD, KEY_PERIOD}, {SDL_SCANCODE_SLASH, KEY_SLASH},
                    {SDL_SCANCODE_SEMICOLON, KEY_SEMICOLON}, {SDL_SCANCODE_EQUALS, KEY_EQUAL},
                    {SDL_SCANCODE_LEFTBRACKET, KEY_LEFT_BRACKET}, {SDL_SCANCODE_BACKSLASH, KEY_BACKSLASH},
                    {SDL_SCANCODE_RIGHTBRACKET, KEY_RIGHT_BRACKET}, {SDL_SCANCODE_GRAVE, KEY_GRAVE},
                    {SDL_SCANCODE_ESCAPE, KEY_ESCAPE}, {SDL_SCANCODE_RETURN, KEY_ENTER}, {SDL_SCANCODE_TAB, KEY_TAB},
                    {SDL_SCANCODE_BACKSPACE, KEY_BACKSPACE}, {SDL_SCANCODE_INSERT, KEY_INSERT}, {SDL_SCANCODE_DELETE, KEY_DELETE},
                    {SDL_SCANCODE_RIGHT, KEY_RIGHT}, {SDL_SCANCODE_LEFT, KEY_LEFT}, {SDL_SCANCODE_DOWN, KEY_DOWN},
                    {SDL_SCANCODE_UP, KEY_UP}, {SDL_SCANCODE_PAGEUP, KEY_PAGE_UP}, {SDL_SCANCODE_PAGEDOWN, KEY_PAGE_DOWN},
                    {SDL_SCANCODE_HOME, KEY_HOME}, {SDL_SCANCODE_END, KEY_END}, {SDL_SCANCODE_KP_ENTER, KEY_KP_ENTER},
                    {SDL_SCANCODE_LSHIFT, KEY_LEFT_SHIFT}, {SDL_SCANCODE_LCTRL, KEY_LEFT_CONTROL}, {SDL_SCANCODE_LALT, KEY_LEFT_ALT},
                    {SDL_SCANCODE_RSHIFT, KEY_RIGHT_SHIFT}, {SDL_SCANCODE_RCTRL, KEY_RIGHT_CONTROL}, {SDL_SCANCODE_RALT, KEY_RIGHT_ALT},
                    {SDL_SCANCODE_0, KEY_ZERO}, {SDL_SCANCODE_CAPSLOCK, KEY_CAPS_LOCK},
                    {SDL_SCANCODE_KP_PERIOD, KEY_KP_DECIMAL}, {SDL_SCANCODE_KP_DIVIDE, KEY_KP_DIVIDE},
                    {SDL_SCANCODE_KP_MULTIPLY, KEY_KP_MULTIPLY}, {SDL_SCANCODE_KP_MINUS, KEY_KP_SUBTRACT},
                    {SDL_SCANCODE_KP_PLUS, KEY_KP_ADD},
                    // [shared] KEYLAYOUT: the ISO and JIS keys (before: not read at all)
                    {SDL_SCANCODE_NONUSBACKSLASH, KEY_NON_US_BACKSLASH}, {SDL_SCANCODE_INTERNATIONAL1, KEY_INTL_RO},
                    {SDL_SCANCODE_INTERNATIONAL3, KEY_INTL_YEN}, {SDL_SCANCODE_INTERNATIONAL2, KEY_INTL_HIRAGANA},
                    {SDL_SCANCODE_INTERNATIONAL4, KEY_INTL_HENKAN}, {SDL_SCANCODE_INTERNATIONAL5, KEY_INTL_MUHENKAN},
                    {SDL_SCANCODE_LANG1, KEY_LANG_KANA}, {SDL_SCANCODE_LANG2, KEY_LANG_EISU},
                };
                for (int i = 0; i < 26; ++i)
                    k.push_back({static_cast<SDL_Scancode>(SDL_SCANCODE_A + i), KEY_A + i});
                for (int i = 0; i < 9; ++i) // SDL orders 1..9 then 0
                    k.push_back({static_cast<SDL_Scancode>(SDL_SCANCODE_1 + i), KEY_ONE + i});
                for (int i = 0; i < 12; ++i)
                    k.push_back({static_cast<SDL_Scancode>(SDL_SCANCODE_F1 + i), KEY_F1 + i});

                k.push_back({SDL_SCANCODE_KP_0, KEY_KP_0});
                for (int i = 0; i < 9; ++i)
                    k.push_back({static_cast<SDL_Scancode>(SDL_SCANCODE_KP_1 + i), KEY_KP_1 + i});
                return k;
            }();
            return keys;
        }

        // [shared] KEYLAYOUT: what each key types in the current keyboard layout, without Shift (0: nothing known; the
        // names fall back to the fixed US ones). Filled on the main thread at init and on SDL_EVENT_KEYMAP_CHANGED; read
        // from any thread. SA_KEY_LAYOUT_NAMES=0: the fixed names always (the old behaviour).
        std::array<std::atomic<uint32_t>, KEY_COUNT> g_layoutChar{};

        void refreshLayoutNames()
        {
            static const bool on = sa_env::defaultOn("SA_KEY_LAYOUT_NAMES");
            if (!on || g_headless)
                return;
            int changed = 0;
            for (const ScanKey &k : scanKeys())
            {
                if (!keyFollowsLayout(k.key))
                    continue;
                // key_event true: SDL's keycode options apply (SDL_HINT_KEYCODE_OPTIONS, by default french_numbers and
                // latin_letters): AZERTY's number row reads 1..0, a Russian keyboard's letters read as Latin ones, the
                // same letters the keys answer to in mods and game texts
                const SDL_Keycode code = SDL_GetKeyFromScancode(k.scancode, SDL_KMOD_NONE, true);
                uint32_t typed = (code & SDLK_SCANCODE_MASK) ? 0u : static_cast<uint32_t>(code);
                if (typed == 'i' && SDL_GetKeyFromScancode(k.scancode, SDL_KMOD_SHIFT, false) == 0x130) // (key_event true ignores Shift)
                    typed = 0x130; // Turkish: this key's capital is İ, the dotless one's I (keyCapOf)
                if (g_layoutChar[k.key].exchange(typed, std::memory_order_relaxed) != typed)
                    ++changed;
            }
            if (!changed)
                return;
            std::string row; // the US key = its name now, for a few keys that differ between layouts
            char fixed[16];
            for (int key : {KEY_Q, KEY_W, KEY_Y, KEY_Z, KEY_A, KEY_M, KEY_I, KEY_ONE, KEY_SEMICOLON, KEY_APOSTROPHE, KEY_LEFT_BRACKET, KEY_NON_US_BACKSLASH})
                row += std::string(row.empty() ? "" : " ") + keyNameOf(key, fixed) + "=" + keyName(key);
            std::fprintf(stderr, "[platform] keyboard layout: %d key name(s) changed (%s)\n", changed, row.c_str());
        }

        GamepadFamily familyOf(SDL_GamepadType type)
        {
            switch (type)
            {
            case SDL_GAMEPAD_TYPE_XBOX360:
            case SDL_GAMEPAD_TYPE_XBOXONE:
                return GamepadFamily::Xbox;
            case SDL_GAMEPAD_TYPE_PS3:
            case SDL_GAMEPAD_TYPE_PS4:
            case SDL_GAMEPAD_TYPE_PS5:
                return GamepadFamily::PlayStation;
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
                return GamepadFamily::Nintendo;
            default:
                return GamepadFamily::Other;
            }
        }

        // [sa] PADASSIGN: every controller is opened and listed; assignPads() decides which one is read as player 1 / 2
        // (before: the first two opened, in order). Not on Android (gamepads.cpp).
        void openGamepad(SDL_JoystickID id)
        {
            for (const OpenPad &o : g_openPads)
                if (o.dev.instance == id)
                    return;
            SDL_Gamepad *pad = SDL_OpenGamepad(id);
            if (!pad)
                return;
            OpenPad o;
            o.pad = pad;
            const char *name = SDL_GetGamepadName(pad);
            o.dev.instance = id;
            o.dev.name = name ? name : "";
            o.dev.vendor = SDL_GetGamepadVendor(pad);
            o.dev.product = SDL_GetGamepadProduct(pad);
            o.dev.addedNs = static_cast<uint64_t>(sa_clock::nowNs());
            g_openPads.push_back(o);
            std::fprintf(stderr, "[platform] gamepad: %s (%s)\n", o.dev.name.c_str(), padassign::baseId(o.dev.name, o.dev.vendor, o.dev.product).c_str());
            notePadChange(true, name); // [sa]
        }

        // [sa] GYRO: one gyroscope runs, and only while the setting asks for it and the app is in front: player 1's pad when it has
        // one, else on a phone its own. With the setting off nothing here calls SDL. Main thread, each pump, after assignPads.
        void syncGyro()
        {
            const bool want = g_gyroWanted.load(std::memory_order_relaxed) && !g_inBackground;
            SDL_Gamepad *pad = want && g_gamepad && SDL_GamepadHasSensor(g_gamepad, SDL_SENSOR_GYRO) ? g_gamepad : nullptr;
            const SDL_JoystickID id = pad ? SDL_GetGamepadID(pad) : 0;
            bool changed = false;
            if (id != g_gyroPad)
            {
                if (SDL_Gamepad *before = g_gyroPad ? SDL_GetGamepadFromID(g_gyroPad) : nullptr) // null: unplugged
                    SDL_SetGamepadSensorEnabled(before, SDL_SENSOR_GYRO, false);
                if (pad)
                    SDL_SetGamepadSensorEnabled(pad, SDL_SENSOR_GYRO, true);
                g_gyroPad = id;
                changed = true;
            }
#if defined(__ANDROID__) || defined(SA_IOS)
            const bool phone = want && !pad;
            if (phone != g_phoneGyroOn)
            {
                g_phoneGyroOn = phone; // asked once: a phone without one is not searched at every pump
                changed = true;
                if (!phone)
                {
                    if (g_phoneGyro)
                        SDL_CloseSensor(g_phoneGyro);
                    g_phoneGyro = nullptr;
                    if (g_sensorsUp)
                        SDL_QuitSubSystem(SDL_INIT_SENSOR);
                    g_sensorsUp = false;
                }
                else if ((g_sensorsUp = SDL_InitSubSystem(SDL_INIT_SENSOR)))
                {
                    int n = 0;
                    SDL_SensorID *ids = SDL_GetSensors(&n);
                    for (int i = 0; ids && i < n && !g_phoneGyro; ++i)
                        if (SDL_GetSensorTypeForID(ids[i]) == SDL_SENSOR_GYRO)
                            g_phoneGyro = SDL_OpenSensor(ids[i]);
                    SDL_free(ids);
                    std::fprintf(stderr, "[platform] gyro aiming: %s\n", g_phoneGyro ? "the phone's own gyroscope" : "this phone has no gyroscope");
                }
            }
#endif
            if (changed)
            {
                std::lock_guard<std::mutex> lock(g_gyroMutex);
                g_gyroSum.reset(); // another clock: its first sample must not join the last one
            }
        }

        // [sa] PADASSIGN: which pad plays player 1 / 2 now (g_gamepad, g_gamepad2, g_testSlot), and the list for
        // gamepadDevices(). Main thread, each pump, after the test pad's copy.
        void assignPads()
        {
            static const bool kChoices = sa_env::defaultOn("SA_PAD_ASSIGN"); // 0: the player's choices are not applied (Auto)
            padassign::Rules rules;
            if (kChoices)
            {
                std::lock_guard<std::mutex> lock(g_assignMutex);
                rules = g_padRules;
            }
            std::vector<padassign::Device> devs;
            std::vector<GamepadDevice> list;
#if defined(__ANDROID__)
            sa_android::assignGamepads(rules, g_seatHoldGame.load(std::memory_order_relaxed) ||
                                                  g_seatHoldMenu.load(std::memory_order_relaxed) || sa_android::panelOpen());
            // [android] the seats (gamepads.h); Dear ImGui's menus read player 1's
            if (SDL_Gamepad *pad = sa_android::activeGamepad(); pad != g_gamepad || !g_padManual)
            {
                g_gamepad = pad;
                g_padManual = true;
                if (g_imgui)
                    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, pad ? &g_gamepad : nullptr, pad ? 1 : 0);
            }
            g_gamepad2 = sa_android::activeGamepad2();
            g_testSlot = -1;
            list = sa_android::padDevices();
            // the list says who each pad plays after Controller mode
            g_chosen1 = g_chosen2 = false;
            for (const GamepadDevice &d : list)
            {
                g_chosen1 = g_chosen1 || (d.player == 1 && d.rule == static_cast<int>(padassign::Role::Player1));
                g_chosen2 = g_chosen2 || (d.player == 2 && d.rule == static_cast<int>(padassign::Role::Player2));
            }
            int seat1 = -1, seat2 = -1;
            padassign::route(g_padRoles.load(std::memory_order_relaxed), g_gamepad != nullptr, g_gamepad2 != nullptr,
                             g_chosen1, g_chosen2, seat1, seat2, kPadPairShares);
            for (GamepadDevice &d : list)
                if (const int seat = d.player - 1; seat >= 0)
                    d.player = seat == seat1 ? 1 : seat == seat2 ? 2 : 0;
#else
            for (const OpenPad &o : g_openPads)
                devs.push_back(o.dev);
            const bool test = g_testPadSnap.on;
            if (test)
            {
                if (!g_testPadAddedNs)
                    g_testPadAddedNs = static_cast<uint64_t>(sa_clock::nowNs());
                padassign::Device d;
                d.instance = 0xFFFFFFFFu;
                d.name = g_testPadSnap.name;
                d.addedNs = g_testPadAddedNs;
                devs.push_back(d);
            }
            else
                g_testPadAddedNs = 0;
            padassign::fillIds(devs);
            const padassign::Result r = padassign::assign(devs, rules, padassign::Options{});
            const int nReal = static_cast<int>(g_openPads.size());
            SDL_Gamepad *p1 = r.p1 >= 0 && r.p1 < nReal ? g_openPads[r.p1].pad : nullptr;
            SDL_Gamepad *p2 = r.p2 >= 0 && r.p2 < nReal ? g_openPads[r.p2].pad : nullptr;
            const int slot = !test ? -1 : r.p1 == nReal ? 0 : r.p2 == nReal ? 1 : -1;
            if (p1 != g_gamepad || p2 != g_gamepad2 || slot != g_testSlot)
            {
                auto nameOf = [&](int i) { return i >= 0 ? devs[i].id : std::string("none"); };
                std::fprintf(stderr, "[platform] controllers: player 1 %s, player 2 %s\n", nameOf(r.p1).c_str(), nameOf(r.p2).c_str());
                g_gamepad = p1;
                g_gamepad2 = p2;
                g_testSlot = slot;
                if (g_imgui && kChoices) // the menus read player 1's pad too (not an ignored one SDL listed first)
                    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, p1 ? &g_gamepad : nullptr, p1 ? 1 : 0);
            }
            for (size_t i = 0; i < devs.size(); ++i)
            {
                GamepadDevice g;
                g.id = devs[i].id;
                g.name = devs[i].name;
                g.vendor = devs[i].vendor;
                g.product = devs[i].product;
                g.player = static_cast<int>(i) == r.p1 ? 1 : static_cast<int>(i) == r.p2 ? 2 : 0;
                g.rule = static_cast<int>(r.applied[i]);
                g.usable = devs[i].usable;
                list.push_back(g);
            }
#endif
            std::lock_guard<std::mutex> lock(g_assignMutex);
            g_padDevices = std::move(list);
        }

        void snapshotGamepad()
        {
            static constexpr SDL_GamepadButton kButtons[GAMEPAD_BUTTON_COUNT] = {
                SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
                SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK,
                SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_DPAD_UP,
                SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
            };
            static constexpr SDL_GamepadAxis kAxes[AXIS_COUNT] = {
                SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY,
                SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,
            };
#if defined(__ANDROID__)
            // [android] the on-screen controls (src/android/touch_controls.h) are a second pad merged with the real one:
            // a button held on either, the stick tilted further; a PlayStation pad when they are the only one
            input::VirtualPad touch = input::virtualPadBound(); // through the controller's bindings
            sa_android::noteRealGamepad(g_gamepad != nullptr);
            // the real pad as it is, for the side panel (its focus, Home / Select + Start to open it)
            uint32_t realButtons = 0;
            float realAxes[AXIS_COUNT] = {};
            if (g_gamepad)
            {
                for (int b = 0; b < GAMEPAD_BUTTON_COUNT; ++b)
                    if (SDL_GetGamepadButton(g_gamepad, kButtons[b]))
                        realButtons |= 1u << b;
                if (SDL_GetGamepadButton(g_gamepad, SDL_GAMEPAD_BUTTON_GUIDE))
                    realButtons |= sa_android::kGuideBit;
                for (int a = 0; a < AXIS_COUNT; ++a)
                    realAxes[a] = std::max(-1.0f, SDL_GetGamepadAxis(g_gamepad, kAxes[a]) / 32767.0f);
            }
            sa_android::noteRealPad(realButtons, realAxes);
            // while the panel is open the game reads no pad, and after it closes none until everything is let go (the
            // press that closed it is not the game's)
            static bool blockUntilReleased = false;
            const bool panel = sa_android::panelOpen();
            if (panel)
                blockUntilReleased = true;
            else if (blockUntilReleased && !realButtons && !touch.buttons &&
                     std::fabs(touch.axes[AXIS_LEFT_TRIGGER]) + std::fabs(touch.axes[AXIS_RIGHT_TRIGGER]) +
                             std::fabs(realAxes[AXIS_LEFT_TRIGGER]) + std::fabs(realAxes[AXIS_RIGHT_TRIGGER]) < 0.1f)
                blockUntilReleased = false;
            const bool blocked = blockUntilReleased;
            if (blocked)
            {
                touch.buttons = 0;
                for (float &a : touch.axes)
                    a = 0.0f;
            }
#else
            const bool blocked = false;
            // the on-screen touch controls (platform/touch) on a desktop touchscreen / tablet: the same merge
            const input::VirtualPad touch = input::virtualPadBound();
#endif
            g_padConnected.store(g_gamepad != nullptr || touch.on, std::memory_order_relaxed);
            g_padFamily.store(static_cast<int>(g_gamepad  ? familyOf(SDL_GetGamepadType(g_gamepad))
                                               : touch.on ? GamepadFamily::PlayStation
                                                          : GamepadFamily::None),
                              std::memory_order_relaxed);
            // [sa] the pads in order: the first, the second; a stand-in test pad (setTestGamepad) takes the next free place
            struct Src
            {
                SDL_Gamepad *pad = nullptr;
                const TestPad *test = nullptr;
                SDL_Gamepad *also = nullptr; // a second pad read together with this one (Android: in our menus)
                explicit operator bool() const { return pad || test; }
                bool button(int b) const
                {
                    if (also && SDL_GetGamepadButton(also, kButtons[b]))
                        return true;
                    return pad ? SDL_GetGamepadButton(pad, kButtons[b]) : test && (test->buttons >> b & 1u);
                }
                float axis(int a) const
                {
                    float v = pad ? SDL_GetGamepadAxis(pad, kAxes[a]) / 32767.0f : test ? test->axes[a] : 0.0f;
                    if (also)
                        if (const float w = SDL_GetGamepadAxis(also, kAxes[a]) / 32767.0f; std::fabs(w) > std::fabs(v))
                            v = w;
                    return v < -1.0f ? -1.0f : (v > 1.0f ? 1.0f : v);
                }
            };
            // [sa] PADASSIGN: player 1's pad, player 2's (assignPads); the test pad in the place it was given
            Src phys[2];
            {
                if (g_gamepad)
                    phys[0].pad = g_gamepad;
                else if (g_testSlot == 0 && g_testPadSnap.on)
                    phys[0].test = &g_testPadSnap;
                if (g_gamepad2)
                    phys[1].pad = g_gamepad2;
                else if (g_testSlot == 1 && g_testPadSnap.on)
                    phys[1].test = &g_testPadSnap;
                g_padCount.store((phys[0] ? 1 : 0) + (phys[1] ? 1 : 0), std::memory_order_relaxed);
            }
            if (!g_gamepad && phys[0].test)
                g_padConnected.store(true, std::memory_order_relaxed);
            // the first pad's use (lastGamepadUseNs): a button, a stick or trigger past a third
            if (phys[0])
            {
                bool used = false;
                for (int b = 0; b < GAMEPAD_BUTTON_COUNT && !used; ++b)
                    used = phys[0].button(b);
                for (int a = 0; a < AXIS_COUNT && !used; ++a)
                    used = std::fabs(phys[0].axis(a)) > 0.35f;
                if (used)
                    g_padUseNs.store(sa_clock::nowNs(), std::memory_order_relaxed);
            }
            // [sa] who plays whom (setGamepadRoles, padassign::route)
            int seat1 = -1, seat2 = -1;
            padassign::route(g_padRoles.load(std::memory_order_relaxed), static_cast<bool>(phys[0]), static_cast<bool>(phys[1]),
                             g_chosen1, g_chosen2, seat1, seat2, kPadPairShares);
            Src src1 = seat1 >= 0 ? phys[seat1] : Src{}, src2 = seat2 >= 0 ? phys[seat2] : Src{};
            bool quiet2 = false; // player 2's pad reads as idle (it is working a menu)
#if defined(__ANDROID__)
            if (touch.buttons || std::fabs(touch.axes[AXIS_LEFT_X]) + std::fabs(touch.axes[AXIS_LEFT_Y]) > 0.35f)
                g_touchPadNs.store(sa_clock::nowNs(), std::memory_order_relaxed);
            if (g_seatHoldMenu.load(std::memory_order_relaxed)) // either seated pad works our menus
            {
                src1 = phys[0] ? phys[0] : phys[1];
                src1.also = phys[0] ? phys[1].pad : nullptr;
                quiet2 = true;
            }
#endif
            for (int b = 0; b < GAMEPAD_BUTTON_COUNT; ++b)
                g_padButtons[b].store((!blocked && src1 && src1.button(b)) || (touch.buttons >> b & 1u), std::memory_order_relaxed);
            for (int b = 0; b < GAMEPAD_BUTTON_COUNT; ++b)
                g_realButtons[b].store(!blocked && src1 && src1.button(b), std::memory_order_relaxed);
            for (int a = 0; a < AXIS_COUNT; ++a)
                g_realAxes[a].store(!blocked && src1 ? src1.axis(a) : 0.0f, std::memory_order_relaxed);
            for (int a = 0; a < AXIS_COUNT; ++a)
            {
                float v = src1 && !blocked ? src1.axis(a) : 0.0f;
                if (std::fabs(touch.axes[a]) > std::fabs(v))
                    v = touch.axes[a];
                g_padAxes[a].store(v, std::memory_order_relaxed);
            }
            // [sa] the second controller, as it is
            g_pad2Connected.store(static_cast<bool>(src2), std::memory_order_relaxed);
            for (int b = 0; b < GAMEPAD_BUTTON_COUNT; ++b)
                g_pad2Buttons[b].store(!quiet2 && src2 && src2.button(b), std::memory_order_relaxed);
            for (int a = 0; a < AXIS_COUNT; ++a)
                g_pad2Axes[a].store(!quiet2 && src2 ? src2.axis(a) : 0.0f, std::memory_order_relaxed);
        }

        // The monitor `p` was on: the one with its name and desktop origin, else its name, else its origin (renamed by a
        // driver); 0 when it is gone.
        SDL_DisplayID findDisplay(const WindowPlacement &p)
        {
            int count = 0;
            SDL_DisplayID *ids = SDL_GetDisplays(&count);
            SDL_DisplayID best = 0;
            int bestScore = 0;
            for (int i = 0; ids && i < count; ++i)
            {
                const char *name = SDL_GetDisplayName(ids[i]);
                SDL_Rect b{};
                SDL_GetDisplayBounds(ids[i], &b);
                const int score = (!p.display.empty() && name && p.display == name ? 2 : 0) +
                                  (b.x == p.displayX && b.y == p.displayY ? 1 : 0);
                if (score > bestScore)
                {
                    best = ids[i];
                    bestScore = score;
                }
            }
            SDL_free(ids);
            return best;
        }

        // Puts the new (still hidden) window at the start placement, inside its monitor's usable area (the taskbar left
        // out) with the frame on screen, so a changed resolution cannot strand it. False when the monitor is gone.
        // [shared] The first window, and the one full screen goes back to on a new install: three quarters of the screen's free area
        // across, 16:10, in its middle
        void firstWindowSize(SDL_DisplayID display)
        {
#if !defined(__ANDROID__) && !defined(SA_IOS) // their window is the screen
            SDL_Rect usable{};
            if (!SDL_GetDisplayUsableBounds(display, &usable) || usable.w < 900 || usable.h < 640)
                return; // a small or unknown screen: the size asked for
            int w = usable.w * 3 / 4, h = w * 10 / 16;
            if (h > usable.h * 85 / 100)
                h = usable.h * 85 / 100, w = h * 16 / 10;
            SDL_SetWindowSize(g_window, w, h);
            SDL_SetWindowPosition(g_window, usable.x + (usable.w - w) / 2, usable.y + (usable.h - h) / 2);
#else
            (void)display;
#endif
        }

        struct FrameSize
        {
            int left = 0, top = 0, right = 0, bottom = 0;
        };
        // what the system draws around the window, as the player sees it (Windows' sizing borders at the sides and below are invisible)
        FrameSize frameSize()
        {
            FrameSize f;
            SDL_GetWindowBordersSize(g_window, &f.top, &f.left, &f.bottom, &f.right);
#if defined(_WIN32)
            f.left = f.right = f.bottom = 0;
#endif
            return f;
        }

        bool placeWindow(const WindowPlacement &p)
        {
            const SDL_DisplayID display = findDisplay(p);
            SDL_Rect bounds{}, usable{};
            if (!display || !SDL_GetDisplayBounds(display, &bounds) || !SDL_GetDisplayUsableBounds(display, &usable))
                return false;
            int top = 0, left = 0, bottom = 0, right = 0;
            SDL_GetWindowBordersSize(g_window, &top, &left, &bottom, &right);
            const int w = std::clamp(p.width, 160, std::max(160, usable.w - left - right));
            const int h = std::clamp(p.height, 120, std::max(120, usable.h - top - bottom));
            const int x = std::clamp(bounds.x + p.x, usable.x + left, std::max(usable.x + left, usable.x + usable.w - right - w));
            const int y = std::clamp(bounds.y + p.y, usable.y + top, std::max(usable.y + top, usable.y + usable.h - bottom - h));
            SDL_SetWindowSize(g_window, w, h);
            SDL_SetWindowPosition(g_window, x, y);
            if (p.maximized)
                SDL_MaximizeWindow(g_window); // on the monitor of the restored area; applied when shown
            g_normalRect = {x, y, w, h};
            g_maximized = p.maximized;
            return true;
        }

        bool currentPlacement(WindowPlacement &p)
        {
            if (g_normalRect.w <= 0 || g_normalRect.h <= 0)
                return false;
            const SDL_DisplayID display = SDL_GetDisplayForRect(&g_normalRect);
            SDL_Rect b{};
            if (!display || !SDL_GetDisplayBounds(display, &b))
                return false;
            const char *name = SDL_GetDisplayName(display);
            p.display = name ? name : "";
            p.displayX = b.x;
            p.displayY = b.y;
            p.x = g_normalRect.x - b.x;
            p.y = g_normalRect.y - b.y;
            p.width = g_normalRect.w;
            p.height = g_normalRect.h;
            p.maximized = g_maximized;
            return true;
        }

        bool samePlacement(const WindowPlacement &a, const WindowPlacement &b)
        {
            return a.display == b.display && a.displayX == b.displayX && a.displayY == b.displayY && a.x == b.x &&
                   a.y == b.y && a.width == b.width && a.height == b.height && a.maximized == b.maximized;
        }

        // A move / resize / maximize / restore: remember the restored area (a maximized or minimized window keeps the
        // one it had before).
        void notePlacement()
        {
            if (!g_trackPlacement)
                return;
            const SDL_WindowFlags flags = SDL_GetWindowFlags(g_window);
            if (flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN))
                return; // full screen keeps the window it came from (sa.ini's window.* stay the windowed place)
            g_maximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;
            if (!g_maximized)
            {
                SDL_GetWindowPosition(g_window, &g_normalRect.x, &g_normalRect.y);
                SDL_GetWindowSize(g_window, &g_normalRect.w, &g_normalRect.h);
            }
            g_placementDirtyNs = SDL_GetTicksNS();
        }

        void reportPlacement()
        {
            g_placementDirtyNs = 0;
            WindowPlacement p;
            if (!g_placementChanged || !currentPlacement(p) || samePlacement(p, g_reported))
                return;
            g_reported = p;
            g_placementChanged(p);
        }

        std::atomic<int> g_audioSpeed{1}; // setAudioSpeed: sound rendered this many times faster (fast forward)
        std::vector<int16_t> g_audioFast;  // the faster render, before it is squeezed into the device's frames

        void SDLCALL audioCallback(void *, SDL_AudioStream *stream, int additional, int)
        {
            const uint32_t frames = static_cast<uint32_t>(additional) / 4u;
            if (!frames || !g_audioFill)
                return;
            g_audioScratch.resize(frames * 2u);
            const int speed = g_audioSpeed.load(std::memory_order_relaxed);
            if (speed <= 1)
                g_audioFill(g_audioScratch.data(), frames);
            else
            {
                // fast forward: `speed` times the sound, each output frame the average of `speed` rendered ones (pitched up,
                // as an emulator's fast forward): the streams - music, speech, cutscene audio - keep pace with the game
                g_audioFast.resize(static_cast<size_t>(frames) * 2u * static_cast<size_t>(speed));
                g_audioFill(g_audioFast.data(), frames * static_cast<uint32_t>(speed));
                for (uint32_t f = 0; f < frames; ++f)
                    for (uint32_t c = 0; c < 2u; ++c)
                    {
                        int32_t sum = 0;
                        for (int k = 0; k < speed; ++k)
                            sum += g_audioFast[(static_cast<size_t>(f) * speed + k) * 2u + c];
                        g_audioScratch[f * 2u + c] = static_cast<int16_t>(sum / speed);
                    }
            }
            SDL_PutAudioStreamData(stream, g_audioScratch.data(), static_cast<int>(frames * 4u));
        }

        // ---- PNG ----------------------------------------------------------------------------------------------
        using sa_util::putBe32; // big endian 32 bits appended (util/bytes.h)

        // a PNG chunk: length, type, data, the CRC-32 of type + data (util/crc32.h)
    }

    void setStartPlacement(const WindowPlacement &placement)
    {
        // [shared] 640x448 is what every first window had until 2026-12-22 (the PS2's picture, a stamp on today's screens) and what
        // full-screen players' files still say: no size anyone chose, so the first window's size below
        if (placement.width == 640 && placement.height == 448)
            return;
        g_startPlacement = placement;
        g_hasStartPlacement = true;
    }

    void onPlacementChanged(PlacementChanged callback) { g_placementChanged = callback; }

    // dup-ok: the real one; the other is a headless check's stand-in (tests/bully_settings)
    void setFullscreen(bool on)
    {
        if (on == g_fullscreen)
            return;
        g_fullscreen = on;
        g_mouseMovedNs = SDL_GetTicksNS(); // the cursor stays for a moment after the switch
        if (!g_window || g_hiddenWindow || g_heldWindow)
            return;
        // the fullscreen mode stays NULL: borderless at the desktop's resolution (SDL3's default)
        if (!SDL_SetWindowFullscreen(g_window, on))
            std::fprintf(stderr, "[platform] SDL_SetWindowFullscreen(%d): %s\n", on ? 1 : 0, SDL_GetError());
        SDL_SyncWindow(g_window);
        std::fprintf(stderr, "[platform] %s\n", on ? "full screen" : "windowed");
    }

    // dup-ok: the real one; the other is a headless check's stand-in (tests/bully_settings)
    bool fullscreen() { return g_fullscreen; }

    // dup-ok: the launcher reads the same SDL locale list in its own platform layer; the two programs share no platform code

    std::string systemLanguage()
    {
        int n = 0;
        SDL_Locale **list = SDL_GetPreferredLocales(&n);
        std::string out = "en";
        if (list && n > 0 && list[0] && list[0]->language)
        {
            out = list[0]->language;
            if (list[0]->country && *list[0]->country)
                out += std::string("-") + list[0]->country;
        }
        SDL_free(list);
        return out;
    }

#if defined(_WIN32)
    extern "C" __declspec(dllimport) void *__stdcall GetCurrentProcess();
    extern "C" __declspec(dllimport) int __stdcall SetProcessInformation(void *process, int what, void *data, unsigned long bytes);

    // [sa] SA_HIGH_QOS=1: Windows never runs the game's threads at its power-saving speed. Off: Windows decides, and gives a game in front
    // the full speed anyway; measured on a handheld, hidden, there was no difference (docs/PERFORMANCE.md "Windows' power saving").
    void askHighQos()
    {
        if (!sa_env::flag("SA_HIGH_QOS", false))
            return;
        struct
        {
            unsigned long version = 1, controlMask = 1 /* execution speed */, stateMask = 0 /* not throttled */;
        } state;
        const bool ok = SetProcessInformation(GetCurrentProcess(), 4 /* ProcessPowerThrottling */, &state, sizeof(state)) != 0;
        std::fprintf(stderr, "[platform] full speed asked of Windows (SA_HIGH_QOS): %s\n", ok ? "ok" : "refused");
    }
#endif

    namespace
    {
        // [shared] One window: a place on this desktop that a frame of another program had (the launcher's), with our own frame in it.
        // False when no connected monitor shows it
        bool placeLikeLauncher(const launcher_link::Place &p)
        {
            const SDL_Rect frame{p.x, p.y, p.w, p.h};
            const SDL_Point middle{p.x + p.w / 2, p.y + p.h / 2};
            const SDL_DisplayID display = p.valid() ? SDL_GetDisplayForPoint(&middle) : 0;
            SDL_Rect bounds{}, usable{};
            if (!display || !SDL_GetDisplayBounds(display, &bounds) || !SDL_GetDisplayUsableBounds(display, &usable) ||
                !SDL_HasRectIntersection(&frame, &bounds))
                return false;
            if (p.fullscreen) // the monitor only: an ordinary first window there
            {
                SDL_SetWindowPosition(g_window, bounds.x + 40, bounds.y + 40);
                firstWindowSize(display);
                SDL_GetWindowPosition(g_window, &g_normalRect.x, &g_normalRect.y);
                SDL_GetWindowSize(g_window, &g_normalRect.w, &g_normalRect.h);
                return true;
            }
            const FrameSize f = frameSize();
            const int w = std::clamp(p.w - f.left - f.right, 320, std::max(320, usable.w - f.left - f.right));
            const int h = std::clamp(p.h - f.top - f.bottom, 224, std::max(224, usable.h - f.top - f.bottom));
            const int x = std::clamp(p.x + f.left, usable.x + f.left, std::max(usable.x + f.left, usable.x + usable.w - f.right - w));
            const int y = std::clamp(p.y + f.top, usable.y + f.top, std::max(usable.y + f.top, usable.y + usable.h - f.bottom - h));
            int nowX = 0, nowY = 0, nowW = 0, nowH = 0;
            SDL_GetWindowPosition(g_window, &nowX, &nowY);
            SDL_GetWindowSize(g_window, &nowW, &nowH);
            if (nowX != x || nowY != y || nowW != w || nowH != h)
            {
                SDL_SetWindowSize(g_window, w, h);
                SDL_SetWindowPosition(g_window, x, y);
            }
            if (p.maximized && !g_hiddenWindow)
                SDL_MaximizeWindow(g_window);
            g_normalRect = {x, y, w, h};
            g_maximized = p.maximized;
            return true;
        }

        // our window's place for the launcher: its frame, or in full screen its monitor
        launcher_link::Place ownPlace()
        {
            launcher_link::Place p;
            if (!g_window)
                return p;
            const SDL_WindowFlags flags = SDL_GetWindowFlags(g_window);
            p.fullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;
            p.maximized = !p.fullscreen && (flags & SDL_WINDOW_MAXIMIZED) != 0;
            SDL_Rect r{};
            if (p.fullscreen || p.maximized)
                SDL_GetDisplayBounds(SDL_GetDisplayForWindow(g_window), &r);
            else
            {
                const FrameSize f = frameSize();
                SDL_GetWindowPosition(g_window, &r.x, &r.y);
                SDL_GetWindowSize(g_window, &r.w, &r.h);
                r = {r.x - f.left, r.y - f.top, r.w + f.left + f.right, r.h + f.top + f.bottom};
            }
            p.x = r.x, p.y = r.y, p.w = r.w, p.h = r.h;
            return p;
        }

        // Wayland and Steam's Game Mode let no program place or raise its window: the game opens it as ever
        bool holdsWindow()
        {
            const char *driver = SDL_GetCurrentVideoDriver();
            return !(driver && std::strcmp(driver, "wayland") == 0) && !sa_env::isNonEmpty("GAMESCOPE_WAYLAND_DISPLAY");
        }

        // The window on the desktop, at its place, with the focus
        void openWindow()
        {
            g_trackPlacement = true;
            const bool own = g_hasStartPlacement && placeWindow(g_startPlacement);
            const launcher_link::Place launcher = own ? launcher_link::Place() : link::launcherPlace();
            const bool placed = own || placeLikeLauncher(launcher);
            if (g_hasStartPlacement && !own)
                std::fprintf(stderr, "[platform] monitor '%s' not found: window at another place\n",
                             g_startPlacement.display.c_str());
            if (!placed)
                firstWindowSize(SDL_GetDisplayForWindow(g_window));
            if (g_fullscreen) // on the monitor the window was placed on; leaving it restores that place
            {
                SDL_SetWindowFullscreen(g_window, true);
                std::fprintf(stderr, "[platform] full screen\n");
            }
            g_mouseMovedNs = SDL_GetTicksNS();
            SDL_ShowWindow(g_window);
            SDL_SyncWindow(g_window);
            if (placed && !own && !g_fullscreen && !launcher.maximized)
                placeLikeLauncher(launcher); // X11 knows the frame around the window only now
#if defined(_WIN32)
            // The launcher minimizes itself at Play: Windows hands the focus to some other window before this one exists, and a new
            // window does not get it back by itself (no keys, no gamepad until a click).
            if (!(SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS))
            {
                SDL_SetHint(SDL_HINT_FORCE_RAISEWINDOW, "1");
                SDL_RaiseWindow(g_window);
                SDL_SyncWindow(g_window);
                SDL_SetHint(SDL_HINT_FORCE_RAISEWINDOW, "0");
                std::fprintf(stderr, "[platform] the window opened without the focus: asked for it, %s\n",
                             (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS) ? "got it" : "not given");
            }
#endif
            if (!placed)
                notePlacement();
            currentPlacement(g_reported);
            g_placementDirtyNs = 0;
        }
    }

    bool waitsForPicture() { return g_wantsPicture; }

    void offerPicture(bool real)
    {
        if (!g_wantsPicture)
            return;
        constexpr uint64_t kLongestNs = 20000000000ull; // a loop that runs without a picture: the player sees whatever there is
        const uint64_t now = SDL_GetTicksNS();
        if (!g_heldSinceNs)
            g_heldSinceNs = now;
        if (!real && now - g_heldSinceNs < kLongestNs)
            return;
        g_wantsPicture = false;
        g_tellShown = true;
        if (!std::exchange(g_heldWindow, false)) // a hidden run: placed and said, never shown
        {
            if (!g_hasStartPlacement)
                placeLikeLauncher(link::launcherPlace());
            return;
        }
        openWindow();
    }

    void pictureShown()
    {
        if (std::exchange(g_tellShown, false))
            link::tellShown(ownPlace());
    }

    void handBack()
    {
        if (restarting())
            return link::tellRestart();
        if (link::askBack(g_heldWindow ? launcher_link::Place() : ownPlace()) && g_window && !windowHidden())
            SDL_HideWindow(g_window); // the launcher is where it was
        g_wantsPicture = false;
    }

    bool init(const WindowDesc &desc)
    {
        // [stories] PS2X_HEADLESS=1: the game behind in the one-process host on Android (src/android/stories_host.cpp;
        // docs/ANDROID.md "Both cities on Android"). SDL is the host's, shared with the game in front, and Android has one
        // window: no video init, no window, no event pump here (the front's events stay the front's); hidden (the RHI
        // renders offscreen); its size from the desc (PS2X_HIDDEN_WINDOW). Dear ImGui gets a context of its own, no backend.
        if (sa_env::is1("PS2X_HEADLESS"))
        {
            if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
                std::fprintf(stderr, "[platform] no audio: %s\n", SDL_GetError());
            g_headless = true;
            g_hiddenWindow = true;
            g_headlessW = std::max(desc.width, 1);
            g_headlessH = std::max(desc.height, 1);
            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGui::GetIO().IniFilename = nullptr;
            ImGui::StyleColorsDark();
            installUiFont(); // [uipolish] Inter, rasterised at each drawn size (ui_font.h)
            std::fprintf(stderr, "[platform] headless: no window, no events (%dx%d)\n", g_headlessW, g_headlessH);
            return true;
        }
#if defined(__ANDROID__)
        sa_android::gamepadsInit(); // [android] SDL's joystick hints, before its devices are listed
#endif
        if (g_touchCore) // fingers are the touch controls' first (pumpEvents), then the mouse
            SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
#if defined(__linux__) && !defined(__ANDROID__)
        if (link::linked()) // the launcher's window class: one entry in the taskbar, with its icon
            SDL_SetHint(SDL_HINT_APP_ID, sa_home::fromUtf8(sa_env::strOr("SA_LAUNCHER_EXE")).stem().string().c_str());
#endif
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
        {
            std::fprintf(stderr, "[platform] SDL_Init: %s\n", SDL_GetError());
            return false;
        }
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
            std::fprintf(stderr, "[platform] no audio: %s\n", SDL_GetError());
        refreshLayoutNames(); // [shared] KEYLAYOUT
        SDL_AddEventWatch(&watchAway, nullptr);

#if defined(_WIN32)
        askHighQos();
#endif

#if defined(__APPLE__) && !defined(SA_IOS)
        SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0"); // [shared] or Command + W sends a quit of its own (pumpEvents)
#endif
        // created hidden, placed, then shown: no flash at the default place
        SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN | (desc.vulkan ? SDL_WINDOW_VULKAN : 0);
#if defined(__APPLE__)
        // macOS: Metal (metalLayer), and the Retina screen's own pixels (the window's size stays in points). [sa] Not
        // with SA_RHI=vulkan (MoltenVK, docs/BACKEND_PARITY.md): SDL refuses METAL together with VULKAN ("conflicting
        // window graphics flags"), and its Vulkan window has a Metal layer of its own
        flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY | (desc.vulkan ? 0 : SDL_WINDOW_METAL);
#endif
#if defined(__ANDROID__)
        // [android] SDL picks the activity's orientation from the window (a resizable one may turn either way, over the
        // manifest's sensorLandscape): landscape only, both ways round. Full screen hides the status and navigation bars.
        SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
        flags |= SDL_WINDOW_FULLSCREEN;
        // [android] a custom GPU driver (gpu_driver.h): the window without SDL's Vulkan (it would load the system's
        // libvulkan.so for SDL_Vulkan_CreateSurface, which can't take the custom driver's instance; the surface is made
        // through the custom driver instead, vulkanCreateSurface)
        if (desc.vulkan && sa_android::customDriverActive())
            flags &= ~static_cast<SDL_WindowFlags>(SDL_WINDOW_VULKAN);
#endif
#if defined(SA_IOS)
        flags |= SDL_WINDOW_FULLSCREEN; // [ios] the whole screen, landscape (src/ios/ios_main.mm sets SDL's orientations)
#endif
        g_window = SDL_CreateWindow(desc.title, desc.width, desc.height, flags);
        if (!g_window)
        {
            std::fprintf(stderr, "[platform] SDL_CreateWindow: %s\n", SDL_GetError());
#if defined(__ANDROID__)
            // [android] a Vulkan window fails here when the phone has no Vulkan library: say so, never a black screen
            sa_android::rendererFailed("The game's window could not be made", std::string("SDL_CreateWindow: ") + SDL_GetError());
#endif
            return false;
        }
        g_hiddenWindow = desc.hidden;
        g_wantsPicture = link::linked() && !link::startedAgain() && holdsWindow();
        g_heldWindow = g_wantsPicture && !desc.hidden;
        g_heldSinceNs = 0;
        if (!desc.hidden && !g_heldWindow)
            openWindow();

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::StyleColorsDark();
        installUiFont(); // [uipolish]
        g_imgui = ImGui_ImplSDL3_InitForOther(g_window);
        if (!g_imgui)
            std::fprintf(stderr, "[platform] Dear ImGui input backend failed\n");
        return true;
    }

    void shutdown()
    {
        if (!g_window)
            return;
        if (sa_env::is1("SA_TEST_SHUTDOWN_HANG")) // [launcherfix] tests: the shutdown guard (quitWatchdog) ends it
            std::this_thread::sleep_for(std::chrono::hours(1));
        if (g_placementDirtyNs)
            reportPlacement();
        g_trackPlacement = false;
        audioClose();
        if (g_imgui)
        {
            ImGui_ImplSDL3_Shutdown();
            g_imgui = false;
        }
        if (ImGui::GetCurrentContext())
            ImGui::DestroyContext();
#if defined(__ANDROID__)
        g_gamepad = nullptr; // [android] gamepads.cpp's
        g_gamepad2 = nullptr;
        sa_android::gamepadsShutdown();
#endif
        for (OpenPad &o : g_openPads) // [sa] PADASSIGN: g_gamepad / g_gamepad2 are two of these
            SDL_CloseGamepad(o.pad);
        g_openPads.clear();
        g_gamepad = nullptr;
        g_gamepad2 = nullptr;
#if defined(__APPLE__)
        if (g_metalView)
            SDL_Metal_DestroyView(g_metalView);
        g_metalView = nullptr;
#endif
        if (g_window)
            SDL_DestroyWindow(g_window);
        g_window = nullptr;
        SDL_Quit();
    }

    bool ready() { return g_window != nullptr || g_headless; }

    void *nativeWindow()
    {
        if (!g_window)
            return nullptr;
#if defined(_WIN32)
        return SDL_GetPointerProperty(SDL_GetWindowProperties(g_window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#else
        return nullptr;
#endif
    }

    bool windowHidden() { return g_hiddenWindow || g_heldWindow; }
    bool windowHeld() { return g_heldWindow; }
    bool windowMinimized() { return g_window && !windowHidden() && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_MINIMIZED) != 0; }
    bool hosted() { return false; }

#if defined(_WIN32)
    extern "C" __declspec(dllimport) int __stdcall AllowSetForegroundWindow(unsigned long processId);
    extern "C" __declspec(dllimport) void *__stdcall GetCurrentProcess();
    extern "C" __declspec(dllimport) int __stdcall SetPriorityClass(void *process, unsigned long priorityClass);
#endif

    void setProcessPriority(int level)
    {
#if defined(_WIN32)
        constexpr unsigned long kAbove = 0x00008000ul, kNormal = 0x00000020ul, kBelow = 0x00004000ul;
        static int last = 99;
        if (level == last)
            return;
        last = level;
        if (SetPriorityClass(GetCurrentProcess(), level > 0 ? kAbove : level < 0 ? kBelow : kNormal))
            std::fprintf(stderr, "[platform] process priority %s\n", level > 0 ? "above normal" : level < 0 ? "below normal" : "normal");
#else
        (void)level;
#endif
    }

    void setWindowShown(bool shown, int x, int y, int w, int h, bool fullscreen) // [dualworld]
    {
        if (g_headless) // [stories] never shown (the one surface stays the front's); its size follows the front's
        {
            if (w > 0 && h > 0)
                g_headlessW = w, g_headlessH = h;
            return;
        }
        if (!g_window)
            return;
        // [parity] the mouse capture starts over: let go here, taken again by the next input frame once the window has
        // the focus (a hidden window may have lost the relative mode without a focus-lost event)
        if (g_captured)
        {
            SDL_SetWindowRelativeMouseMode(g_window, false);
            g_captured = g_osCaptured = false;
        }
        if (!shown)
        {
            if (w > 0 && h > 0) // [parity] kept at the shown window's size while hidden ("Match window" resolution)
                SDL_SetWindowSize(g_window, w, h);
            SDL_HideWindow(g_window); // the mouse capture follows next frame (setMouseCaptured: never while hidden)
            g_hiddenWindow = true;
            return;
        }
        // [parity] the window's real state, not g_fullscreen: a hidden window's setFullscreen (the setting, synced from
        // the other game) only notes the wish, so g_fullscreen may say full screen while the window is not
        const bool isFull = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0;
        if (w > 0 && h > 0)
        {
            if (isFull && !fullscreen)
                SDL_SetWindowFullscreen(g_window, false);
            SDL_SetWindowSize(g_window, w, h);
            SDL_SetWindowPosition(g_window, x, y);
        }
        g_hiddenWindow = false;
        SDL_ShowWindow(g_window);
        if (w > 0)
        {
            g_fullscreen = fullscreen;
            if (fullscreen != ((SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0))
                SDL_SetWindowFullscreen(g_window, fullscreen);
        }
        SDL_SetHint(SDL_HINT_FORCE_RAISEWINDOW, "1");
        SDL_RaiseWindow(g_window);
        SDL_SyncWindow(g_window);
        g_mouseMovedNs = SDL_GetTicksNS();
    }

    void windowRect(int &x, int &y, int &w, int &h)
    {
        x = y = w = h = 0;
        if (!g_window)
            return;
        SDL_GetWindowPosition(g_window, &x, &y);
        SDL_GetWindowSize(g_window, &w, &h);
    }

    void allowOtherForeground()
    {
#if defined(_WIN32)
        AllowSetForegroundWindow(static_cast<unsigned long>(-1)); // ASFW_ANY (user32; windows.h kept out of this file)
#endif
    }

#if defined(__APPLE__)
    void *metalLayer()
    {
        if (!g_window)
            return nullptr;
        if (!g_metalView)
            g_metalView = SDL_Metal_CreateView(g_window);
        if (!g_metalView)
        {
            std::fprintf(stderr, "[platform] SDL_Metal_CreateView: %s\n", SDL_GetError());
            return nullptr;
        }
        return SDL_Metal_GetLayer(g_metalView);
    }
#else
    void *metalLayer() { return nullptr; }
#endif

    const char *const *vulkanInstanceExtensions(uint32_t *count)
    {
        Uint32 n = 0;
        const char *const *names = SDL_Vulkan_GetInstanceExtensions(&n);
        if (count)
            *count = names ? n : 0;
        if (!names)
            std::fprintf(stderr, "[platform] SDL_Vulkan_GetInstanceExtensions: %s\n", SDL_GetError());
        return names;
    }

    bool vulkanCreateSurface(void *instance, uint64_t *surface)
    {
#if defined(__ANDROID__)
        // [android] A custom GPU driver (gpu_driver.h): its own vkCreateAndroidSurfaceKHR on the window's ANativeWindow;
        // SDL's would go through the system loader, which doesn't know this instance
        if (sa_android::customDriverActive())
        {
            void *window = g_window ? SDL_GetPointerProperty(SDL_GetWindowProperties(g_window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER,
                                                             nullptr)
                                    : nullptr;
            if (sa_android::createCustomSurface(instance, window, surface))
                return true;
            std::fprintf(stderr, "[platform] no window surface from the custom GPU driver\n");
            return false;
        }
#endif
        VkSurfaceKHR made{};
        if (!g_window || !SDL_Vulkan_CreateSurface(g_window, static_cast<VkInstance>(instance), nullptr, &made))
        {
            std::fprintf(stderr, "[platform] SDL_Vulkan_CreateSurface: %s\n", SDL_GetError());
            return false;
        }
        *surface = reinterpret_cast<uint64_t>(made);
        return true;
    }

    uint32_t surfaceGeneration() { return g_surfaceGeneration; }
    bool inBackground() { return g_inBackground; }
    bool windowAway() { return g_windowAway.load(std::memory_order_relaxed); }
    void injectAway(bool away)
    {
        SDL_Event e{};
        e.type = away ? SDL_EVENT_WILL_ENTER_BACKGROUND : SDL_EVENT_DID_ENTER_FOREGROUND;
        SDL_PushEvent(&e); // watchers see it in this call, as SDL's own
    }

#if defined(__ANDROID__)
    namespace
    {
        // libnativewindow's (API 30), looked up as an earlier Android port does: not every NDK's libandroid stub carries it
        void applyWindowFrameRate(float fps)
        {
            using SetFrameRate = int32_t (*)(ANativeWindow *, float, int8_t);
            static SetFrameRate set = [] {
                void *h = dlopen("libnativewindow.so", RTLD_NOW);
                return h ? reinterpret_cast<SetFrameRate>(dlsym(h, "ANativeWindow_setFrameRate")) : nullptr;
            }();
            if (!set || !g_nativeWindow)
                return;
            const int32_t r = set(static_cast<ANativeWindow *>(g_nativeWindow), fps, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
            if (r)
                std::fprintf(stderr, "[platform] ANativeWindow_setFrameRate(%.0f): %d\n", fps, r);
        }

        // [android] Power and heat (docs/ANDROID.md): without frame generation the window asks the system for the host
        // frame rate (60 by default), so a 120 Hz panel (the phone's "High" refresh setting) can run at 60 for the game:
        // the panel and the compositor at 120 cost power for refreshes that show nothing new. Asked again for each new
        // native window and when the rate changes; frame generation asks for its own rates (setWindowFrameRate) and is
        // left alone until it hands the window back (switched off live: a negative rate).
        bool g_windowRateClaimed = false; // setWindowFrameRate was called (frame generation)
        void *g_votedWindow = nullptr;
        uint64_t g_votedPeriodNs = 0;

        void voteWindowFrameRate(uint64_t periodNs)
        {
            if (g_windowRateClaimed || !g_nativeWindow || g_nativeWindowGone ||
                (g_nativeWindow == g_votedWindow && periodNs == g_votedPeriodNs))
                return;
            g_votedWindow = g_nativeWindow;
            g_votedPeriodNs = periodNs;
            const double hz = 1e9 / static_cast<double>(periodNs);
            const float fps = hz > 240.5 ? 0.0f : static_cast<float>(hz); // unlimited: no preference
            applyWindowFrameRate(fps);
            std::fprintf(stderr, "[platform] window frame rate %.0f fps asked for (power)\n", fps);
        }

        // [android] One sleep to the frame's time: SDL_DelayPrecise sleeps 1 ms at a time and then spins (SDL 3.4,
        // SDL_timer.c: ~16 wake-ups a 60 Hz frame, and a spin up to the worst oversleep it has seen), which keeps a core
        // awake and its clock up. Android's timers are high resolution (50 us of slack for an app thread), so a plain
        // nanosleep lands within a fraction of a millisecond; the frame times are absolute (g_nextFrameNs), so a late
        // wake-up does not add up.
        void sleepNs(uint64_t ns)
        {
            timespec ts{static_cast<time_t>(ns / 1000000000ull), static_cast<long>(ns % 1000000000ull)};
            while (nanosleep(&ts, &ts) != 0 && errno == EINTR)
            {
            }
        }
    }
#endif

    namespace
    {
        std::atomic<int> g_fgOn{sa_env::intOr("SA_LSFG", 0) != 0 ? 1 : 0};
        std::atomic<int> g_fgMult{std::clamp(sa_env::intOr("SA_LSFG_MULT", 2), 2, 4)};
        std::atomic<int> g_fgFlow{std::clamp(sa_env::intOr("SA_LSFG_FLOW", 50), 25, 100)};
    }

    bool frameGen(int *multiplier, int *flow)
    {
        if (multiplier)
            *multiplier = g_fgMult.load(std::memory_order_relaxed);
        if (flow)
            *flow = g_fgFlow.load(std::memory_order_relaxed);
        return g_fgOn.load(std::memory_order_relaxed) != 0;
    }

    void setFrameGen(bool on, int multiplier, int flow)
    {
        g_fgMult = std::clamp(multiplier, 2, 4);
        g_fgFlow = std::clamp(flow, 25, 100);
        g_fgOn = on ? 1 : 0;
        std::fprintf(stderr, "[platform] frame generation %s, x%d, flow %d%%\n", on ? "on" : "off", g_fgMult.load(), g_fgFlow.load());
    }

    namespace
    {
        std::mutex g_fgDllMutex;
        std::string g_fgDll = [] { // [android] SA_LSFG_DLL at the start, then setFrameGenDll
            return sa_env::strOr("SA_LSFG_DLL");
        }();
    }

    std::string frameGenDll()
    {
        std::lock_guard<std::mutex> lock(g_fgDllMutex);
        return g_fgDll;
    }

    void setFrameGenDll(const std::string &path)
    {
        std::lock_guard<std::mutex> lock(g_fgDllMutex);
        g_fgDll = path;
    }

    void setAudioSpeed(int speed) { g_audioSpeed.store(std::clamp(speed, 1, 8), std::memory_order_relaxed); }

    void setWindowFrameRate(float fps)
    {
#if defined(__ANDROID__)
        if (fps < 0.0f) // frame generation switched off: the power vote again (voteWindowFrameRate)
        {
            g_windowRateClaimed = false;
            g_votedWindow = nullptr;
            return;
        }
        g_windowRateClaimed = true;
        applyWindowFrameRate(fps);
#else
        (void)fps;
#endif
    }

    namespace
    {
        // a key's went-down edge: kept by refreshes between frames, reported (with the kept ones) at a frame start
        void noteEdge(int k, bool edge, bool frameStart)
        {
            if (!frameStart)
            {
                g_edgesPending[k] = g_edgesPending[k] || edge;
                return;
            }
            g_keysPressed[k] = edge || g_edgesPending[k];
            g_edgesPending[k] = false;
        }
    }

#if defined(__ANDROID__)
    namespace
    {
        // [android] The activity's native window (SDL keeps it as a window property) is destroyed in the background and a
        // new one made on the way back. The app events alone don't tell it reliably (the main thread may sleep through
        // the whole pause in SDL's block-on-pause), so the window itself is watched: gone -> in the background; back
        // after being gone, or another one -> a new surface generation.
        void watchNativeWindow()
        {
            void *now = SDL_GetPointerProperty(SDL_GetWindowProperties(g_window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
            if (!now)
            {
                if (!g_nativeWindowGone)
                    std::fprintf(stderr, "[platform] the native window is gone\n");
                g_nativeWindowGone = true;
                g_inBackground = true;
                return;
            }
            if (g_nativeWindow && (g_nativeWindowGone || now != g_nativeWindow))
            {
                ++g_surfaceGeneration;
                std::fprintf(stderr, "[platform] a new native window (surface generation %u)\n", g_surfaceGeneration);
            }
            g_nativeWindow = now;
            g_nativeWindowGone = false;
            g_inBackground = false;
            // A foldable folded / unfolded resizes the window without a new one, and SDL's window size can lag behind
            // it (the picture then kept the other screen's shape): windowSize reads the native window's own size.
            const int w = ANativeWindow_getWidth(static_cast<ANativeWindow *>(now));
            const int h = ANativeWindow_getHeight(static_cast<ANativeWindow *>(now));
            if (w > 0 && h > 0 && (w != g_nativeWidth.load(std::memory_order_relaxed) || h != g_nativeHeight.load(std::memory_order_relaxed)))
            {
                std::fprintf(stderr, "[platform] native window %dx%d\n", w, h);
                g_nativeWidth.store(w, std::memory_order_relaxed);
                g_nativeHeight.store(h, std::memory_order_relaxed);
            }
        }
    }
#endif

    namespace
    {
        std::mutex g_dropMutex;
        std::vector<std::string> g_dropped; // [sa] paths dropped on the window (mod manager)
    }
    bool requestExternalModsFolder()
    {
#if defined(__ANDROID__)
        return SDL_SendAndroidMessage(0x8001, 0); // SAActivity.MSG_CHOOSE_MODS_FOLDER
#else
        return false;
#endif
    }
    namespace
    {
        void (*g_pickDone)(const std::string &) = nullptr;
        std::string g_pickFilter; // must outlive the dialog
        SDL_DialogFileFilter g_pickFilters[1];
        void SDLCALL pickCallback(void *, const char *const *list, int)
        {
            if (g_pickDone)
                g_pickDone(list && list[0] ? std::string(list[0]) : std::string());
        }
    }
    bool pickFile(const char *title, const char *extension, void (*done)(const std::string &path))
    {
        if (!g_window || !done)
            return false;
        g_pickDone = done;
        g_pickFilter = extension ? extension : "";
        SDL_PropertiesID p = SDL_CreateProperties();
        if (!g_pickFilter.empty())
        {
            g_pickFilters[0] = {"File", g_pickFilter.c_str()};
            SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, g_pickFilters);
            SDL_SetNumberProperty(p, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, 1);
        }
        SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, g_window);
        SDL_SetStringProperty(p, SDL_PROP_FILE_DIALOG_TITLE_STRING, title);
        SDL_ShowFileDialogWithProperties(SDL_FILEDIALOG_OPENFILE, pickCallback, nullptr, p);
        SDL_DestroyProperties(p);
        return true;
    }
    bool readPicked(const std::string &path, std::string &bytes)
    {
        size_t n = 0;
        void *data = SDL_LoadFile(path.c_str(), &n); // content:// addresses too on Android
        if (!data)
            return false;
        bytes.assign(static_cast<const char *>(data), n);
        SDL_free(data);
        return true;
    }
    namespace
    {
        std::vector<std::string> g_args;
    }
    void rememberArgs(int argc, char *argv[])
    {
        g_args.clear();
        for (int i = 0; i < argc; ++i)
            g_args.push_back(argv[i] ? argv[i] : "");
    }
    bool relaunchSelf()
    {
#if defined(__ANDROID__) || defined(SA_IOS) || defined(_WIN32)
        return false;
#else
        if (g_args.empty() || sa_env::off("SA_RELAUNCH"))
            return false;
        std::string exe;
#if defined(__APPLE__)
        {
            char buf[4096];
            uint32_t n = sizeof buf;
            if (_NSGetExecutablePath(buf, &n) == 0)
                exe = buf;
        }
#else
        exe = sa_util::selfExePath();
#endif
        if (exe.empty())
            return false;
        std::vector<std::string> again{exe};
        again.insert(again.end(), g_args.begin() + 1, g_args.end());
        if (restartInPlace(std::move(again))) // [launchers] our launcher waits for this process
        {
            requestQuit("restart");
            return true;
        }
        std::vector<std::string> argv = {"/bin/sh", "-c", "while kill -0 \"$0\" 2>/dev/null; do sleep 0.3; done; exec \"$@\"", std::to_string(getpid()), exe};
        for (size_t i = 1; i < g_args.size(); ++i)
            argv.push_back(g_args[i]);
        const pid_t child = fork();
        if (child < 0)
            return false;
        if (child == 0)
        {
            setsid();
            std::vector<char *> cargv;
            for (std::string &a : argv)
                cargv.push_back(a.data());
            cargv.push_back(nullptr);
            execv("/bin/sh", cargv.data());
            _exit(127);
        }
        g_quit = true;
        return true;
#endif
    }
    std::vector<std::string> takeDroppedPaths()
    {
        std::lock_guard<std::mutex> lock(g_dropMutex);
        std::vector<std::string> out;
        out.swap(g_dropped);
        return out;
    }
    void injectDroppedPath(const std::string &path)
    {
        std::lock_guard<std::mutex> lock(g_dropMutex);
        if (g_dropped.size() < 64)
            g_dropped.push_back(path);
    }

    namespace
    {
        // A finger nothing took, as the mouse for Dear ImGui (its menus) and the input snapshot (the game's own menus)
        void touchMouseEvent(SDL_EventType type, float x, float y)
        {
            g_touchMouseX = x;
            g_touchMouseY = y;
            if (type == SDL_EVENT_MOUSE_BUTTON_DOWN || type == SDL_EVENT_MOUSE_BUTTON_UP)
                g_touchMouseDown = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            g_mouseMovedNs = SDL_GetTicksNS();
            if (!g_imgui || !g_window)
                return;
            SDL_Event m{};
            m.type = type;
            if (type == SDL_EVENT_MOUSE_MOTION)
            {
                m.motion.windowID = SDL_GetWindowID(g_window);
                m.motion.which = SDL_TOUCH_MOUSEID;
                m.motion.x = x;
                m.motion.y = y;
            }
            else
            {
                m.button.windowID = SDL_GetWindowID(g_window);
                m.button.which = SDL_TOUCH_MOUSEID;
                m.button.button = SDL_BUTTON_LEFT;
                m.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
                m.button.clicks = 1;
                m.button.x = x;
                m.button.y = y;
            }
            ImGui_ImplSDL3_ProcessEvent(&m);
        }

        // The system took the finger that is the mouse away (a call, the notification shade, the app left): no let-go where it was, which would
        // press what lies there. The pointer has no place first, then the button is up.
        void loseMouseFinger()
        {
            if (g_mouseFinger == 0 && !g_touchMouseDown)
                return;
            g_mouseFinger = 0;
            g_touchMouseDown = false;
            if (!g_imgui)
                return;
            ImGuiIO &io = ImGui::GetIO();
            io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            io.AddMouseButtonEvent(0, false);
        }

        // [shared] KBMPHONE: a key or the mouse used / a finger on the screen (Auto's switch, keyboardMouseActive)
        void noteKbmUse(const char *what)
        {
            g_kbmUsed.store(true, std::memory_order_relaxed);
            if (g_kbmActive.exchange(true, std::memory_order_relaxed) || g_kbmLogged >= 40)
                return;
            ++g_kbmLogged;
            std::fprintf(stderr, "[platform] %.1f s: %s in use\n", SDL_GetTicks() / 1000.0, what);
        }
        void noteKbmTouch()
        {
            if (!g_kbmActive.exchange(false, std::memory_order_relaxed) || g_kbmLogged >= 40)
                return;
            ++g_kbmLogged;
            std::fprintf(stderr, "[platform] %.1f s: a finger on the screen: the touch controls again\n", SDL_GetTicks() / 1000.0);
        }

        // [shared] KBMPHONE: is a keyboard or mouse connected? Once per pump. "Keyboard and mouse: On" hides the on-screen controls only then
        // (it stayed on with nothing connected, and a phone had no controls at all). The last one gone: Auto shows them at once too.
        // SA_KBM_CONNECTED=0 / 1: tests. Android: SDL keeps no such list there, Java does (CapturedMouseSurface).
        void noteKbmDevices()
        {
            if (!g_kbmTouchScreen.load(std::memory_order_relaxed))
                return;
            static const int fake = sa_env::intOr("SA_KBM_CONNECTED", -1);
#if defined(__ANDROID__)
            const bool now = fake >= 0 ? fake != 0 : sa_android::keyboardMouseConnected();
#else
            const bool now = fake >= 0 ? fake != 0 : SDL_HasKeyboard() || SDL_HasMouse();
#endif
            if (g_kbmConnected.exchange(now, std::memory_order_relaxed) == now)
                return;
            std::fprintf(stderr, "[platform] %.1f s: a keyboard or mouse %s\n", SDL_GetTicks() / 1000.0, now ? "is connected" : "is no longer connected");
            if (!now)
            {
                g_kbmUsed.store(false, std::memory_order_relaxed);
                g_kbmActive.store(false, std::memory_order_relaxed);
            }
        }

        // SDL_EVENT_FINGER_*: the touch controls first (platform/touch); the first finger they do not take is the mouse.
        // A trackpad's fingers are not touches on the screen (the system makes them the mouse already).
        void fingerEvent(const SDL_TouchFingerEvent &f)
        {
            const bool synthetic = f.touchID == kSyntheticTouch;
            if (!g_window || (!synthetic && SDL_GetTouchDeviceType(f.touchID) != SDL_TOUCH_DEVICE_DIRECT))
                return;
            // [shared] KBMPHONE: SDL on Android and iOS makes every left click of a mouse a touch as well (SDL_HINT_MOUSE_TOUCH_EVENTS
            // is on there; its touch device is SDL_MOUSE_TOUCHID). That click is no finger: it neither brings the on-screen controls
            // back nor, while the pointer is held for the game, presses a touch button under the hidden pointer (every shot did both,
            // and Auto lost the keyboard and mouse). With the pointer free (menus) it still clicks the touch menus as before.
            const bool mouseTouch = f.touchID == SDL_MOUSE_TOUCHID && !g_kbmOld;
            if (mouseTouch && g_osCaptured && (f.type == SDL_EVENT_FINGER_DOWN || f.type == SDL_EVENT_FINGER_MOTION))
                return; // a release still goes on: a click begun with the pointer free ends where it began
            int ww = 0, wh = 0;
            SDL_GetWindowSize(g_window, &ww, &wh);
            touch::Finger t;
            t.phase = f.type == SDL_EVENT_FINGER_DOWN     ? touch::Phase::Down
                      : f.type == SDL_EVENT_FINGER_MOTION ? touch::Phase::Move
                      : f.type == SDL_EVENT_FINGER_UP     ? touch::Phase::Up
                                                          : touch::Phase::Cancel;
            t.id = static_cast<uint64_t>(f.fingerID) | (synthetic ? 1ull << 62 : 0ull);
            t.x = f.x * static_cast<float>(ww);
            t.y = f.y * static_cast<float>(wh);
            t.synthetic = synthetic;
            if (t.phase == touch::Phase::Down && !mouseTouch)
                noteKbmTouch(); // [shared] KBMPHONE: the on-screen controls come back at once (touchFrame tells them)
            const bool taken = touch::handleFinger(t);
            if (t.phase == touch::Phase::Cancel && f.fingerID == g_mouseFinger)
                return loseMouseFinger();
            if (t.phase == touch::Phase::Down)
            {
                if (!taken && g_mouseFinger == 0 && !second::secondFingerDown()) // [sa] a finger on the second screen is the pointer
                {
                    g_mouseFinger = f.fingerID;
                    touchMouseEvent(SDL_EVENT_MOUSE_MOTION, t.x, t.y);
                    touchMouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, t.x, t.y);
                }
            }
            else if (f.fingerID == g_mouseFinger)
            {
                if (t.phase == touch::Phase::Move)
                    touchMouseEvent(SDL_EVENT_MOUSE_MOTION, t.x, t.y);
                else
                {
                    touchMouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, t.x, t.y);
                    g_mouseFinger = 0;
                }
            }
        }

        // The phone's vibrator for a press on the touch controls (SDL's haptic device; none on a desktop)
        void touchHaptic(float strength, int ms)
        {
            if (!g_hapticTried)
            {
                g_hapticTried = true;
                if (SDL_InitSubSystem(SDL_INIT_HAPTIC))
                {
                    int count = 0;
                    if (SDL_HapticID *ids = SDL_GetHaptics(&count))
                    {
                        if (count > 0)
                            g_haptic = SDL_OpenHaptic(ids[0]);
                        SDL_free(ids);
                    }
                    if (g_haptic && !SDL_InitHapticRumble(g_haptic))
                    {
                        SDL_CloseHaptic(g_haptic);
                        g_haptic = nullptr;
                    }
                }
                std::fprintf(stderr, "[touch] vibration on a press: %s\n", g_haptic ? "on" : "no vibrator");
            }
            if (g_haptic)
                SDL_PlayHapticRumble(g_haptic, strength, static_cast<Uint32>(ms));
        }

        // Tests: a window resized from outside the main thread (the control channel's `touch viewport`), or on a timetable
        // (SA_TEST_VIEWPORT_SCRIPT="390x844@5;844x390@10": each size from that many seconds after the first pump), as a
        // phone turned or a foldable opened. Applied by the next pump, on the main thread; the window may be hidden.
        std::atomic<int> g_reqW{0}, g_reqH{0};
        void requestWindowSizeInternal(int w, int h)
        {
            g_reqW.store(w);
            g_reqH.store(h);
        }
        void applyTestViewport()
        {
            struct Step
            {
                int w, h;
                double sec;
            };
            static const std::vector<Step> script = [] {
                std::vector<Step> v;
                const char *e = sa_env::rawValue("SA_TEST_VIEWPORT_SCRIPT");
                for (const char *c = e; c && *c;)
                {
                    int w = 0, h = 0;
                    double t = 0.0;
                    int used = 0;
                    if (std::sscanf(c, "%dx%d@%lf%n", &w, &h, &t, &used) >= 3 && w >= 64 && h >= 64)
                        v.push_back({w, h, t});
                    const char *semi = std::strchr(c + (used > 0 ? used : 0), ';');
                    c = semi ? semi + 1 : nullptr;
                }
                return v;
            }();
            static const uint64_t t0 = SDL_GetTicksNS();
            static size_t next = 0;
            if (next < script.size() && static_cast<double>(SDL_GetTicksNS() - t0) * 1e-9 >= script[next].sec)
            {
                requestWindowSizeInternal(script[next].w, script[next].h);
                ++next;
            }
            const int w = g_reqW.exchange(0), h = g_reqH.exchange(0);
            if (w <= 0 || h <= 0 || !g_window)
                return;
            if (g_fullscreen && !g_hiddenWindow)
                return; // a shown full-screen window is not resized from a test
            SDL_SetWindowSize(g_window, w, h);
            SDL_SyncWindow(g_window);
            int aw = 0, ah = 0, pw = 0, ph = 0;
            SDL_GetWindowSize(g_window, &aw, &ah);
            SDL_GetWindowSizeInPixels(g_window, &pw, &ph);
            std::fprintf(stderr, "[viewport] window %dx%d requested, now %dx%d (%dx%d px)\n", w, h, aw, ah, pw, ph);
        }

        // [uipolish] The screen as the overlay UI and the touch controls size themselves on it (uiScreen), once per pump.
        UiScreen g_uiScreen;
        void updateUiScreen()
        {
            if (!g_window)
                return;
            UiScreen u;
            int ww = 0, wh = 0;
            SDL_GetWindowSize(g_window, &ww, &wh);
            // UI coordinates per inch: the content scale is the screen's density over 160 dpi
            const float density = SDL_GetWindowPixelDensity(g_window), scale = SDL_GetWindowDisplayScale(g_window);
            const float content = density > 0.0f && scale > 0.0f ? scale / density : 1.0f;
            u.dpi = content * 160.0f;
            SDL_Rect safe{};
            if (SDL_GetWindowSafeArea(g_window, &safe) && safe.w > 0 && safe.h > 0)
            {
                u.insetL = static_cast<float>(safe.x);
                u.insetT = static_cast<float>(safe.y);
                u.insetR = static_cast<float>(ww - safe.x - safe.w);
                u.insetB = static_cast<float>(wh - safe.y - safe.h);
            }
#if defined(__ANDROID__) || defined(SDL_PLATFORM_IOS)
            u.touchDevice = true;
#endif
            // tests: a phone's or tablet's screen on a desktop (docs/SETTINGS.md "Menu size")
            static const float fakeDpi = [] {
                return static_cast<float>(sa_env::doubleOr("SA_UI_DPI", 0.0));
            }();
            static const bool fakeTouch = sa_env::is1("SA_UI_TOUCH");
            static const char *fakeInsets = sa_env::rawValue("SA_UI_INSETS");
            if (fakeDpi > 10.0f)
                u.dpi = fakeDpi;
            if (fakeTouch)
                u.touchDevice = true;
            if (fakeInsets && *fakeInsets)
                std::sscanf(fakeInsets, "%f,%f,%f,%f", &u.insetL, &u.insetT, &u.insetR, &u.insetB);
            g_uiScreen = u;
            g_kbmTouchScreen.store(u.touchDevice, std::memory_order_relaxed);
        }

        // [shared] KBMPHONE: may the system hold the mouse pointer while the game captures? Always on a computer; on a phone
        // or tablet unless controls.kbm_phone is Off.
        bool kbmPointerAllowed() { return g_kbmOld || !g_uiScreen.touchDevice || g_kbmMode.load(std::memory_order_relaxed) != 2; }

        // Once per pump: the screen as the touch controls lay out on it, then their pad / drags to the input router
        void touchFrame()
        {
            if (!g_window)
                return;
            touch::Host h;
            int ww = 0, wh = 0;
            SDL_GetWindowSize(g_window, &ww, &wh);
            h.w = static_cast<float>(ww);
            h.h = static_cast<float>(wh);
            // UI coordinates per layout unit (1/135 inch)
            const UiScreen &u = g_uiScreen;
            h.unit = u.dpi / 135.0f;
            h.insetL = u.insetL;
            h.insetT = u.insetT;
            h.insetR = u.insetR;
            h.insetB = u.insetB;
            h.touchPrimary = u.touchDevice;
            h.pictureTop = u.touchDevice; // an upright touch screen's picture at the top (present::fitRect)
#if defined(__ANDROID__)
            sa_android::foldState(h.foldAngle, h.foldVertical); // [android] a foldable's hinge
            if (const float density = SDL_GetWindowPixelDensity(g_window); density > 0.0f)
                h.cornerRadius = sa_android::cornerRadiusPx() / density; // [android] the display's rounded corners (pixels to UI coordinates)
            // [sa] TOUCHGAP: the controls keep off the display cutout only. SDL's safe area also holds the system gesture zones and
            // the hidden bars' places (an HONOR phone: about 48,113,277,126 px in landscape, worked back from its screenshot;
            // its cutout is 113 px), which pushed the right cluster far in and squeezed the controls into each other; the edge
            // margin covers the back gesture.
            // SA_TOUCH_OLD_INSETS=1: SDL's safe area as before. SA_UI_INSETS (tests) still wins.
            static const bool oldInsets = sa_env::is1("SA_TOUCH_OLD_INSETS");
            float cut[4];
            static const bool fakeInsets = sa_env::nonEmpty("SA_UI_INSETS") != nullptr;
            if (!oldInsets && !fakeInsets && sa_android::cutoutInsetsPx(cut))
                if (const float density = SDL_GetWindowPixelDensity(g_window); density > 0.0f)
                {
                    h.insetL = cut[0] / density;
                    h.insetT = cut[1] / density;
                    h.insetR = cut[2] / density;
                    h.insetB = cut[3] / density;
                }
#endif
#if defined(__ANDROID__) || defined(SDL_PLATFORM_IOS)
            static const bool hapticSet = (touch::setHapticHook(touchHaptic), true);
            (void)hapticSet;
#endif
            h.realGamepad = g_gamepad != nullptr;
            noteKbmDevices();
            h.keyboardMouse = !g_kbmOld && keyboardMouseActive(); // [shared] KBMPHONE: Auto hides the controls
            h.lookWanted = g_wantCapture && !g_hiddenWindow;
            touch::configure(h);
            touch::frame();
        }
    }

    void requestWindowSize(int width, int height) { requestWindowSizeInternal(width, height); }

    void injectTouch(int phase, uint64_t finger, float fx, float fy)
    {
        if (!g_window || !g_touchCore)
            return;
        SDL_Event e{};
        e.type = phase == 0 ? SDL_EVENT_FINGER_DOWN : phase == 1 ? SDL_EVENT_FINGER_MOTION : phase == 2 ? SDL_EVENT_FINGER_UP : SDL_EVENT_FINGER_CANCELED;
        e.tfinger.touchID = kSyntheticTouch;
        e.tfinger.fingerID = static_cast<SDL_FingerID>(finger + 1); // 0 is no finger
        e.tfinger.x = std::clamp(fx, 0.0f, 1.0f);
        e.tfinger.y = std::clamp(fy, 0.0f, 1.0f);
        e.tfinger.pressure = phase == 2 ? 0.0f : 1.0f;
        e.tfinger.windowID = SDL_GetWindowID(g_window);
        SDL_PushEvent(&e);
    }

    void injectWheel(float x, float y, bool flipped, bool shiftHeld)
    {
        if (!g_window)
            return;
        g_wheelInjShift.store(shiftHeld, std::memory_order_relaxed);
        SDL_Event e{};
        e.type = SDL_EVENT_MOUSE_WHEEL;
        e.wheel.which = kSyntheticMouse;
        e.wheel.x = x;
        e.wheel.y = y;
        e.wheel.direction = flipped ? SDL_MOUSEWHEEL_FLIPPED : SDL_MOUSEWHEEL_NORMAL;
        e.wheel.windowID = SDL_GetWindowID(g_window);
        SDL_PushEvent(&e);
    }

    bool injectedWheelDown(int key)
    {
        return (key == KEY_WHEEL_UP || key == KEY_WHEEL_DOWN) &&
               g_wheelInjDown[key == KEY_WHEEL_UP ? 0 : 1].load(std::memory_order_relaxed);
    }

    // For a report of "the game loses focus": when it went and when it came back (the first 40 changes of a run).
    static void noteFocus(bool gained)
    {
        static int n = 0;
        if (n++ < 40)
            std::fprintf(stderr, "[platform] %.1f s: window %s the focus\n", SDL_GetTicks() / 1000.0, gained ? "got" : "lost");
    }

    void pumpEvents(bool frameStart)
    {
        if (g_headless) // [stories] the queue is the front's: nothing read here, nothing held
        {
            (void)frameStart;
            g_snapshotNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(),
                               std::memory_order_release);
            return;
        }
        SDL_Event e;
        while (SDL_PollEvent(&e))
        {
            if (g_imgui)
                ImGui_ImplSDL3_ProcessEvent(&e);
#if defined(__ANDROID__)
            if (sa_android::gamepadEvent(e)) // [android] every pad looked at, one read (gamepads.h), not the cases below
                continue;
#endif
            switch (e.type)
            {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
#if defined(__APPLE__)
                // [shared] The menu bar's Close is Command + W, and W is walk forward: Command pressed while walking (a screenshot is
                // Command + Shift + 4) closed the game in the middle of play. The red button and Command + Q close it.
                if (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && (SDL_GetModState() & SDL_KMOD_GUI))
                {
                    std::fprintf(stderr, "[platform] Command + W: not closing the game (Command + Q does)\n");
                    break;
                }
#endif
                if (!g_quit) // which of the two, for a report of a game that "just closed"
                    std::fprintf(stderr, "[platform] %.1f s: %s\n", SDL_GetTicks() / 1000.0,
                                 e.type == SDL_EVENT_QUIT ? "asked to quit (Command + Q, the Dock, the launcher or the system)"
                                                          : "the window's close button");
                g_quit = true;
                quitWatchdog("window closed"); // [launcherfix] even if the loop below never gets to look
                break;
            case SDL_EVENT_DROP_FILE: // [sa] a file or folder dropped on the window: the mod manager installs it
                if (e.drop.data && e.drop.data[0])
                    injectDroppedPath(e.drop.data);
                break;
#if defined(SDL_PLATFORM_IOS)
            case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                sa_ios_fix_sdl_view_frame(g_window); // SDL turns its view on an iPad scene (platform_sdl3_uikit.mm)
                break;
#endif
            case SDL_EVENT_WINDOW_MOVED:
            case SDL_EVENT_WINDOW_RESIZED:
#if defined(SDL_PLATFORM_IOS)
                sa_ios_fix_sdl_view_frame(g_window);
#endif
            case SDL_EVENT_WINDOW_MAXIMIZED:
            case SDL_EVENT_WINDOW_RESTORED:
            case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
                notePlacement();
                break;
            case SDL_EVENT_MOUSE_MOTION:
                g_mouseMovedNs = SDL_GetTicksNS();
#if defined(__ANDROID__)
                // [android] a finger's motion SDL turned into the mouse's is not the camera: the on-screen controls' drags
                // are (takeMouseMotion)
                if (e.motion.which == SDL_TOUCH_MOUSEID)
                    break;
#endif
                noteRealMouseActivity(std::fabs(e.motion.xrel) + std::fabs(e.motion.yrel));
                if (std::fabs(e.motion.xrel) + std::fabs(e.motion.yrel) > 2.0f)
                    noteKbmUse("mouse");
                // [shared] KBMPHONE: on a phone a pointer the system does not hold (kbm_phone Off) does not turn the camera
                if (g_captured && (g_osCaptured || !g_uiScreen.touchDevice || g_kbmOld))
                {
                    std::lock_guard<std::mutex> lock(g_motionMutex);
                    g_motionX += e.motion.xrel;
                    g_motionY += e.motion.yrel;
                }
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                g_mouseMovedNs = SDL_GetTicksNS();
#if defined(__ANDROID__)
                if (e.button.which != SDL_TOUCH_MOUSEID)
#endif
                {
                    noteRealMouseActivity(8.0f);
                    if (e.button.which != SDL_TOUCH_MOUSEID)
                        noteKbmUse("mouse");
                }
                break;
            case SDL_EVENT_KEYMAP_CHANGED: // [shared] KEYLAYOUT: the player switched the keyboard layout (or plugged in another keyboard)
                refreshLayoutNames();
                break;
            case SDL_EVENT_KEY_DOWN:
                // [shared] KBMPHONE: a key of a real keyboard (not Back, not the on-screen keyboard typing a name)
                if (!e.key.repeat && e.key.scancode != SDL_SCANCODE_AC_BACK && !(g_window && SDL_TextInputActive(g_window)))
                    noteKbmUse("keyboard");
                break;
            case SDL_EVENT_FINGER_DOWN:
            case SDL_EVENT_FINGER_MOTION:
            case SDL_EVENT_FINGER_UP:
            case SDL_EVENT_FINGER_CANCELED:
                if (g_touchCore)
                    fingerEvent(e.tfinger);
                break;
            default:
                break;
            }
            // the touch layout editor on a computer without a touchscreen: the mouse's left button drags the groups
            if (g_touchCore && touch::editing())
            {
                constexpr uint64_t kMouseFinger = 1ull << 61;
                touch::Finger f;
                f.id = kMouseFinger;
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.which != SDL_TOUCH_MOUSEID && e.button.button == SDL_BUTTON_LEFT)
                {
                    f.phase = touch::Phase::Down;
                    f.x = e.button.x;
                    f.y = e.button.y;
                    touch::handleFinger(f);
                }
                else if (e.type == SDL_EVENT_MOUSE_MOTION && e.motion.which != SDL_TOUCH_MOUSEID && (e.motion.state & SDL_BUTTON_LMASK))
                {
                    f.phase = touch::Phase::Move;
                    f.x = e.motion.x;
                    f.y = e.motion.y;
                    touch::handleFinger(f);
                }
                else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.which != SDL_TOUCH_MOUSEID && e.button.button == SDL_BUTTON_LEFT)
                {
                    f.phase = touch::Phase::Up;
                    f.x = e.button.x;
                    f.y = e.button.y;
                    touch::handleFinger(f);
                }
            }
            switch (e.type)
            {
            case SDL_EVENT_MOUSE_WHEEL:
            {
                const bool injected = e.wheel.which == kSyntheticMouse;
                const bool shift = injected ? g_wheelInjShift.load(std::memory_order_relaxed)
                                            : (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
                const int notches = (injected ? g_wheelInjDecoder : g_wheelDecoder)
                                        .decode(e.wheel.x, e.wheel.y, e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED, shift,
                                                SDL_GetTicksNS(), g_wheelShiftX, g_wheelAccum);
                if (notches != 0)
                {
                    WheelPulses *pp = injected ? g_wheelInj : g_wheel;
                    WheelPulses &p = pp[notches > 0 ? 0 : 1];
                    if (g_wheelQueue)
                    {
                        pp[notches > 0 ? 1 : 0].pending = 0; // [sa] a reversal: the notches still waiting the other way are stale
                        p.pending = std::min(kWheelMaxPending, p.pending + std::abs(notches));
                        p.queuedNs = SDL_GetTicksNS();
                    }
                    else
                        p.pending = std::min(8, p.pending + std::abs(notches));
                }
                break;
            }
#if defined(__ANDROID__)
            case SDL_EVENT_KEY_DOWN:
                // [android] Back comes as a down and an up within a frame, too short for the keyboard snapshot below:
                // Escape is held for a few frames instead (the game's pause menu; the smoke test leaves)
                if (e.key.scancode == SDL_SCANCODE_AC_BACK && !e.key.repeat)
                    g_backHold = 4;
                break;
#endif
            case SDL_EVENT_WILL_ENTER_BACKGROUND: // [android] the native window goes away after this
                std::fprintf(stderr, "[platform] entering the background\n");
                g_inBackground = true;
                if (g_touchCore) // nothing held on the touch controls while away
                {
                    touch::cancelAll();
                    loseMouseFinger();
                }
                break;
            case SDL_EVENT_DID_ENTER_FOREGROUND: // [android] watchNativeWindow decides about the surface
                std::fprintf(stderr, "[platform] back in the foreground\n");
#if !defined(__ANDROID__)
                g_inBackground = false; // [ios] nobody else says so there: the gyroscope stayed off after another app
#endif
                break;
            case SDL_EVENT_WINDOW_FOCUS_GAINED:
                noteFocus(true);
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                noteFocus(false);
                if (g_captured) // Alt+Tab: the cursor is free while the window is in the background
                {
                    SDL_SetWindowRelativeMouseMode(g_window, false);
                    g_captured = g_osCaptured = false;
                }
                break;
            case SDL_EVENT_GAMEPAD_ADDED:
                openGamepad(e.gdevice.which);
                break;
            case SDL_EVENT_GAMEPAD_SENSOR_UPDATE: // [sa] GYRO: player 1's pad only
                if (e.gsensor.sensor == SDL_SENSOR_GYRO && g_gamepad && e.gsensor.which == SDL_GetGamepadID(g_gamepad))
                {
                    float yaw, pitch;
                    gyro::padAxes(e.gsensor.data, yaw, pitch);
                    std::lock_guard<std::mutex> lock(g_gyroMutex);
                    g_gyroSum.sample(e.gsensor.sensor_timestamp ? e.gsensor.sensor_timestamp : SDL_GetTicksNS(), yaw, pitch);
                }
                break;
            case SDL_EVENT_SENSOR_UPDATE: // [sa] GYRO: the phone's own gyroscope (opened only when the pad has none)
                if (g_phoneGyro && e.sensor.which == SDL_GetSensorID(g_phoneGyro))
                {
                    float yaw, pitch;
                    const SDL_DisplayID display = g_window ? SDL_GetDisplayForWindow(g_window) : 0;
                    int turned = display ? gyro::quarterTurns(SDL_GetCurrentDisplayOrientation(display)) : 0;
#if defined(__ANDROID__) // its axes are those of the device's natural way up, which is sideways on many tablets
                    turned -= display ? gyro::quarterTurns(SDL_GetNaturalDisplayOrientation(display)) : 0;
#endif
                    gyro::phoneAxes(turned, e.sensor.data, yaw, pitch);
                    std::lock_guard<std::mutex> lock(g_gyroMutex);
                    g_gyroSum.sample(e.sensor.sensor_timestamp ? e.sensor.sensor_timestamp : SDL_GetTicksNS(), yaw, pitch);
                }
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                // [sa] PADASSIGN: closed and forgotten; assignPads() gives its player to the next pad (as before: player
                // 1 takes over the pad that is left, unless that one is chosen for player 2 or ignored)
                for (size_t i = 0; i < g_openPads.size(); ++i)
                    if (g_openPads[i].dev.instance == e.gdevice.which)
                    {
                        notePadChange(false, g_openPads[i].dev.name.c_str()); // for the game's prompt
                        if (g_gamepad == g_openPads[i].pad)
                            g_gamepad = nullptr;
                        if (g_gamepad2 == g_openPads[i].pad)
                            g_gamepad2 = nullptr;
                        SDL_CloseGamepad(g_openPads[i].pad);
                        g_openPads.erase(g_openPads.begin() + static_cast<long>(i));
                        break;
                    }
                break;
            default:
                break;
            }
        }
#if defined(__ANDROID__)
        watchNativeWindow();
#endif
        // reported once it has settled (a drag sends a stream of moves), so a killed process still keeps it
        if (g_placementDirtyNs && SDL_GetTicksNS() - g_placementDirtyNs >= kPlacementSettleNs)
            reportPlacement();

        int count = 0;
        const bool *state = SDL_GetKeyboardState(&count);
        std::array<bool, KEY_COUNT> now{};
        for (const ScanKey &k : scanKeys())
            if (k.scancode < count && state[k.scancode])
                now[k.key] = true;
#if defined(__ANDROID__)
        if (g_backHold > 0 && frameStart)
        {
            now[KEY_ESCAPE] = true;
            --g_backHold;
        }
        sa_android::applyInjectedKeys(now.data(), KEY_COUNT, frameStart); // the side panel's keys (Escape, F4)
#endif
        for (int k = 0; k < KEY_COUNT; ++k)
        {
            if (k >= KEY_MOUSE_LEFT && k <= KEY_WHEEL_DOWN)
                continue; // below
            noteEdge(k, now[k] && !g_keysPrev[k], frameStart);
            g_keysPrev[k] = now[k];
            g_keys[k].store(now[k], std::memory_order_relaxed);
        }
        float mouseX = 0.0f, mouseY = 0.0f;
        SDL_MouseButtonFlags mouse = SDL_GetMouseState(&mouseX, &mouseY);
        const bool fingerMouse = g_mouseFinger != 0 || g_touchMouseDown; // a finger is the mouse (fingerEvent)
        if (fingerMouse)
        {
            mouseX = g_touchMouseX;
            mouseY = g_touchMouseY;
            if (g_touchMouseDown)
                mouse |= SDL_BUTTON_LMASK;
        }
        {
            // the cursor in drawable pixels (SDL reports window coordinates), while it is over our window
            const float density = g_window ? SDL_GetWindowPixelDensity(g_window) : 1.0f;
            const bool over = g_window && !g_captured && (fingerMouse || (!g_hiddenWindow && !g_heldWindow && SDL_GetMouseFocus() == g_window)); // [shared] a hidden run's finger is only ever the test's own
            g_mouseX.store(mouseX * (density > 0.0f ? density : 1.0f), std::memory_order_relaxed);
            g_mouseY.store(mouseY * (density > 0.0f ? density : 1.0f), std::memory_order_relaxed);
            g_mouseOver.store(over, std::memory_order_relaxed);
        }
        g_mouse[MOUSE_LEFT].store((mouse & SDL_BUTTON_LMASK) != 0, std::memory_order_relaxed);
        g_mouse[MOUSE_RIGHT].store((mouse & SDL_BUTTON_RMASK) != 0, std::memory_order_relaxed);
        g_mouse[MOUSE_MIDDLE].store((mouse & SDL_BUTTON_MMASK) != 0, std::memory_order_relaxed);
        std::array<bool, KEY_WHEEL_DOWN + 1> pseudo{}; // the mouse buttons and wheel notches as keys
        pseudo[KEY_MOUSE_LEFT] = (mouse & SDL_BUTTON_LMASK) != 0;
        pseudo[KEY_MOUSE_RIGHT] = (mouse & SDL_BUTTON_RMASK) != 0;
        pseudo[KEY_MOUSE_MIDDLE] = (mouse & SDL_BUTTON_MMASK) != 0;
        pseudo[KEY_MOUSE_X1] = (mouse & SDL_BUTTON_X1MASK) != 0;
        pseudo[KEY_MOUSE_X2] = (mouse & SDL_BUTTON_X2MASK) != 0;
        const uint64_t nowNs = SDL_GetTicksNS();
        auto playPulse = [nowNs](WheelPulses &p) {
            if (nowNs >= p.phaseEndNs)
            {
                if (p.down) // an up half before the next notch, so each one is a press of its own
                {
                    p.down = false;
                    p.phaseEndNs = nowNs + kWheelHalfNs;
                }
                else if (p.pending > 0 && g_wheelQueue && nowNs - p.queuedNs > kWheelStaleNs)
                    p.pending = 0; // [sa] waited too long (the pumps stood still): dropped, not released as a late burst
                else if (p.pending > 0)
                {
                    --p.pending;
                    p.down = true;
                    p.phaseEndNs = nowNs + kWheelHalfNs;
                }
            }
            return p.down;
        };
        for (int w = 0; w < 2; ++w)
        {
            pseudo[w == 0 ? KEY_WHEEL_UP : KEY_WHEEL_DOWN] = playPulse(g_wheel[w]);
            g_wheelInjDown[w].store(playPulse(g_wheelInj[w]), std::memory_order_relaxed);
        }
        for (int k = KEY_MOUSE_LEFT; k <= KEY_WHEEL_DOWN; ++k)
        {
            noteEdge(k, pseudo[k] && !g_keysPrev[k], frameStart);
            g_keysPrev[k] = pseudo[k];
            g_keys[k].store(pseudo[k], std::memory_order_relaxed);
        }
        {
            // [sa] keyboard / mouse in use (lastKeyboardMouseNs), the stand-in test pad, the pads' names
            bool kb = g_mouseMovedNs && nowNs - g_mouseMovedNs < 100000000ull;
            for (int k = 0; k < KEY_COUNT && !kb; ++k)
                kb = g_keys[k].load(std::memory_order_relaxed);
            if (kb)
                g_kbMouseNs.store(sa_clock::nowNs(), std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> lock(g_testPadMutex);
                g_testPadSnap = g_testPad;
            }
            assignPads(); // [sa] PADASSIGN
            syncGyro();   // [sa] GYRO
            int n = 0;
            for (int slot = 0; slot < 2; ++slot) // player 1's pad, then player 2's
            {
                SDL_Gamepad *p = slot ? g_gamepad2 : g_gamepad;
                if (p)
                {
                    const char *name = SDL_GetGamepadName(p);
                    g_padNames[n++] = name ? name : "Gamepad";
                }
                else if (g_testSlot == slot && g_testPadSnap.on)
                    g_padNames[n++] = g_testPadSnap.name;
            }
            for (; n < 2; ++n)
                g_padNames[n].clear();
        }
        applyTestViewport();
        updateUiScreen(); // [uipolish] the overlay UI's screen (uiScreen), the touch controls' too
        if (g_touchCore) // the touch controls' pad before the snapshot merges it
            touchFrame();
        snapshotGamepad();
#if defined(__ANDROID__)
        sa_android::noteLookWanted(g_wantCapture && !g_hiddenWindow); // [android] a drag on the screen turns the camera
#endif

        // capture follows the wish while the window has the focus (it was let go on focus loss)
        const bool capture = g_wantCapture && windowFocused();
        if (capture != g_captured && g_window)
        {
            g_captured = capture;
            std::lock_guard<std::mutex> lock(g_motionMutex);
            g_motionX = g_motionY = 0.0f;
        }
        // [shared] KBMPHONE: the system holds the pointer only when the mouse may be played with (on a phone: not with
        // controls.kbm_phone Off). On a computer it follows the capture as before.
        const bool holdPointer = capture && kbmPointerAllowed();
        if (holdPointer != g_osCaptured && g_window)
        {
            const bool ok = SDL_SetWindowRelativeMouseMode(g_window, holdPointer);
            g_osCaptured = holdPointer;
            if (g_uiScreen.touchDevice && g_kbmLogged < 40)
            {
                ++g_kbmLogged;
                std::fprintf(stderr, "[platform] %.1f s: mouse pointer %s%s%s\n", SDL_GetTicks() / 1000.0, holdPointer ? "held for the camera" : "let go",
                             ok ? "" : ", refused: ", ok ? "" : SDL_GetError());
            }
        }

        // vibration: sent on a change, and renewed while it lasts (SDL ends a rumble after its duration)
        const uint32_t rumble = g_rumbleWanted.load(std::memory_order_relaxed);
        if (g_gamepad && (rumble != g_rumbleSent || (rumble && nowNs - g_rumbleSentNs > 500000000ull)))
        {
            SDL_RumbleGamepad(g_gamepad, static_cast<Uint16>(rumble >> 16), static_cast<Uint16>(rumble & 0xFFFF), rumble ? 1000 : 0);
            g_rumbleSent = rumble;
            g_rumbleSentNs = nowNs;
        }
        g_snapshotNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(),
                           std::memory_order_release);
    }

    // dup-ok: the real one; the other is a headless check's stand-in (tests/bully_settings)
    int64_t inputSnapshotNs() { return g_snapshotNs.load(std::memory_order_acquire); }

    bool quitRequested() { return g_quit; }

    void requestQuit(const char *why)
    {
        g_quit = true;
        quitWatchdog(why ? why : "quit asked"); // [exit] the guard of a window's close too
    }

    static std::atomic<void (*)()> g_quitHook{nullptr}; // [sa]
    void setQuitHook(void (*hook)()) { g_quitHook.store(hook); }

    void quitWatchdog(const char *why)
    {
#if !defined(__ANDROID__)
        static std::atomic<bool> armed{false};
        if (armed.exchange(true))
            return;
        int ms = 3000;
        if (const auto e = sa_env::optInt("SA_QUIT_WATCHDOG_MS"))
            ms = *e;
        if (ms <= 0)
            return;
        std::string reason = why ? why : "";
        try
        {
            std::thread([ms, reason] {
                std::this_thread::sleep_for(std::chrono::milliseconds(ms));
                std::fprintf(stderr, "[quit] shutdown (%s) had not finished after %d ms: terminating the process\n", reason.c_str(), ms);
                if (auto hook = g_quitHook.load())
                    hook(); // [sa] a quit asked for is not a crash: the run marker goes
                endWithoutHandover(0);
            }).detach();
        }
        catch (...)
        {
        }
#else
        (void)why;
#endif
    }

    void beginFrame()
    {
        if (g_headless) // [stories] Dear ImGui's frame without a backend (the UI code runs, drawn offscreen)
        {
            ImGuiIO &io = ImGui::GetIO();
            io.DisplaySize = ImVec2(static_cast<float>(g_headlessW), static_cast<float>(g_headlessH));
            io.DeltaTime = static_cast<float>(g_framePeriodNs.load(std::memory_order_relaxed)) * 1e-9f;
            ImGui::NewFrame();
            return;
        }
#if defined(__ANDROID__)
        sa_android::noteHostFrame(); // [android] the log's frame line, the GPU's time for the frame rate strip
#endif
        // full screen: the cursor hides while the mouse is still (Dear ImGui's backend would show it again each frame)
        const bool hideCursor = g_fullscreen && !g_hiddenWindow && SDL_GetTicksNS() - g_mouseMovedNs > kCursorIdleNs;
        if (hideCursor != g_cursorHidden)
        {
            g_cursorHidden = hideCursor;
            if (ImGui::GetCurrentContext())
            {
                ImGuiIO &io = ImGui::GetIO();
                io.ConfigFlags = hideCursor ? io.ConfigFlags | ImGuiConfigFlags_NoMouseCursorChange
                                            : io.ConfigFlags & ~ImGuiConfigFlags_NoMouseCursorChange;
            }
            hideCursor ? SDL_HideCursor() : SDL_ShowCursor();
        }
        if (!g_imgui)
            return;
        ImGui_ImplSDL3_NewFrame();
        second::feedTouches(); // [sa] fingers on the second screen (one relaxed load without)
        ImGui::NewFrame();
    }

    void endUiFrame()
    {
        if (g_imgui && g_touchCore && !g_headless)
            touch::draw(); // the touch controls over everything (the foreground draw list)
        if (g_imgui || g_headless)
            ImGui::Render();
    }

    void setFrameRate(double hz, bool keepGrid)
    {
        g_frameGrid.store(keepGrid, std::memory_order_relaxed);
        g_framePeriodNs.store(static_cast<uint64_t>(1e9 / std::clamp(hz, 24.0, 1000.0)), std::memory_order_relaxed);
    }

    bool handheld()
    {
#if defined(__ANDROID__) || defined(SDL_PLATFORM_IOS)
        return true;
#else
        return sa_env::is1("SA_HANDHELD"); // a desktop run that acts as a phone (tests)
#endif
    }

    uint64_t systemRamMb()
    {
        const int mb = SDL_GetSystemRAM();
        return mb > 0 ? static_cast<uint64_t>(mb) : 0;
    }

    int batteryPercent()
    {
        static double asked = -1e9;
        static int percent = -1;
        if (const double now = sa_clock::nowSeconds(); now - asked >= 10.0)
        {
            asked = now, percent = -1;
            SDL_GetPowerInfo(nullptr, &percent);
        }
        return percent;
    }

    void displaySize(int &width, int &height)
    {
        const SDL_DisplayID display = g_window ? SDL_GetDisplayForWindow(g_window) : SDL_GetPrimaryDisplay();
        const SDL_DisplayMode *mode = display ? SDL_GetDesktopDisplayMode(display) : nullptr;
        const float density = mode && mode->pixel_density > 0.0f ? mode->pixel_density : 1.0f;
        width = mode ? static_cast<int>(static_cast<float>(mode->w) * density) : 0;
        height = mode ? static_cast<int>(static_cast<float>(mode->h) * density) : 0;
    }

    // dup-ok: the real one; the other is a headless check's stand-in (tests/bully_settings)
    double displayRefreshHz()
    {
        const SDL_DisplayID display = g_window ? SDL_GetDisplayForWindow(g_window) : SDL_GetPrimaryDisplay();
        const SDL_DisplayMode *mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr;
        return mode && mode->refresh_rate > 1.0f ? mode->refresh_rate : 60.0;
    }

    namespace
    {
        void frameSleep(uint64_t ns)
        {
#if defined(__ANDROID__)
            sleepNs(ns); // [android] power: one sleep, no spin
#elif defined(_WIN32) || defined(__linux__)
            // [sa] one sleep to shortly before the time and a spin of the rest. SDL_DelayPrecise (SA_PRECISE_SLEEP=1) sleeps 1 ms at a time and spins
            // for the worst oversleep it has seen: a third of a core on a handheld at a 60 cap
            static const bool sdl = sa_env::flag("SA_PRECISE_SLEEP", false);
            if (sdl)
                return SDL_DelayPrecise(ns);
#if defined(_WIN32)
            constexpr uint64_t kSpinNs = 500000u; // its best timer wakes 0.5 ms late; a longer spin cost a tenth of a core at 120 fps
#else
            constexpr uint64_t kSpinNs = 300000u;
#endif
            const uint64_t until = SDL_GetTicksNS() + ns;
            if (ns > kSpinNs)
                SDL_DelayNS(ns - kSpinNs);
            while (SDL_GetTicksNS() < until)
                SDL_CPUPauseInstruction();
#else
            SDL_DelayPrecise(ns);
#endif
        }
    }

    void delayPrecise(uint64_t ns) { frameSleep(ns); }

    void waitNextFrame()
    {
        // 60 host frames per second by default, as raylib's SetTargetFPS(60) did; setFrameRate changes it
        const uint64_t kPeriodNs = g_framePeriodNs.load(std::memory_order_relaxed);
#if defined(__ANDROID__)
        if (!g_headless) // [stories] the game in front reports for the process
        {
            sa_android::powerHostFrame(kPeriodNs); // [android] power: ADPF report, thermal readings
            voteWindowFrameRate(kPeriodNs);         // [android] power: the panel at the host rate
        }
#endif
        const uint64_t now = SDL_GetTicksNS();
        g_nextFrameNs = g_nextFrameNs ? g_nextFrameNs + kPeriodNs : now + kPeriodNs;
        g_leadRan = false;
        g_slept = false;
        const bool grid = g_frameGrid.load(std::memory_order_relaxed);
        if (grid && g_nextFrameNs < now && now - g_nextFrameNs < kPeriodNs)
            g_nextFrameNs += kPeriodNs; // less than two periods of work: the next one on the grid
        if (g_nextFrameNs < now)
        {
            // fell behind: don't try to catch up
            g_nextFrameNs = grid ? now - (now - g_nextFrameNs) % kPeriodNs : now;
            return;
        }
        g_slept = true;
        // the frame lead: wake early for its call, then sleep the rest (none when its time has passed)
        const uint64_t lead = std::min(g_leadNs, kPeriodNs);
        if (g_atLead && lead && g_nextFrameNs - lead > now)
        {
            frameSleep(g_nextFrameNs - lead - now);
            g_atLead();
            g_leadRan = true;
            const uint64_t after = SDL_GetTicksNS();
            if (g_nextFrameNs > after)
                frameSleep(g_nextFrameNs - after);
            return;
        }
        frameSleep(g_nextFrameNs - now);
    }

    void setFrameLead(uint64_t leadNs, FrameLead atLead)
    {
        g_leadNs = leadNs;
        g_atLead = atLead;
    }

    bool frameLeadRan() { return g_leadRan; }

    bool frameSlept() { return g_slept; }

    UiScreen uiScreen() { return second::inScope() ? second::outputUiScreen() : g_uiScreen; } // [sa] a menu on the second screen

    // dup-ok: the real one; the other is a headless check's stand-in (tests/bully_settings)
    void windowSize(int &width, int &height)
    {
        width = height = 0;
        if (g_headless) // [stories]
        {
            width = g_headlessW;
            height = g_headlessH;
            return;
        }
#if defined(__ANDROID__)
        if (g_window && !g_nativeWindowGone && g_nativeWidth.load(std::memory_order_relaxed) > 0)
        {
            width = g_nativeWidth.load(std::memory_order_relaxed);
            height = g_nativeHeight.load(std::memory_order_relaxed);
            return;
        }
#endif
        if (g_window)
            SDL_GetWindowSizeInPixels(g_window, &width, &height);
    }

    bool windowFocused()
    {
        return g_window && !windowHidden() && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS) != 0;
    }

    // dup-ok: the real one; the other is a headless check's stand-in (tests/bully_settings)
    bool keyDown(int key) { return key >= 0 && key < KEY_COUNT && g_keys[key].load(std::memory_order_relaxed); }
    // dup-ok: the real one; the other is a headless check's stand-in (tests/bully_settings)
    bool keyPressed(int key) { return key >= 0 && key < KEY_COUNT && g_keysPressed[key]; }
    bool mouseDown(MouseButton button) { return g_mouse[button].load(std::memory_order_relaxed); }
    bool mousePosition(float &x, float &y)
    {
        x = g_mouseX.load(std::memory_order_relaxed);
        y = g_mouseY.load(std::memory_order_relaxed);
        return g_mouseOver.load(std::memory_order_relaxed);
    }
    bool gamepadConnected() { return g_padConnected.load(std::memory_order_relaxed); }
    bool gamepadButton(GamepadButton button) { return g_padButtons[button].load(std::memory_order_relaxed); }
    bool realGamepadButton(GamepadButton button) { return g_realButtons[button].load(std::memory_order_relaxed); }
    float realGamepadAxis(int axis) { return axis >= 0 && axis < AXIS_COUNT ? g_realAxes[axis].load(std::memory_order_relaxed) : 0.0f; }
    float gamepadAxis(GamepadAxis axis) { return g_padAxes[axis].load(std::memory_order_relaxed); }
    void setGamepadRoles(int mode) { g_padRoles.store(mode, std::memory_order_relaxed); }
    void setGamepadSeatHold(bool game, bool menu)
    {
        g_seatHoldGame.store(game, std::memory_order_relaxed);
        g_seatHoldMenu.store(menu, std::memory_order_relaxed);
    }
    bool gamepad2Connected() { return g_pad2Connected.load(std::memory_order_relaxed); }
    bool gamepad2Button(GamepadButton button) { return g_pad2Buttons[button].load(std::memory_order_relaxed); }
    float gamepad2Axis(GamepadAxis axis) { return g_pad2Axes[axis].load(std::memory_order_relaxed); }
    std::vector<GamepadChange> takeGamepadChanges()
    {
        std::lock_guard<std::mutex> lock(g_padChangeMutex);
        std::vector<GamepadChange> out;
        out.swap(g_padChanges);
        return out;
    }
    int gamepadCount() { return g_padCount.load(std::memory_order_relaxed); }
    std::string gamepadNameAt(int index) { return index >= 0 && index < 2 ? g_padNames[index] : std::string(); }
    int64_t lastKeyboardMouseNs() { return g_kbMouseNs.load(std::memory_order_relaxed); }
    int64_t lastGamepadUseNs() { return g_padUseNs.load(std::memory_order_relaxed); }
    int64_t lastTouchPadNs() { return g_touchPadNs.load(std::memory_order_relaxed); }
    void setTestGamepad(bool on, const std::string &name, uint32_t buttons, const float *axes)
    {
        bool was = false;
        {
            std::lock_guard<std::mutex> lock(g_testPadMutex);
            was = g_testPad.on;
            g_testPad.on = on;
            if (!name.empty())
                g_testPad.name = name;
            else if (g_testPad.name.empty())
                g_testPad.name = "Test controller";
            g_testPad.buttons = on ? buttons : 0;
            for (int a = 0; a < AXIS_COUNT; ++a)
                g_testPad.axes[a] = on && axes ? axes[a] : 0.0f;
        }
        if (on != was)
            notePadChange(on, g_testPad.name.c_str());
    }
    bool testGamepadOn()
    {
        std::lock_guard<std::mutex> lock(g_testPadMutex);
        return g_testPad.on;
    }

    std::vector<GamepadDevice> gamepadDevices()
    {
        std::lock_guard<std::mutex> lock(g_assignMutex);
        return g_padDevices;
    }

    bool setGamepadChoices(const std::string &rulesText)
    {
        padassign::Rules r;
        std::string error;
        if (!padassign::Rules::parse(rulesText, r, error))
        {
            std::fprintf(stderr, "[platform] %s (kept the current choices)\n", error.c_str());
            return false;
        }
        std::lock_guard<std::mutex> lock(g_assignMutex);
        g_padRules = r;
        return true;
    }

    std::string gamepadChoices()
    {
        std::lock_guard<std::mutex> lock(g_assignMutex);
        return g_padRules.format();
    }

    GamepadFamily gamepadFamily() { return static_cast<GamepadFamily>(g_padFamily.load(std::memory_order_relaxed)); }

    const char *gamepadName()
    {
        const char *name = g_gamepad ? SDL_GetGamepadName(g_gamepad) : nullptr;
#if defined(__ANDROID__)
        if (!name && g_padConnected.load(std::memory_order_relaxed))
            name = "On-screen controls"; // [android]
#endif
        return name ? name : "";
    }

    void gamepadRumble(float low, float high)
    {
        auto level = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 65535.0f + 0.5f); };
        g_rumbleWanted.store(level(low) << 16 | level(high), std::memory_order_relaxed);
#if defined(__ANDROID__)
        if (!g_headless) // [stories] the game in front's only
            sa_android::noteRumble(level(low) << 16 | level(high)); // [android] the phone's vibrator (Rumble.java)
#endif
    }

    void setMouseCaptured(bool on) { g_wantCapture = on && !g_hiddenWindow; }

    void setKeyboardMouseMode(int mode) { g_kbmMode.store(std::clamp(mode, 0, 2), std::memory_order_relaxed); }
    bool keyboardMouseActive()
    {
        if (!g_kbmTouchScreen.load(std::memory_order_relaxed))
            return false;
        const int mode = g_kbmMode.load(std::memory_order_relaxed);
        static const bool always = sa_env::is1("SA_TOUCH_HIDE_OLD"); // [shared] switch back: On, connected or not
        if (mode == 1)
            return always || g_kbmConnected.load(std::memory_order_relaxed) || g_kbmUsed.load(std::memory_order_relaxed);
        return mode == 0 && g_kbmActive.load(std::memory_order_relaxed);
    }

    void setRawMouseInput(bool on)
    {
        // SDL's relative mode reads the mouse's raw counts (WM_INPUT on Windows); this hint decides whether the system's
        // pointer speed / acceleration curve is applied to them afterwards (SDL_hints.h: default "0", unscaled). "This
        // hint can be set anytime." Set explicitly, so the default stays raw whatever the environment says.
        SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE, on ? "0" : "1");
        static int last = -1;
        if (last != (on ? 1 : 0))
        {
            last = on ? 1 : 0;
            std::fprintf(stderr, "[input] raw mouse input %s (SDL_MOUSE_RELATIVE_SYSTEM_SCALE=%s)\n", on ? "on" : "off",
                         SDL_GetHint(SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE));
        }
    }
    bool mouseCaptured() { return g_captured; }

    // [sa] real mouse use since the last take: counted in the event loop, so it is fresh in menus (where nothing calls
    // takeMouseMotion) and with the mouse not captured. It used to be the last takeMouseMotion's value, which stayed at the
    // last gameplay frame's motion for as long as no one polled: the button prompts then read "keyboard" forever.
    float takeRealMouseActivity() { return g_realMouseActivity.exchange(0.0f, std::memory_order_relaxed); }
    void noteRealMouseActivity(float counts)
    {
        g_realMouseActivity.store(g_realMouseActivity.load(std::memory_order_relaxed) + counts, std::memory_order_relaxed);
    }

    void setGyroWanted(bool on) { g_gyroWanted.store(on, std::memory_order_relaxed); }

    void takeGyro(float &yawRad, float &pitchRad)
    {
        std::lock_guard<std::mutex> lock(g_gyroMutex);
        g_gyroSum.take(yawRad, pitchRad);
    }

    void takeMouseMotion(float &dx, float &dy)
    {
        if (g_headless) // [stories] the drags (and the mouse) are the game in front's: never taken here
        {
            dx = dy = 0.0f;
            return;
        }
        std::lock_guard<std::mutex> lock(g_motionMutex);
        dx = g_motionX;
        dy = g_motionY;
        g_motionX = g_motionY = 0.0f;
        float tx = 0.0f, ty = 0.0f; // the touch controls' camera drags, as mouse counts (input_router.h)
        input::takeLook(tx, ty);
        dx += tx;
        dy += ty;
    }

    namespace
    {
        // a few names per thread: "W/A/S/D" asks four times in one expression
        char *nameBuffer()
        {
            static thread_local char buffers[8][16];
            static thread_local unsigned next = 0;
            return buffers[next++ % 8u];
        }
    }

    // dup-ok: the real one; the checks without a window have stand-ins
    const char *keyName(int key, bool asciiOnly)
    {
        const uint32_t typed = key > 0 && key < KEY_COUNT ? g_layoutChar[key].load(std::memory_order_relaxed) : 0u;
        return keyLabelOf(key, nameBuffer(), typed, asciiOnly);
    }

    const char *keyId(int key) { return keyNameOf(key, nameBuffer()); }

    int keyTyping(char32_t ch)
    {
        return keyTypingOf(ch, [](int k) { return g_layoutChar[k].load(std::memory_order_relaxed); });
    }

    bool audioAvailable() { return (SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) != 0; }

    bool audioOpen(uint32_t rate, uint32_t bufferFrames, AudioFill fill)
    {
        if (g_audio || !audioAvailable())
            return false;
        char frames[16];
        std::snprintf(frames, sizeof(frames), "%u", bufferFrames);
        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, frames);
        SDL_AudioSpec spec{SDL_AUDIO_S16, 2, static_cast<int>(rate)};
        g_audioFill = fill;
        g_audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, audioCallback, nullptr);
        if (!g_audio)
        {
            std::fprintf(stderr, "[platform] audio device: %s\n", SDL_GetError());
            return false;
        }
        SDL_ResumeAudioStreamDevice(g_audio);
        return true;
    }

    void audioClose()
    {
        if (g_audio)
            SDL_DestroyAudioStream(g_audio);
        g_audio = nullptr;
    }

    bool writePng(const char *path, const uint8_t *rgb, int width, int height)
    {
        // Each row with the PNG filter (none / sub / up / paeth) whose bytes sum smallest as signed values - the
        // usual heuristic - then zlib. A 1080p screenshot was 6.2 MB with stored blocks.
        const size_t stride = static_cast<size_t>(width) * 3u;
        std::vector<uint8_t> raw(static_cast<size_t>(height) * (stride + 1u));
        std::vector<uint8_t> trial(stride);
        for (int y = 0; y < height; ++y)
        {
            const uint8_t *row = rgb + static_cast<size_t>(y) * stride;
            const uint8_t *above = y ? row - stride : nullptr;
            uint8_t *out = raw.data() + static_cast<size_t>(y) * (stride + 1u);
            uint64_t best = ~0ull;
            for (uint8_t filter = 0; filter < 5; ++filter)
            {
                if (filter == 3)
                    continue; // average: rarely better here
                uint64_t cost = 0;
                for (size_t i = 0; i < stride; ++i)
                {
                    const int a = i >= 3 ? row[i - 3] : 0, b = above ? above[i] : 0, c = (i >= 3 && above) ? above[i - 3] : 0;
                    int predicted = 0;
                    if (filter == 1)
                        predicted = a;
                    else if (filter == 2)
                        predicted = b;
                    else if (filter == 4)
                    {
                        const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                        predicted = (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
                    }
                    trial[i] = static_cast<uint8_t>(row[i] - predicted);
                    cost += static_cast<uint64_t>(std::abs(static_cast<int8_t>(trial[i])));
                }
                if (cost < best)
                {
                    best = cost;
                    out[0] = filter;
                    std::memcpy(out + 1, trial.data(), stride);
                }
            }
        }
        uLongf zSize = compressBound(static_cast<uLong>(raw.size()));
        std::vector<uint8_t> z(zSize);
        if (compress2(z.data(), &zSize, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK)
            return false;
        z.resize(zSize);

        std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
        std::vector<uint8_t> ihdr;
        putBe32(ihdr, static_cast<uint32_t>(width));
        putBe32(ihdr, static_cast<uint32_t>(height));
        ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0}); // 8-bit RGB
        sa_util::pngChunk(png, "IHDR", ihdr);
        sa_util::pngChunk(png, "IDAT", z);
        sa_util::pngChunk(png, "IEND", {});
        FILE *f = std::fopen(path, "wb");
        if (!f)
            return false;
        const bool ok = std::fwrite(png.data(), 1, png.size(), f) == png.size();
        return std::fclose(f) == 0 && ok;
    }

    // zlib deflate, raw (a .zip entry's), default level
    bool deflateRaw(const uint8_t *data, size_t size, std::vector<uint8_t> &out)
    {
        z_stream z{};
        if (deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
            return false;
        out.resize(deflateBound(&z, static_cast<uLong>(size)));
        z.next_in = const_cast<Bytef *>(data);
        z.avail_in = static_cast<uInt>(size);
        z.next_out = out.data();
        z.avail_out = static_cast<uInt>(out.size());
        const int rc = ::deflate(&z, Z_FINISH);
        out.resize(z.total_out);
        deflateEnd(&z);
        return rc == Z_STREAM_END;
    }

    // zlib inflate: `raw` deflate or a zlib stream into `out` (util/zlib_util.h).
    bool inflate(const uint8_t *data, size_t size, bool raw, size_t limit, std::vector<uint8_t> &out)
    {
        return sa_util::zlibInflate(data, size, raw, limit, out);
    }
}
