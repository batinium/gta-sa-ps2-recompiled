// Host platform layer: window, events, keyboard / mouse / gamepad, audio output, frame pacing and the Dear ImGui
// frame. The runtime and the renderer talk to the host only through this header (docs/NATIVE_RENDERER.md);
// platform_sdl3.cpp implements it with SDL3. No SDL, windows.h or graphics-API types appear here.
//
// Threads: init / shutdown / pumpEvents / the frame calls and keyPressed belong to the main thread. The input
// queries (keyDown, mouseDown, gamepad*) read a snapshot taken by pumpEvents and may be called from any thread
// (the game thread reads the pad).
#pragma once

#include "key_codes.h" // relative: the launcher has a platform/ folder of its own

#include <cstdint>
#include <string>
#include <vector>

namespace platform
{
    using Key = KeyCode; // platform/key_codes.h

    enum MouseButton : int
    {
        MOUSE_LEFT,
        MOUSE_RIGHT,
        MOUSE_MIDDLE,
        MOUSE_BUTTON_COUNT,
    };

    // Positions, not labels: SOUTH = Cross / A, EAST = Circle / B, WEST = Square / X, NORTH = Triangle / Y.
    enum GamepadButton : int
    {
        GAMEPAD_SOUTH,
        GAMEPAD_EAST,
        GAMEPAD_WEST,
        GAMEPAD_NORTH,
        GAMEPAD_BACK,
        GAMEPAD_START,
        GAMEPAD_LEFT_STICK,
        GAMEPAD_RIGHT_STICK,
        GAMEPAD_LEFT_SHOULDER,
        GAMEPAD_RIGHT_SHOULDER,
        GAMEPAD_DPAD_UP,
        GAMEPAD_DPAD_DOWN,
        GAMEPAD_DPAD_LEFT,
        GAMEPAD_DPAD_RIGHT,
        GAMEPAD_BUTTON_COUNT,
    };

    // Sticks -1..1 (down / right positive), triggers 0..1.
    enum GamepadAxis : int
    {
        AXIS_LEFT_X,
        AXIS_LEFT_Y,
        AXIS_RIGHT_X,
        AXIS_RIGHT_Y,
        AXIS_LEFT_TRIGGER,
        AXIS_RIGHT_TRIGGER,
        AXIS_COUNT,
    };

    struct WindowDesc
    {
        const char *title = "";
        int width = 640;
        int height = 448;
        bool hidden = false; // not on the desktop or taskbar (scripted test runs)
        bool vulkan = false; // for a Vulkan renderer (the surface comes from vulkanCreateSurface)
    };

    // Where the window was on the desktop, to open it there again (main.cpp keeps it in sa.ini as window.*).
    // x / y / width / height: the restored (not maximized) client area, in screen coordinates relative to the
    // top-left of the monitor it is on. The monitor is found again by name, and by its desktop origin between two of
    // the same model; when it is gone the window opens at the default place.
    struct WindowPlacement
    {
        std::string display;            // monitor name
        int displayX = 0, displayY = 0; // that monitor's desktop origin
        int x = 0, y = 0, width = 0, height = 0;
        bool maximized = false;
    };
    using PlacementChanged = void (*)(const WindowPlacement &placement);

    // Before init: open the window at `placement` instead of centred on the primary monitor at the default size.
    void setStartPlacement(const WindowPlacement &placement);
    // Called on the main thread once the window has settled after a move / resize / maximize, and at shutdown. Not
    // used for hidden windows (they are neither placed nor remembered).
    void onPlacementChanged(PlacementChanged callback);

    // Main thread. Full screen: borderless at the desktop's resolution on the monitor the window is on (no display mode
    // change, so Alt+Tab and other monitors stay as they are); off: the window as it was before. Before init: how the
    // window opens. A hidden window only remembers it. In full screen the mouse cursor hides after 2 s without moving.
    void setFullscreen(bool on);
    bool fullscreen();

    // The operating system's first preferred language as a code ("en", "pt-BR", "de"); "en" when it cannot tell. The menus'
    // language when neither the launcher nor the player chose one (ui/gametext.h).
    std::string systemLanguage();

    // Main thread. Creates the window (no graphics API attached: the renderer makes its swapchain on
    // nativeWindow()) and the Dear ImGui context with its input backend; the ImGui renderer belongs to the RHI.
    bool init(const WindowDesc &desc);
    void shutdown();
    bool ready();
    void *nativeWindow(); // HWND on Windows, null elsewhere

    bool windowHidden(); // made with WindowDesc::hidden (or hidden by setWindowShown)
    bool windowMinimized(); // [sa] main thread; false for a hidden window
    // [shared] One window with the launcher that started the game (platform/launcher_link.h). Main thread. While waitsForPicture(), the
    // host loop says each frame whether its picture is a real one; windowHeld(): the window stays unopened (windowHidden() too) until it
    // is, and nothing is drawn into it. pictureShown(): after each present. handBack(): the player ended the game, the launcher
    // takes the place of our window before the rest is closed.
    bool waitsForPicture();
    bool windowHeld();
    void offerPicture(bool real);
    void pictureShown();
    void handBack();
    // [stories] the window is a child of the one-process host's frame (stories.exe, platform/stories_child.h)
    bool hosted();
    // [dualworld] Main thread: the window hidden, or shown and raised to the front with the keyboard focus - at x, y
    // (desktop coordinates of the client area) and w x h when w > 0, full screen or not (game/dualworld.h).
    void setWindowShown(bool shown, int x, int y, int w, int h, bool fullscreen);
    void windowRect(int &x, int &y, int &w, int &h); // the client area in desktop coordinates
    // [dualworld] Any thread: another process may take the foreground (Windows: AllowSetForegroundWindow); elsewhere
    // nothing.
    void allowOtherForeground();

    // For the Metal renderer (macOS): the window's CAMetalLayer, made on the first call. Null elsewhere. Main thread.
    void *metalLayer();

    // For the Vulkan renderer (rhi::VulkanWindow), on a window made with WindowDesc::vulkan. Main thread.
    const char *const *vulkanInstanceExtensions(uint32_t *count); // the instance extensions the surface needs
    bool vulkanCreateSurface(void *instance, uint64_t *surface);  // VkInstance -> VkSurfaceKHR
    // [android] Counts the returns to the foreground (SDL_EVENT_DID_ENTER_FOREGROUND, seen by pumpEvents). On Android the
    // window's native surface is destroyed while the activity is in the background, so a Vulkan renderer must make its
    // surface again (rhi::Device::recreateSurface) when this changes. Stays 0 on the desktop. Main thread.
    uint32_t surfaceGeneration();
    // [android] True between SDL_EVENT_WILL_ENTER_BACKGROUND and SDL_EVENT_DID_ENTER_FOREGROUND: nothing can be shown.
    bool inBackground();
    // [shared] The app is in the background or its window is minimised, so the game may stand still. Any thread, on every system; a
    // window that is only behind another one, or has no focus, is not away. injectAway: the same through SDL's app events (tests).
    bool windowAway();
    void injectAway(bool away);
    // [android] Asks the system to run the display at `fps` for this window (ANativeWindow_setFrameRate, Android 11+: the
    // frame generation's output rate, rhi::VulkanWindow::setFrameRate). It may keep another rate. A no-op elsewhere.
    void setWindowFrameRate(float fps);
    // Fast forward: the sound rendered `speed` (1..8) times faster and squeezed into real time (pitched up). Any thread.
    void setAudioSpeed(int speed);
    // [android] Frame generation's switch, multiplier (2..4) and flow (%) while playing: from SA_LSFG / SA_LSFG_MULT /
    // SA_LSFG_FLOW at the start, then the side panel's (setFrameGen). Any thread. Returns the switch.
    bool frameGen(int *multiplier = nullptr, int *flow = nullptr);
    void setFrameGen(bool on, int multiplier, int flow);
    // [android] The player's Lossless.dll: SA_LSFG_DLL at the start, or the copy the side panel names when frame
    // generation is switched on (a DLL added in the launcher after the game started). "" = none. Any thread.
    std::string frameGenDll();
    void setFrameGenDll(const std::string &path);

    // Main thread, once per host frame, in this order:
    //   pumpEvents()      events + input snapshot
    //   beginFrame()      new Dear ImGui frame (overlays / debug UI may draw from here on; the renderer's ImGui
    //                     backend starts its frame just before)
    //   endUiFrame()      Dear ImGui output finished (ImGui::GetDrawData), for the renderer to draw
    //   ...the renderer draws and presents...
    //   waitNextFrame()   sleeps until the next host frame (1/60 s unless setFrameRate says otherwise)
    // frameStart false: an input refresh between frames (frame lead): the snapshot is new, keyPressed edges are kept for
    // the next frame-start pump, which reports every press since the last one
    void pumpEvents(bool frameStart = true);
    // When the input snapshot the queries read was taken (std::chrono::steady_clock, ns): the start of a frame's input
    // delay (any thread).
    int64_t inputSnapshotNs();
    bool quitRequested(); // window closed
    void requestQuit(const char *why); // [exit] the same as the window's close button (the loop ends, the normal shutdown runs)
    // [launcherfix] Shutdown guard: the first call (the window's close request, the control port's quit, the runtime
    // being told to stop) starts a thread that ends the process outright (logging why) if it is still here
    // SA_QUIT_WATCHDOG_MS (default 3000) later - a join on a stuck GPU / audio / guest thread, a driver's exit, anything
    // that made a closed window leave a game running. 0 turns it off. Desktop only (Android's process is the OS's).
    void quitWatchdog(const char *why);
    // [sa] called (once, on the guard's thread) before the guard ends the process: the run log's "ended normally" marker.
    void setQuitHook(void (*hook)());
    // [sa] called by endWithoutHandover after the output is flushed (Windows: the run log's pipes run empty, sa_diag.cpp)
    void setExitHook(void (*hook)());
    // The process ends now, without the loader's DLL detach (ExitProcess can hang in a driver's): output flushed first.
    [[noreturn]] void endWithoutHandover(int code);
    // endWithoutHandover() for a game's own ways out. 0, the normal end, does afterShutdown() first, so no game can forget it.
    [[noreturn]] void exitNow(int code);
    void beginFrame();
    void endUiFrame();
    void waitNextFrame();
    // Frame lead (main thread): waitNextFrame wakes `leadNs` before the next host frame and calls `atLead` (an input
    // refresh and the start of the game's next frame, so it is ready by then: upstream performance notes); 0 = none.
    // frameLeadRan(): whether the last waitNextFrame did (then the frame start need not start the game's frame).
    using FrameLead = void (*)();
    void setFrameLead(uint64_t leadNs, FrameLead atLead);
    bool frameLeadRan();
    bool frameSlept(); // the last waitNextFrame waited for its time (false: the host frame took the whole period or more)
    // Host frames per second for waitNextFrame (any thread; 60 by default). keepGrid: after a late host frame the next ones stay at
    // the times they would have had (a frame limit of half this rate: its pictures stay evenly spaced); else they start from now.
    void setFrameRate(double hz, bool keepGrid = false);
    void displaySize(int &width, int &height); // [sa] the window's monitor in pixels (0, 0 when unknown)
    double displayRefreshHz();    // the window's monitor's refresh rate (60 when unknown)
    // A phone or tablet (Android, iOS): the game's first start picks a performance profile for it (game/sa_profile.h)
    bool handheld();
    uint64_t systemRamMb(); // the device's memory in MB (0 when unknown)
    int batteryPercent();   // [shared] 0..100, -1 when there is none or it is not known; the system is asked every ten seconds at most (main thread)
    void delayPrecise(uint64_t ns); // sleep with sub-millisecond precision (any thread)
    // The process's CPU priority (any thread): 1 above normal, 0 normal, -1 below normal. Windows only; elsewhere nothing.
    void setProcessPriority(int level);

    void windowSize(int &width, int &height); // drawable pixels
    bool windowFocused(); // the window has the keyboard focus (main thread; false for a hidden window)

    // The screen as the overlay UI sizes itself on it (main thread; updated by pumpEvents). UI coordinates are Dear
    // ImGui's (points on macOS / iOS, pixels on Android and most desktops).
    struct UiScreen
    {
        float dpi = 160.0f;      // UI coordinates per inch (from the OS's content scale: 160 per unit of scale)
        bool touchDevice = false; // a phone or tablet
        float insetL = 0.0f, insetT = 0.0f, insetR = 0.0f, insetB = 0.0f; // the safe area (cutouts, rounded corners)
    };
    // Tests: SA_UI_DPI=<UI coordinates per inch> stands for the screen's density, SA_UI_TOUCH=1 for a phone or tablet,
    // SA_UI_INSETS=l,t,r,b for a notch (UI coordinates).
    UiScreen uiScreen();

    // Input (any thread; snapshot from the last pumpEvents).
    bool keyDown(int key);
    bool keyPressed(int key); // main thread: went down at the last pumpEvents
    bool mouseDown(MouseButton button);
    // The cursor in drawable pixels from the window's top-left (windowSize's units); false while it is not over the
    // window, the mouse is captured or the window is hidden.
    bool mousePosition(float &x, float &y);
    // A synthetic touch on the window as SDL_EVENT_FINGER_* (tests: the control channel's `touch` command), read by the
    // next pumpEvents like a real touchscreen's. phase 0 down, 1 move, 2 up, 3 cancel; fx / fy 0..1 of the window. Any
    // thread.
    void injectTouch(int phase, uint64_t finger, float fx, float fy);
    // [sa] A synthetic SDL_EVENT_MOUSE_WHEEL (tests: the control channel's `wheel x y [flipped] [shift]`), decoded by the
    // next pumpEvents like a real one (platform/wheel_decode.h) with Shift = shiftHeld. Its notches play as pulses of their
    // own: injectedWheelDown(KEY_WHEEL_UP / KEY_WHEEL_DOWN) (ps2control::keyDown counts them like injected keys).
    void injectWheel(float x, float y, bool flipped, bool shiftHeld);
    bool injectedWheelDown(int key);
    // Tests (the control channel's `touch viewport`, SA_TEST_VIEWPORT_SCRIPT): the window (hidden or not) resized to
    // width x height at the next pumpEvents, like a phone turned or a foldable opened. Any thread.
    void requestWindowSize(int width, int height);
    // The on-screen touch controls (src/platform/touch, every platform) are a gamepad too (platform/input_router.h):
    // merged with a real one (a button held on either, the stick tilted further), connected while they are shown; their
    // camera drags come as mouse motion (takeMouseMotion).
    bool gamepadConnected();
    bool gamepadButton(GamepadButton button);
    // [sa] PADMAP: player 1's real pad alone (no touch controls merged in): what the button remap reads. Triggers are axes AXIS_LEFT/RIGHT_TRIGGER.
    bool realGamepadButton(GamepadButton button);
    float realGamepadAxis(int axis);
    float gamepadAxis(GamepadAxis axis);
    const char *gamepadName(); // "" without a gamepad (main thread)
    // [sa] The second controller (any thread): a pad besides the one above, as it is (no on-screen controls, no panel
    // blocking); player 2 of the game's two-player mode.
    // Which pad plays which player (any thread; 0 default: the first pad is player 1, the next player 2; 1: the first pad
    // is player 2 and player 1 has the keyboard / mouse only (Android: only with a single pad); 2: the pads
    // swapped). Read at the next pumpEvents.
    void setGamepadRoles(int mode);
    // Android's seats (padassign::phoneOptions): `game` while a two-player game runs or player 1 stands in a two-player
    // marker, `menu` while one of our menus is open (either seated pad then works it). Nothing on other platforms.
    void setGamepadSeatHold(bool game, bool menu);
    bool gamepad2Connected();
    bool gamepad2Button(GamepadButton button);
    float gamepad2Axis(GamepadAxis axis);
    // [sa] Pads plugged in or pulled out since the last call (main thread; pads found at start-up come as plugged in): the
    // game's "controller connected" prompt.
    struct GamepadChange
    {
        bool added = false;
        std::string name;
    };
    std::vector<GamepadChange> takeGamepadChanges();
    int gamepadCount();                  // pads present, at most two (any thread; a test pad counts)
    std::string gamepadNameAt(int index); // main thread: the first (0) / second (1) pad's name, "" none
    // When the keyboard / mouse and the first pad were last used (std::chrono::steady_clock ns; 0 never). Any thread.
    int64_t lastKeyboardMouseNs();
    int64_t lastGamepadUseNs();
    int64_t lastTouchPadNs(); // the same for a button or the stick of the on-screen controls (Android; else 0)
    // A stand-in pad for test runs without a real one (hidden runs see no pads): it takes the next free place (first or
    // second pad) and is read like a real one. buttons: GamepadButton bits; axes: AXIS_COUNT values -1..1 (null: centred).
    void setTestGamepad(bool on, const std::string &name, uint32_t buttons, const float *axes);
    bool testGamepadOn();
    // [sa] PADASSIGN: which connected controller plays player 1 / player 2, and which are ignored (platform/pad_assign.h,
    // docs/CONTROLS.md "Which controller is which player"). Every controller SDL reports is listed (the test pad too);
    // the choices are kept by a stable id (vendor:product and name), as padassign::Rules text. Any thread; applied at
    // the next pumpEvents.
    struct GamepadDevice
    {
        std::string id, name;
        uint16_t vendor = 0, product = 0;
        int player = 0;  // 1 / 2: plays that player now, 0: not read
        int rule = 0;    // padassign::Role: 0 auto, 1 player 1, 2 player 2, 3 ignored
        bool usable = true;
    };
    std::vector<GamepadDevice> gamepadDevices(); // as of the last pumpEvents, in connection order
    bool setGamepadChoices(const std::string &rulesText); // false (and nothing changes) when the text is not valid
    std::string gamepadChoices();                          // the current text ("1" when nothing is chosen)
    // What kind of gamepad it is, from its maker's layout (any thread; None without one): the button prompts' glyphs.
    enum class GamepadFamily : int
    {
        None,
        Xbox,
        PlayStation,
        Nintendo,
        Other,
    };
    GamepadFamily gamepadFamily();
    // Vibration, motors 0..1 (low = the large, slow motor; high = the small, fast one). Any thread; applied at the next
    // pumpEvents and held until changed (0, 0 stops).
    void gamepadRumble(float low, float high);

    // Mouse capture (main thread): the cursor hidden and held in the window, motion reported as relative counts. Off
    // while the window is in the background.
    void setMouseCaptured(bool on);
    bool mouseCaptured();
    // [shared] KBMPHONE: a keyboard and mouse on a phone or tablet (controls.kbm_phone; docs/ANDROID.md "Keyboard and mouse").
    // 0 Auto: a key or the mouse used makes them the way of playing (the on-screen controls hide themselves, the mouse
    // pointer is held for the camera) until a finger touches the screen. 1 On: while one is connected. 2 Off: the on-screen controls
    // stay and the pointer is never held. Any thread. keyboardMouseActive: as it is now (Off: false); always
    // false on a computer without a touch screen, where none of this applies.
    void setKeyboardMouseMode(int mode);
    bool keyboardMouseActive();
    // Raw mouse input while captured: counts straight from the mouse, no pointer speed or acceleration of the system
    // (SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE 0). Off: the system's pointer speed and acceleration curve apply. Any thread.
    void setRawMouseInput(bool on);
    // Mouse motion since the last call, in mouse counts (any thread; one consumer).
    void takeMouseMotion(float &dx, float &dy);
    // [sa] GYRO: gyro aiming (gyro_aim.h). setGyroWanted: the sensors run only while this is on (player 1's pad when it has a gyroscope,
    // else on a phone its own; switched at the next pumpEvents). takeGyro: the camera turn in radians since the last call (yaw left
    // positive, pitch up positive; drift dead zone applied, summed from the samples' timestamps so the poll rate does not matter).
    // Any thread; one consumer.
    void setGyroWanted(bool on);
    void takeGyro(float &yawRad, float &pitchRad);
    // [sa] Real mouse use (|dx| + |dy| counts, a button press adds 8) since the last call, whether or not the mouse is captured
    // and whether or not anything took the motion (fingers' mouse events are not counted). One consumer: the button prompts.
    float takeRealMouseActivity();
    void noteRealMouseActivity(float counts); // tests: as if the mouse had moved that much

    // A key's name for menus ("A", "F2", "Left Shift", "Mouse 4", "Wheel up"); "?" for codes without one. [shared] KEYLAYOUT:
    // letters, digits and punctuation read as the player's keyboard layout types them (French AZERTY's key at US "Q" is "A");
    // updated when the layout changes. asciiOnly: for the game's own font (a key typing another character keeps its fixed name).
    // Any thread; the text stays valid until the same thread has asked for 8 more names.
    const char *keyName(int key, bool asciiOnly = false);
    // The fixed name (a US keyboard's): for what is saved or handed to mods (key files, Lua key names, mod settings), so a name
    // means the same key on every keyboard. Same lifetime as keyName's.
    const char *keyId(int key);
    // The key that types `ch` (lower case, without Shift) in the current layout; 0 when none does. For keys chosen by their
    // letter's meaning (Y for yes, N for no).
    int keyTyping(char32_t ch);

    // Audio output: interleaved 16-bit stereo at `rate`, pulled by `fill` on the audio thread.
    using AudioFill = void (*)(int16_t *stereo, uint32_t frames);
    bool audioAvailable(); // a playback device exists
    bool audioOpen(uint32_t rate, uint32_t bufferFrames, AudioFill fill);
    void audioClose();

    // PNG (8-bit RGB, rows top-down) - screenshots.
    bool writePng(const char *path, const uint8_t *rgb, int width, int height);

    // [sa] Files dropped on the window (SDL drop events), oldest first; takes them. injectDroppedPath() queues one as if it had
    // been dropped (the control channel's `mods drop`).
    std::vector<std::string> takeDroppedPaths();
    void injectDroppedPath(const std::string &path);
    // [sa] "Restart now" in the Mod Bay: starts the game again with the same arguments once this process has exited and asks
    // the loop to quit. false where it cannot (phones and tablets: close and reopen the app; Windows: UNTESTED / not done).
    // rememberArgs() is called once from main. SA_RELAUNCH=0: never.
    void rememberArgs(int argc, char *argv[]);
    bool relaunchSelf();
    // [exit] "Exit to launcher" of the overlay menus (docs/CONTROLS.md "Leaving the game"). exitKind(): what leaving the game
    // does on this platform - Launcher: the launcher comes back (Android: LauncherActivity; a desktop game that the launcher
    // started, SA_LAUNCHER_EXE), Quit: the game just ends (iOS, whose launcher shares the process and cannot be re-entered;
    // a desktop game started by hand). exitGame() asks the main loop to end as the window's close button does (saves and
    // settings flushed by the normal shutdown) and remembers that the launcher is wanted; exitGameRequested() tells; and
    // afterShutdown() runs once, last, before the process ends (a desktop launcher that quit when the game started comes back).
    enum class ExitKind { Quit, Launcher };
    ExitKind exitKind();
    void exitGame(const char *why);
    bool exitGameRequested();
    void afterShutdown();
    // relaunchSelf() of a game whose launcher waits for it: false without one, else afterShutdown() starts `argv` in this same
    // process, so the launcher keeps waiting and does not come back beside the new game. SA_RESTART_IN_PLACE=0: never (relaunchSelf's
    // waiting shell, as without a launcher)
    bool restartInPlace(std::vector<std::string> argv);
    bool restarting();    // restartInPlace() took it: this process starts the game again
    bool launcherAlive(); // the launcher that started the game still runs
    // [sa] Android only (UNTESTED): asks the activity to open the system folder chooser for the mods inbox (Storage Access
    // Framework, android/.../ModsFolder.java copies new items into the game's inbox). false on every other platform.
    bool requestExternalModsFolder();
    // The system's file chooser (SDL's: the Storage Access Framework on Android, a native dialog on a computer). `done` gets
    // the file's path or document address ("" when cancelled), from any thread, later. `extension`: a filter ("dll"), "" for
    // any file. false when this platform has no chooser (nothing is shown, `done` is not called).
    bool pickFile(const char *title, const char *extension, void (*done)(const std::string &path));
    // The whole content of a path or document address (content:// on Android) as bytes; false when it can't be read.
    bool readPicked(const std::string &path, std::string &bytes);

    // [mods] zlib's inflate: `raw` deflate (a .zip entry) or a zlib stream (a .vcm entry) into `out`; false when the
    // data is damaged, truncated or unpacks to more than `limit` bytes
    bool inflate(const uint8_t *data, size_t size, bool raw, size_t limit, std::vector<uint8_t> &out);
    // [sa] zlib's raw deflate of `size` bytes into `out` (a .zip entry: src/debug/bundle.h); false when it fails
    bool deflateRaw(const uint8_t *data, size_t size, std::vector<uint8_t> &out);
}
