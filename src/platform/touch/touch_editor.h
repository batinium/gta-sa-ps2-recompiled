// The layout editor's panel: its rows of buttons laid out for the screen and hit-tested here, in plain C++ (tests/touch
// checks every screen class); touch_overlay.cpp draws it, touch.cpp does what a tap asks. Made for fingers, by the rules
// of the touch menus (docs/CONTROLS.md "Touch in the menus"): every button at least the touch target (7 mm, 44 points),
// a tap acts when it is let go on the button it went down on, values change with - / + buttons, never by dragging.
#pragma once

#include <string>
#include <vector>

namespace touch
{
    enum class PanelAct
    {
        None,
        Context,     // arg: index into PanelModel::contexts
        Whole,       // drags move the whole group / the one control
        SizeDown,    // the selection's size
        SizeUp,
        ResetThis,   // the selection back home
        AllSizeDown, // the Size setting (every control)
        AllSizeUp,
        OpacityDown,
        OpacityUp,
        Snap,
        LayoutPrev, // the named layout shown (not loaded yet)
        LayoutNext,
        Load,
        Save,       // into the shown slot (a preset shown: into the first free slot)
        Delete,     // the shown slot (the second tap)
        Rename,     // opens the name field
        RenameOk,
        RenameCancel,
        ResetAll,
        Move, // the panel to the middle / top / bottom of the screen
        Done,
    };

    enum class PanelIcon
    {
        None,
        Minus,
        Plus,
        Left,
        Right,
    };

    struct PanelRect
    {
        float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
        bool contains(float x, float y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
        float w() const { return x1 - x0; }
        float h() const { return y1 - y0; }
    };

    struct PanelItem
    {
        PanelRect r;
        PanelAct act = PanelAct::None; // None: a text
        int arg = 0;
        std::string label;
        PanelIcon icon = PanelIcon::None;
        bool on = false;      // a switch / the chosen context
        bool enabled = true;  // shown dimmed and not tappable when false
        bool primary = false; // Done
        bool field = false;   // the name field's place (touch_overlay.cpp draws the text input there)
    };

    // What the panel shows (touch.cpp fills it every frame).
    struct PanelModel
    {
        std::vector<std::string> contexts; // the contexts' short names
        int context = 0;
        std::string screenClass;           // "Phone", "Unfolded / square"...
        std::string selection;             // "" = nothing selected
        bool whole = true;
        int selectionSize = 100;           // %
        int size = 100, opacity = 65;      // %
        bool snap = true;
        std::string layout;                // the named layout shown
        bool layoutSavable = false;        // a slot, or a preset while a slot is free
        bool layoutLoadable = false;       // not an empty slot
        bool layoutCustom = false;         // a used slot: Rename and Delete
        bool deleteArmed = false;          // Delete was tapped once
        bool renaming = false;             // the panel is the name field with OK / Cancel
        int renameLimit = 20;              // characters the field takes
        std::string status;                // a line under the rows ("Saved as Custom 1")
        int place = 0;                     // 0 middle, 1 top, 2 bottom
    };

    class EditorPanel
    {
    public:
        // The rows for a w x h screen (UI coordinates, u per layout unit), inside the top / bottom insets.
        void layout(const PanelModel &m, float w, float h, float u, float insetT, float insetB);
        // The tappable item at (x, y), or -1.
        int hit(float x, float y) const;
        bool contains(float x, float y) const { return !items.empty() && frame.contains(x, y); }

        PanelRect frame;
        std::vector<PanelItem> items;
        float fontSize = 14.0f, target = 44.0f, pad = 8.0f;
        void layoutAt(const PanelModel &m, float w, float h, float u, float insetT, float insetB, float target);
        // A text's width at the panel's font size (an estimate; the drawing shrinks a word that does not fit).
        float textWidth(const std::string &s) const { return static_cast<float>(s.size()) * fontSize * 0.58f; }
    };
}
