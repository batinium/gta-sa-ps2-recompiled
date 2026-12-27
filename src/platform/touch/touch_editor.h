// The layout editor's controls, laid out for the screen and hit-tested here in plain C++ (tests/touch checks every screen
// class); touch_overlay.cpp draws them, touch.cpp does what a tap asks. The buttons being edited are handled directly (tap,
// drag, pinch: touch_controller.h), so little else is on the screen:
//
//   the bar     always there: a grip, the buttons shown (On foot...), undo, more, Done. One slim line at an edge, where it
//               covers no control; a drag on it moves it elsewhere.
//   the tools   only while a control is picked and no finger holds it: its group, its size, off / on, back home. Beside the
//               picked control, never over it or the bar, on whichever side has room.
//   the sheet   opened from the bar and closed by a touch outside it: the buttons to show, or the rare things (every
//               button's size and opacity, snapping, saved layouts, undo all, reset all).
//
// Made for fingers, by the rules of the touch menus (docs/CONTROLS.md "Touch in the menus"): every button at least the touch
// target (7 mm, 44 points), a tap acts when it is let go on the button it went down on.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace touch
{
    enum class PanelAct
    {
        None,
        // the bar
        Grip,     // only drawn: the whole bar can be dragged
        Contexts, // opens or closes the buttons to show
        Undo,
        More, // opens or closes the sheet
        Done,
        // the tools of the picked control
        Whole, // changes go to its whole group / to it alone
        SizeDown,
        SizeUp,
        Fade, // [stories] minus and plus set the opacity / the size
        OnOff,
        ResetThis, // back home, at its laid-out size
        // the sheet
        Context,     // arg: index into PanelModel::contexts
        AllSizeDown, // the Size setting (every control)
        AllSizeUp,
        OpacityDown,
        OpacityUp,
        Snap,
        Layouts,  // the saved layouts' page
        UndoAll,  // everything as it was when the editor was opened
        ResetAll, // the second tap does it
        Back,     // from the saved layouts to the sheet's first page
        Load,     // arg: the layout (PanelLayout::index)
        SaveNew,  // into the first free slot
        Save,     // into the picked slot
        Rename,   // opens the name field
        Delete,   // the picked slot; the second tap does it
        RenameOk,
        RenameCancel,
    };

    enum class PanelPage
    {
        None,
        Contexts,
        More,
        Layouts,
        Rename,
    };

    enum class PanelIcon
    {
        None,
        Grip,
        Minus,
        Plus,
        Left,
        Right,
        Down,
        Undo,
        More,
        Group,
        Eye,
        EyeOff,
        Reset,
        Fade,
    };

    struct PanelRect
    {
        float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
        bool contains(float x, float y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
        float w() const { return x1 - x0; }
        float h() const { return y1 - y0; }
        bool shown() const { return x1 > x0 && y1 > y0; }
        PanelRect grown(float g) const { return {x0 - g, y0 - g, x1 + g, y1 + g}; }
        bool operator==(const PanelRect &o) const { return x0 == o.x0 && y0 == o.y0 && x1 == o.x1 && y1 == o.y1; }
    };
    float overlapArea(const PanelRect &a, const PanelRect &b); // 0: they do not touch

    struct PanelItem
    {
        PanelRect r;
        PanelAct act = PanelAct::None; // None: a text
        int arg = 0;
        std::string label;
        PanelIcon icon = PanelIcon::None;
        bool on = false;      // a switch that is on / the chosen one of several
        bool picked = false;  // the layout that Save, Rename and Delete are for (changed since it was loaded)
        bool enabled = true;  // shown dimmed and not tappable when false
        bool primary = false; // Done
        bool danger = false;  // armed: the next tap does it
        bool toggle = false;  // a row with a switch at its right
        bool left = false;    // the label at the left
        bool field = false;   // the name field's place (touch_overlay.cpp draws the text input there)
    };

    struct PanelLayout
    {
        int index = 0; // as touch::layoutName
        std::string name;
        bool inUse = false, picked = false;
    };

    // What the panel shows (touch.cpp fills it).
    struct PanelModel
    {
        std::function<std::string(const std::string &)> tr = [](const std::string &s) { return s; }; // the menu language
        PanelPage page = PanelPage::None;
        bool busy = false;                 // a finger holds a control: no tools, nothing moves
        std::vector<PanelRect> obstacles;  // the controls on the screen: the bar keeps off them
        std::vector<std::string> contexts; // the contexts' short names
        int context = 0;
        int selection = -1;                // the picked control (-1: none), its place and state
        PanelRect selectionBox;
        bool hasGroup = false, whole = false, selectionOff = false, selectionChanged = false;
        int selectionSize = 100;           // %
        bool canFade = false, fading = false; // [stories] a button's own opacity can be set; minus and plus do that now
        int selectionOpacity = 100;        // % of the opacity below
        int size = 100, opacity = 65;      // %
        bool snap = true;
        bool canUndo = false;
        std::vector<PanelLayout> layouts;  // the presets and the used slots
        bool slotFree = true;              // Save as new has room
        bool slotPicked = false;           // a used slot is picked: Save, Rename, Delete
        PanelAct armed = PanelAct::None;   // Delete / ResetAll was tapped once
        int renameLimit = 20;              // characters the field takes
        std::string status;                // a line for a moment ("Custom 1: saved")
    };

    class EditorPanel
    {
    public:
        // Lays everything out inside `safe` (UI coordinates, u per layout unit). The bar and the tools stay where they are
        // while that place is still good.
        void layout(const PanelModel &m, const PanelRect &safe, float u);
        // The tappable item at (x, y), or -1.
        int hit(float x, float y) const;
        bool contains(float x, float y) const { return bar.contains(x, y) || tools.contains(x, y) || sheet.contains(x, y); }
        // The bar where the player drags it (its top left corner; kept on the screen), until the screen changes.
        void moveBar(float x, float y);
        // A clear place for a w x h text near the bar.
        PanelRect spotFor(float w, float h) const;

        PanelRect bar, tools, sheet, toast; // not shown: empty
        std::vector<PanelItem> items;       // the bar's, the tools', then the sheet's
        size_t sheetFrom = 0;               // the sheet's first item (it lies over the bar where a small screen has no room beside it)
        float target = 44.0f;               // the touch target
        std::string status;
        // A text's width at a font size (an estimate; the drawing shrinks a word that does not fit).
        static float textWidth(const std::string &s, float size);

    private:
        void layoutBar(const PanelModel &m);
        void layoutTools(const PanelModel &m);
        void layoutSheet(const PanelModel &m);

        PanelRect m_safe;
        std::vector<PanelRect> m_obstacles; // the controls, as the bar last saw them
        bool m_barPlaced = false, m_barMoved = false, m_barNarrow = false;
        int m_toolsFor = -1; // the tools were placed for this control (-1: not placed)
        int m_toolsShape = 0;
        PanelRect m_toolsAt;
        float m_toolsApart = 0.0f; // how far from the control that is
        std::string m_toastFor;
    };
}
