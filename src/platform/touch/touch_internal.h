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
        int panelShown = 0;            // the named layout the panel shows
        uint64_t panelFinger = 0;
        int panelItem = -1;            // the item a finger went down on
        bool panelFingerDown = false;
        bool renaming = false;         // the name field is open (the on-screen keyboard)
        char renameText[96] = {};
        bool renameFocus = false;      // the field takes the keyboard focus this frame
        bool deleteArmed = false;      // Delete was tapped once: the next tap frees the slot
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
    };
    State &state();
    void applyPendingImport();
    void renameCommit(); // the name field's text becomes the shown slot's name (touch.cpp)
    void layoutPanel(); // the editor's panel for this frame (touch.cpp)
    void prepareFont(); // the controls' font, between frames (touch_overlay.cpp)
    bool panelFinger(const Finger &f); // a finger on the editor's panel (true: the panel's)
}
