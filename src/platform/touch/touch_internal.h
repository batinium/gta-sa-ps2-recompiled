// The touch facade's state, shared by touch.cpp (input, settings, file) and touch_overlay.cpp (drawing, the editor).
#pragma once

#include "platform/touch/touch.h"
#include "platform/touch/touch_controller.h"
#include "platform/touch/touch_editor.h"
#include "platform/touch/touch_layout.h"
#include "platform/touch/touch_slots.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace touch::detail
{
    struct State
    {
        Schema schema;
        bool schemaLoaded = false, fileLoaded = false, keepFile = false;
        std::string error, dataDir, launcherPrefs;
        Controller ctl;
        Host host;
        GameState game;
        bool haveGame = false;
        bool trainerButton = true;          // ui.trainer_menu: the top row has the trainer button
        bool multiplayerButton = false;     // [sa] there while the player plays with others, and in the editor
        Settings settings;
        // the editor's changes per hand (0 right, 1 left) and screen class id
        using ClassEdits = touch::ClassEdits;
        ClassEdits edits[2];
        std::string classId;           // the screen class in use
        bool offsetsDirty = false;     // changed here (file, hand, reset, import, class): to the controller
        Slots slots;                   // the saved layouts (touch_slots.h)
        int layoutIndex = 0;           // the named layout loaded (-1: changed since)
        // the editor's panel
        EditorPanel panel;
        PanelModel panelModel;
        PanelPage panelPage = PanelPage::None;
        bool fading = false;           // [stories] the editor's minus and plus set the picked button's opacity
        int panelShown = -1;           // the named layout Save, Rename and Delete are for (-1: none)
        EditHistory history;           // the editor's undo
        std::string (*tr)(const std::string &) = [](const std::string &s) { return s; }; // setTranslator
        bool translated = false;       // it was called: the game's menus are there, their font is used
        uint64_t panelFinger = 0;
        int panelItem = -1;            // the item a finger went down on
        bool panelFingerDown = false;
        float panelDownX = 0.0f, panelDownY = 0.0f, barGrabX = 0.0f, barGrabY = 0.0f;
        bool barHeld = false, barDragged = false; // the finger went down on the bar; it moves the bar
        char renameText[96] = {};
        bool renameFocus = false;      // the field takes the keyboard focus this frame
        PanelAct armed = PanelAct::None; // Delete / Reset all was tapped once: the next tap does it
        std::string panelStatus;
        double panelStatusUntil = 0.0;
        float ppiOverride = 0.0f;
        int foldOverride = -1;         // -1: the platform's
        float foldOverrideAngle = 180.0f;
        double lastFrame = 0.0;
        float lookTotalX = 0.0f, lookTotalY = 0.0f; // camera-drag counts sent since the start (tests)        // seconds (the camera drag's time step)
        int modeOverride = -1;
        int editCtx = -1;
        bool editDone = false;
        bool published = false;
        bool syntheticFingers = false;
        std::function<void(float, int)> haptic;
        // [shared] the note about hidden buttons (takeHiddenNote): touches on the game since they went, and whether it was given
        int hiddenTouches = 0;
        bool playing = false; // the game is played: no menu, no panel (updateContext)
        bool hiddenNoted = false;
        HiddenNote hiddenNote = HiddenNote::None;
    };
    State &state();
    extern int iconVersion; // [sa] TOUCHICONS: goes up when a pack was written again
    void applyPendingImport();
    void panelStatus(const std::string &text, double seconds = 2.5); // a line beside the editor's bar for a moment
    void closeSheet(); // the editor's sheet
    void renameCommit(); // the name field's text becomes the shown slot's name (touch.cpp)
    void layoutPanel(); // the editor's panel for this frame (touch.cpp)
    void panelAction(PanelAct a, int arg); // as a tap on that button of the panel
    void prepareFont(); // the controls' font, between frames (touch_overlay.cpp)
    bool panelFinger(const Finger &f); // a finger on the editor's panel (true: the panel's)
    void commitEdits(const std::string &key = ""); // what the controller changed: kept, saved, an undo step (touch.cpp)
}
