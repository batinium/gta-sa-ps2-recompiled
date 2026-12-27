// The on-screen touch controls (docs/CONTROLS.md "Touch controls"): one implementation for Android, iOS and desktop
// touchscreens. The layout is data (layouts/default.json, touch_layout.h), the touches a state machine
// (touch_controller.h), the result a virtual PS2 pad and camera drags through the input router (platform/input_router.h),
// drawn with Dear ImGui over the game (touch_overlay.cpp). The platform layer feeds it SDL's finger events
// (SDL_EVENT_FINGER_*) and the screen; the game feeds it its controls context. Nothing here is per-platform.
//
// Threads: everything on the main thread, except labelFor / pressCount (any thread: the button prompts' text rewrite).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace touch
{
    // What the platform knows about the screen, every frame (cheap when nothing changed).
    struct Host
    {
        float w = 0.0f, h = 0.0f; // UI coordinates (Dear ImGui's display size)
        float unit = 1.0f;        // UI coordinates per layout unit (about 1/135 inch)
        float insetL = 0.0f, insetT = 0.0f, insetR = 0.0f, insetB = 0.0f; // the safe area (cutouts, rounded corners)
        bool touchPrimary = false; // a phone or tablet: the controls' top row is always there
        float cornerRadius = 0.0f; // [sa] the display's rounded corners' radius, UI coordinates (0: unknown: the layout's usual one)
        bool realGamepad = false;  // a real controller is connected (Auto hides the controls)
        bool keyboardMouse = false; // [shared] KBMPHONE: a keyboard / mouse is being played with (Auto hides the controls)
        bool lookWanted = false;   // the platform's own wish for camera drags (the graphics test's look test)
        bool pictureTop = false;   // the game's picture is drawn at the top of the screen, not in the middle (Android upright)
        // A foldable's hinge: the angle it is open at (degrees; < 0: no hinge) and the fold's direction on the screen as
        // it is turned now (vertical: from top to bottom). Open past 30 degrees, the controls keep off the fold.
        float foldAngle = -1.0f;
        bool foldVertical = true;
    };
    void configure(const Host &host);

    enum class Phase
    {
        Down,
        Move,
        Up,
        Cancel,
    };
    struct Finger
    {
        Phase phase = Phase::Down;
        uint64_t id = 0;
        float x = 0.0f, y = 0.0f; // UI coordinates
        bool synthetic = false;   // injected by the control channel (tests), not a real touchscreen
    };
    // True: the overlay holds this finger (the platform must not also make it a mouse click).
    bool handleFinger(const Finger &f);
    // Every finger let go (the app went to the background, the window lost the focus): nothing stays held.
    void cancelAll();
    // [sa] Buttons that a game script draws on the HUD (hud.button): asked before the controls; true: the finger is the script's. Not while
    // a menu of ours is open.
    void setCardFinger(bool (*fn)(const Finger &)); // [sa] the same for our own question card (ui/ask_card.h), asked first
    // [sa] ui.menu of a script is open: like our own menus it takes fingers directly, so only the top row stays (main thread)
    void setScriptMenu(bool shown);
    void setScriptFinger(bool (*fn)(const Finger &));

    // The game's controls context (game/sa_controls.h Context) and the menus over it, once per host frame.
    enum class GameContext
    {
        OnFoot,
        Car,
        Bike,
        Boat,
        Aircraft,
        Menu, // the game's pause menu / front end
        SmallGame, // [bully] a small game or a shop that reads the buttons itself; a layout without "game": as on foot
        Bicycle, // pedal-driven bike; layouts without this context fall back to bike
    };
    struct GameState
    {
        GameContext context = GameContext::OnFoot;
        const char *layoutContext = nullptr; // [shared] a screen of the game's own that is played (a small game): the id of its context in
                                             // the layout, in place of on foot / a vehicle; text that stays. nullptr, or not in the layout: `context`
        const char *layoutFallback = nullptr; // [sa] older layouts may have the base context without its active variant
        bool game = false;         // a game runs (false in the graphics test)
        const char *weaponIcon = nullptr; // [sa] TOUCHICONS: on foot, the picture of what is in hand (icons/<name>.svg; text that stays), nullptr:
                                          // the layout's own, for the control with "weapon"
        bool holdStays = true;     // [bully] false: a control that stays held after a tap ("latch") is a plain button now
        bool weaponInHand = true;  // [bully] false: on foot with nothing to fire or throw, the control with "weapon" goes away
        bool vehicleNear = false;  // [sa] TOUCHICONS: on foot by a vehicle: the get-in button lights up
        bool settingsMenu = false; // our settings menu is open: only the top row
        bool trainer = false;      // the trainer, Mod Bay or CLEO list is open: only the top row ("panel"; else "menu")
        bool trainerMenu = true;   // ui.trainer_menu: false takes the trainer button out of the top row
        bool multiplayer = false;  // [sa] the player is in a game with others: the top row has the button to its page
        bool inputBlocked = false; // the game takes no input now (any menu or page of ours): only the top row, as for `trainer`
        bool fast = false;         // [stories] fast forward is on: its button is lit
        bool scene = false;        // [stories] the game takes no buttons just now: what the extras hold (below) is let go
        // [stories] Where the game's HUD shows the weapon in hand, in the picture (0..1 from its left and its top); right <= left: not known.
        // Extra::WeaponSwipe works there.
        float weaponL = 0.0f, weaponT = 0.0f, weaponR = 0.0f, weaponB = 0.0f;
        float pictureAspect = 0.0f;     // the game's picture, width / height (0: 4:3); letterboxed in the screen
        float lookRadPerCount = 0.0025f; // what one camera-drag count turns the camera by (the game's mouse look)
    };
    void setGameState(const GameState &s);

    // Once per host frame after the events: the pad and the drags to the input router, top-row requests, haptics.
    void frame();
    // Inside the Dear ImGui frame (platform::endUiFrame): the controls and, while editing, the editor's bar, tools and sheet.
    void draw();
    // [sa] The game layer's extra drawing for the editor (its leave hint with the device's button prompts), called last in
    // draw() while editing so the bar does not cover it. Main thread.
    void setEditorOverlay(void (*fn)());
    // A clear place near the editor's bar for a w x h text (its top left corner). False: none now (a finger moves a control).
    bool editorHintSpot(float w, float h, float &x, float &y);
    // [sa] The menu language for the editor's words (ui/gametext.h trs; the platform library does not link it). Unset: English.
    void setTranslator(std::string (*tr)(const std::string &));

    // Where the player's layout file (touch_controls.json) is kept; before the first frame. Unset: SA_DATA_DIR.
    void setDataDir(const std::string &dir);
    // [sa] The layout file read again after a settings profile was loaded (docs/SETTINGS.md); main thread.
    void reloadFile();
    // Saving off for this run (hidden test runs keep the player's file as it is).
    void keepFile();

    enum class Mode : int
    {
        Auto,
        On,
        Off,
    };
    struct Settings
    {
        Mode mode = Mode::Auto;
        int scale = 100;   // % (70..140)
        int opacity = 65;  // % (30..100)
        int topScale = 100, topOpacity = 100; // % (60..140, 20..100): the row of small buttons at the top, apart from the rest
        bool leftHanded = false;
        bool haptics = true;
        bool look = true;  // drag to look around (a free part of the screen turns the camera)
        int lookSens = 8;  // its speed (1..20): 2.5 degrees per centimetre of finger travel each (8 = 20 degrees / cm)
        int lookSmooth = 0; // smoothing 0..10 (15 ms each; 0 = off)
        bool lookInvert = false; // up / down inverted
        bool lookFling = false;  // a quick flick keeps the camera turning a moment
        bool stickFloat = false; // the stick's base follows the thumb (default: fixed where the layout puts it)
        int style = 0;     // 0 Classic, 1 Minimal, 2 Outline (touch_overlay.cpp)
        int icons = 0;     // [sa] TOUCHICONS: 0 what the button does (icons/), 1 the PS2 button it holds
        std::string iconPack; // [sa] TOUCHICONS: the player's pack in use ("" = built-in), a folder of iconPacksDir()
        uint32_t extras = 0;  // [stories] what is on of what the game's layout offers (touch_layout.h extraBit, offeredExtras())
        uint64_t remap = 0xFEDCBA9876543210ull; // [stories] what each button presses (touch_layout.h remapped)
    };
    // The camera drag's degrees per centimetre for a Look speed.
    inline float lookDegreesPerCm(int lookSens) { return 2.5f * static_cast<float>(lookSens < 1 ? 1 : lookSens > 20 ? 20 : lookSens); }
    Settings settings();
    uint32_t defaultExtras(); // ... which of them are on until the player changes it
    uint32_t offeredExtras(); // [stories] the extras of this game's layout, extraBit each; 0: none, and nothing of them is saved
    // [sa] TOUCHICONS: where icon packs live (<data folder>/icon_packs, "" = no data folder) and the ones there, by name
    std::string iconPacksDir();
    std::vector<std::string> iconPacks();
    void iconPacksChanged(); // a pack was written again: the pictures are read once more
    void setSettings(const Settings &s); // saved at once
    void resetLayout();                  // every change of the editor on this screen class undone, size and opacity to the defaults

    // Named layouts: Default, Left-handed, Compact, Large (presets) and up to 8 saved by the player (slots with a name each:
    // the size, the hand, the opacity and every screen class's changes). Loading one replaces the layout in use. Indices:
    // 0..3 the presets, 4.. the slots (layoutCount() counts free ones too).
    int layoutCount();
    std::string layoutName(int i);
    bool layoutSaved(int i);   // a preset, or a slot that holds a layout
    bool layoutIsCustom(int i);
    bool loadLayout(int i);
    bool saveLayout(int i);    // slots only (a free one takes its default name; a used one keeps its name)
    int saveLayoutNew();       // into the first free slot: its index, or -1 when all are used
    bool deleteLayout(int i);  // a used slot is freed (the layout in use stays as it is)
    bool renameLayout(int i, const std::string &name); // a used slot; "" = the default name; false when not a slot
    int currentLayout();       // the last loaded or saved (-1: changed since)
    // The screen class in use ("phone", "square"...) and its name.
    std::string screenClass();
    // A mode for this run only, not saved (tests): -1 clears it.
    void setModeOverride(int mode);

    // The layout editor: a tap picks a control, a drag moves it or its group, two fingers resize it; a slim bar at an edge, the
    // picked control's tools beside it and a sheet for the rest (touch_editor.h).
    void setEditing(bool on);
    bool editing();
    // [sa] Opens the editor now (the top row's pencil, the settings menu's Edit layout); any state of the game.
    void openEditor();
    bool takeEditDone(); // the toolbar's Done was tapped (the graphics test's editor then leaves)

    // Vibration on a press (optional; the platform sets it when it can vibrate): strength 0..1, duration ms.
    void setHapticHook(std::function<void(float, int)> hook);

    // [sa] The Debug button (docs/DEBUGGING.md): a small corner button on the touch controls, hidden unless switched on. A tap
    // makes input::Request::Debug (game/sa_debugcap.cpp saves a debug capture). Main thread.
    void setDebugButton(bool on);
    bool debugButtonCenter(float &x, float &y); // for tests and the control channel: false when it is not shown

    // The overlay is drawn and takes touches now.
    bool active();
    // [shared] The on-screen controls are what the player uses now: they are on and no pad or keyboard took over (hidden for a moment or not).
    bool controlsInUse();
    // [shared] A player with no pad, keyboard or mouse in use touches the game while the buttons are hidden: once per time they went, what to
    // tell him. Dots: the row's hide button shows them. Setting: that button is edited away as well, only the setting is left.
    enum class HiddenNote : int
    {
        None,
        Dots,
        Setting,
    };
    HiddenNote takeHiddenNote();
    // Presses on the overlay since the start (any thread): the button prompts follow the touch controls when it grows.
    uint64_t pressCount();
    // The word on the on-screen control that sends a pad button in the current context ("SPRINT" for Cross on foot,
    // "GAS" in a car); "" when none does (any thread). bit: 1 << platform::GamepadButton, or 1 << 20 / 21 for L2 / R2.
    std::string labelFor(uint32_t bit);
    // [bully] The picture (icons/<name>.svg) on the control that sends just this button now, for prompts that show the same; "" when it shows
    // the PS2's mark (menus, Button icons > PS2 buttons), or there is none. Main thread. bit: as for labelFor.
    std::string buttonPicture(uint32_t bit);

    // For the control channel and tests: a control's middle in UI coordinates (false when unknown or not laid out).
    bool controlCenter(const std::string &id, float &x, float &y);
    bool topButtonCenter(const std::string &id, float &x, float &y);
    void screenSize(float &w, float &h); // UI coordinates, as last configured
    // The overlay menus' touch metrics (ui/menu_touch.h): UI coordinates per layout unit (about 1/135 inch) and whether
    // the platform is a phone or tablet, as last configured.
    float uiUnit();
    bool touchPrimary();
    // Where the top-centre row ends (UI coordinates; 0 when it is not shown): the menus start below it.
    float topRowBottom();
    // [sa] The same edge whether the row is shown right now or not (it comes back at a touch): the achievement pop-ups stay below it. 0: no row.
    float topRowReserve();
    // [sa] MINIMAP: what the game's HUD keeps clear of (UI coordinates): the screen, the game's picture as the layout places
    // it, the safe area, and a box per control shown in the gameplay context of now (on foot or a vehicle; in a menu the
    // last of them), the top row and the Debug button. False when the overlay is not shown.
    struct KeepOut
    {
        float w = 0.0f, h = 0.0f;
        float picL = 0.0f, picT = 0.0f, picR = 0.0f, picB = 0.0f;
        float safeL = 0.0f, safeT = 0.0f, safeR = 0.0f, safeB = 0.0f; // the insets' edges (safeR / safeB: right / bottom edge)
        struct Rect
        {
            float l, t, r, b;
        };
        std::vector<Rect> boxes;
    };
    bool hudKeepOut(KeepOut &out);
    bool setEditorContext(const std::string &id); // the context shown while editing
    std::string state(); // one line: mode, shown, context, pad, stick, layout size
    std::string layoutError(); // "" when the layout loaded
    // Tests: UI coordinates per inch instead of the platform's (0: the platform's), a fold (0 none, 1 vertical, 2
    // horizontal; angle in degrees) instead of the hinge's.
    void setPpiOverride(float ppi);
    void setFoldOverride(int fold, float angle);
    // Tests: the editor's selection as its panel and fingers change it - "select" <CONTROL>, "whole" on|off, "size" <%>,
    // "snap" on|off, "reset", "undo", "page" contexts|more|layouts|off. False when not editing or unknown.
    bool editorCommand(const std::string &verb, const std::string &arg);

    // [android] The launcher's settings (Controls page, Java SharedPreferences) at game start: applied when they changed
    // since the last import, so a change made in game (Settings > Touch controls) is kept until the launcher's is.
    void importLauncherPrefs(int mode, int size, int opacity, bool haptics, const float *groupOffsets, int groupCount);
    // [android] Off: the native controls step aside (the retired Java overlay is used instead). Any thread.
    void setEnabled(bool on);
    bool enabled();
}
