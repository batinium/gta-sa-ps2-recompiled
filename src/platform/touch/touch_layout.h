// The touch controls' layout: the schema (layouts/default.json, versioned) and where it puts each control on a given
// screen, plus the hit test the touches use. Plain C++ (no SDL, no Dear ImGui, no platform calls): the same code lays out
// and hit-tests on Android, iOS and the desktop, and tests/touch checks it on this computer.
//
// Coordinates are the UI's (Dear ImGui's display coordinates: points on iOS / macOS, pixels on Android). The unit `u`
// is UI coordinates per layout unit (about 1/135 inch).
//
// Any screen shape: the layout has screen classes (a wide phone, a near-square unfolded foldable, a tablet, an upright
// screen, a small one), picked from the screen's aspect and size, each may move or resize controls. The game's picture
// (letterboxed) is known, so controls can sit in the bars beside or under it; a fold (a foldable's hinge) is kept clear.
// The player's own changes (the layout editor) are Edits: a move and a size per group and per control.
#pragma once

#include "platform/touch/touch_json.h"

#include <cstdint>
#include <string>
#include <vector>

namespace touch
{
    // Pad bits a control holds: 1 << platform::GamepadButton (0..13); L2 / R2 above them (sent as the triggers).
    enum PadBit : uint32_t
    {
        BIT_CROSS = 1u << 0,
        BIT_CIRCLE = 1u << 1,
        BIT_SQUARE = 1u << 2,
        BIT_TRIANGLE = 1u << 3,
        BIT_SELECT = 1u << 4,
        BIT_START = 1u << 5,
        BIT_L3 = 1u << 6,
        BIT_R3 = 1u << 7,
        BIT_L1 = 1u << 8,
        BIT_R1 = 1u << 9,
        BIT_UP = 1u << 10,
        BIT_DOWN = 1u << 11,
        BIT_LEFT = 1u << 12,
        BIT_RIGHT = 1u << 13,
        BIT_L2 = 1u << 20,
        BIT_R2 = 1u << 21,
    };
    // "CROSS" -> BIT_CROSS; 0 when unknown.
    uint32_t padBit(const std::string &name);
    const char *padBitName(uint32_t bit);

    // [sa] TOUCHNEON: the layout file's newest version (3: no pedals, the face buttons in vehicles too). 1 and 2 still load.
    constexpr int kLayoutVersion = 3;

    // [sa] TOUCHNEON: what a control shows - the PS2 button it holds, drawn as a vector glyph (touch_overlay.cpp), never a
    // word. From the control's buttons alone, so every layout file gets the same look.
    enum class Glyph
    {
        None,
        Triangle,
        Circle,
        Cross,
        Square,
        L1,
        L2,
        R1,
        R2,
        L3,
        R3,
        L2R2, // both triggers (look behind in a vehicle)
        Dpad,
        Start,
        Select,
        Stick,
    };
    Glyph controlGlyph(uint32_t bits, bool stick = false);
    const char *controlGlyphName(Glyph g); // "TRIANGLE", "L1", "L2+R2", ... ("" for None)

    enum class Shape
    {
        Disc,
        Pill,
        Stick,
        Dpad,
        Pedal, // [stories] a tall plate; only as a control's "pedals" place (Extra::Pedals)
    };

    // [stories] What a game may offer on its buttons besides plain presses. A layout file names the ones its game has ("extras", with
    // each one's default); without that key there are none, and nothing about the buttons is different.
    enum class Extra : int
    {
        SprintToggle,    // "sprint_toggle": its control ("extra") stays held after a tap until the next one
        AcceleratorLock, // "accelerator_lock": its control is there only while this is on
        LookLatch,       // "look_latch": a quick tap on its control holds it; another tap on it, or on the other one, lets go
        DoubleTapFire,   // "double_tap_fire": a tap and then a finger held on the camera's half: Circle (touch_gestures.h)
        TwoFingerAim,    // "two_finger_aim": a tap with two fingers there on foot: as a tap on the AIM button
        WeaponSwipe,     // "weapon_swipe": a swipe on the weapon in the game's HUD on foot: R2 to the right, L2 to the left
        Remap,           // "remap": the player may choose what each button presses (Settings::remap)
        QuickButtons,    // "quick_buttons": the small buttons with this "extra" (quick save, quick load) are there, in a second row at the top
        FastButton,      // "fast_button": the same for fast forward
        Pedals,          // "pedals": the controls with "pedals" in the file are where and what that says (gas and brake as pedals)
        ButtonOpacity,   // "button_opacity": the layout editor sets the opacity of one button or group too (Adjust::opacity)
        LookStick,       // "look_stick": the camera's half is a stick under the thumb (the pad's right stick), not a drag
        VehicleStunts,   // "vehicle_stunts": momentary gas/brake and bike lean combinations
        Count,
    };
    // What the file offers without a switch of its own: the player's choice is kept elsewhere
    constexpr uint32_t kExtraOffers = 1u << static_cast<int>(Extra::Remap) | 1u << static_cast<int>(Extra::ButtonOpacity);
    const char *extraId(Extra e);
    constexpr uint32_t extraBit(Extra e) { return 1u << static_cast<int>(e); }

    // The buttons that can press another one: every one but the D-pad's. An index is a VirtualPad bit, 14 for L2, 15 for R2.
    constexpr int kRemapButtons[] = {0, 1, 2, 3, 8, 9, 14, 15, 6, 7, 4, 5};
    constexpr uint64_t kRemapNone = 0xFEDCBA9876543210ull; // four bits per index: the index it presses
    inline int remapped(uint64_t map, int index) { return static_cast<int>(map >> (4 * index) & 15u); }
    uint64_t withRemap(uint64_t map, int index, int to);
    uint64_t cleanRemap(uint64_t map);                // what is no button of kRemapButtons, or presses none, presses itself
    uint32_t remapBits(uint64_t map, uint32_t bits);  // PadBits through the map

    enum class TopAction
    {
        None,
        ToggleControls, // hide / show the controls
        SettingsMenu,
        Trainer,
        EditLayout, // [sa] opens the layout editor (touch.h openEditor)
        Multiplayer, // [sa] the Multiplayer page; only while the player plays with others (Screen::noMultiplayer)
        Debug, // the corner Debug button (touch.h setDebugButton); not a top-row button of the layout file
        QuickSave, // [stories] the game's quick save and quick load (input::Request)
        QuickLoad,
        FastForward, // [stories] on, and off again; lit while it is on (GameState::fast)
    };

    struct Pos
    {
        std::string ref; // left / right / center / bar / top / bottom / a control id
        float offset = 0.0f;
        int control = -1; // ref resolved to a control index
    };

    // A screen class: which screens it is for (the first that matches wins) and what it changes there.
    struct ScreenClassSpec
    {
        std::string id, name;
        float minAspect = 0.0f, maxAspect = 1e9f; // width / height: minAspect <= aspect < maxAspect
        float maxShortIn = 0.0f;                  // the short side at most this many inches (0: any size)
        float fitHeight = 0.0f;                   // 0: the layout's
        float fitWidth = 0.0f;                    // a screen narrower than this many units scales the layout down (0: none)
        struct Override
        {
            int control = -1;
            bool hasSize = false, hasX = false, hasY = false;
            float size = 0.0f;
            Pos x, y;
        };
        std::vector<Override> overrides;
    };

    struct ContextSpec
    {
        std::string id, name;
        bool stick = false;   // a free touch on the stick's half starts the stick
        bool look = false;    // a free touch on the other half turns the camera
        bool symbols = false; // face buttons show their PS2 symbol only (menus)
        bool flick = false;   // [sa] a free touch anywhere is a drag, whatever the player's Look settings say: the game takes it as a push
        bool always = false;  // [sa] a scene that a button skips: its controls are there for a touch player whatever hides the others (Off, the hide
                              // button), and with a pad or keyboard in use from the first touch on; a free touch does nothing
    };

    struct ControlSpec
    {
        std::string id, label;
        std::vector<std::string> contextLabels; // per context index ("" = label)
        std::string icon;                       // its picture's name (icons/<name>.svg); "": named after the label
        std::vector<std::string> contextIcons;  // per context index ("" = by the context's label, then icon)
        bool weapon = false;                    // on foot it shows what is in hand (GameState::weaponIcon)
        Shape shape = Shape::Disc;
        float size = 20.0f;   // units: a disc's radius, a pill's half width
        uint32_t bits = 0;    // PadBit
        int stickY = 0;       // [sa] held left-stick Y: -1 forward, +1 back; 0 leaves the analog stick alone
        bool remap = true;    // false: a named composite keeps its advertised PS2 inputs despite button remapping
        uint32_t when = 0;    // bit per context index
        int side = 0;         // 0 left, 1 right (before the left-handed mirror)
        int group = -1;
        bool latch = false;   // a tap holds it until the next tap
        int extra = -1;       // the Extra it belongs to (-1: none)
        uint32_t until = 0;   // PadBit: a press of a control with one of these lets go of what a tap holds here
        bool symbol = false;  // a face button: its PS2 symbol is drawn
        bool word = false;    // its label is drawn, not the button's mark
        bool clearAbove = false; // stock cluster moves upward past overlapping controls; saved adjustments take precedence
        bool half = false;    // kept on its side's half
        int arrow = 0;        // -1 / +1: an arrow towards that side (the weapon buttons)
        int accent = -1;      // -1: by side; 0 green; 1 orange
        std::string cluster;
        Pos x, y;
        // [sa] TOUCHICONS: the modern placement ("modern" in the file), where it differs
        bool hasModern = false;
        Pos modernX, modernY;
        float modernSize = 0.0f;

        // [stories] the place and shape while Extra::Pedals is on ("pedals" in the file); it comes before the classic and the modern one
        bool hasPedals = false;
        Pos pedalsX, pedalsY;
        float pedalsSize = 0.0f;
        Shape pedalsShape = Shape::Disc;

        const std::string &labelIn(int context) const;
        const std::string &iconIn(int context) const; // a picture's name, or a label to make it from
    };

    struct GroupSpec
    {
        std::string id, name;
    };

    struct TopButtonSpec
    {
        std::string id;
        TopAction action = TopAction::None;
        uint32_t hold = 0; // PadBit held while touched (none in our own layout)
        uint32_t notIn = 0; // contexts it is not shown in ("not_in"; the game has a text there)
        int extra = -1;     // [stories] the Extra it belongs to: there only while that is on, under the row (-1: always there, in the row)
    };

    struct Defaults
    {
        int mode = 0; // 0 auto, 1 on, 2 off
        int scale = 100, opacity = 65;
        bool leftHanded = false, haptics = true;
    };

    struct Schema
    {
        int version = 0;
        float fitHeight = 340.0f, margin = 12.0f, slop = 7.0f;
        float hingeMargin = 8.0f; // units kept clear on each side of a fold
        // [sa] A phone or tablet (Screen::touch): the margin on every edge is at least edgeMargin (the system's back gesture, a
        // thumb's rest), and a control keeps off the screen's rounded corners (cornerRadius: the usual radius, units)
        float edgeMargin = 20.0f, cornerRadius = 30.0f;
        std::vector<ScreenClassSpec> classes;
        Defaults defaults;
        uint32_t extras = 0, extrasOn = 0; // extraBit: what the game offers, what is on until the player changes it
        std::vector<ContextSpec> contexts;
        std::vector<GroupSpec> groups;
        std::vector<ControlSpec> controls;
        float topHalfW = 13.0f, topHalfH = 8.5f, topTop = 6.0f, topGap = 8.0f;
        std::vector<TopButtonSpec> top;

        // False with `error` set when the text is not a valid layout (unknown keys are errors too: typos must not pass).
        bool load(const std::string &text, std::string &error);
        int context(const std::string &id) const;
        int control(const std::string &id) const;
        int group(const std::string &id) const;
        int topButton(const std::string &id) const;
        int screenClass(const std::string &id) const;
        // The class for a screen of w x h UI coordinates at u per unit (the last class when none matches; -1: none).
        int classFor(float w, float h, float u) const;
    };

    // The player's change to a group or a control: moved by (dx, dy) units, sized by `size` (1 = as laid out), switched off.
    constexpr float kOpacityMin = 0.2f, kOpacityMax = 1.5f; // of one button or group, times the Opacity setting
    struct Adjust
    {
        float dx = 0.0f, dy = 0.0f, size = 1.0f;
        bool off = false; // a control the player does not want: not drawn, takes no touch (the editor shows it faint)
        float opacity = 1.0f; // [stories] of the Opacity setting (Extra::ButtonOpacity); a group's and its control's multiply
        bool isDefault() const { return dx == 0.0f && dy == 0.0f && size == 1.0f && !off && opacity == 1.0f; }
        bool operator==(const Adjust &o) const { return dx == o.dx && dy == o.dy && size == o.size && off == o.off && opacity == o.opacity; }
    };
    // The layout editor's changes on one screen class: one Adjust per group, control and top button (as the schema's lists).
    struct Edits
    {
        std::vector<Adjust> groups, controls, tops;
        float opacityOf(const Schema &s, size_t control) const; // 1: as the Opacity setting says
        void fit(const Schema &s); // sized for `s` (missing ones as laid out)
        bool empty() const;
        bool operator==(const Edits &o) const { return groups == o.groups && controls == o.controls && tops == o.tops; }
    };

    // The layout compiled into the game (layouts/default.json).
    const std::string &defaultSchemaText();

    struct Screen
    {
        float w = 0.0f, h = 0.0f; // UI coordinates
        float u = 1.0f;           // UI coordinates per layout unit
        float scale = 1.0f;       // the Size setting (1 = 100 %)
        float topScale = 1.0f;    // the top row's own size setting
        float insetL = 0.0f, insetT = 0.0f, insetR = 0.0f, insetB = 0.0f; // the safe area's insets (cutouts, rounded corners)
        bool leftHanded = false;
        // the game's picture (UI coordinates); none given (r <= l): a 4:3 picture in the middle
        float picL = 0.0f, picT = 0.0f, picR = 0.0f, picB = 0.0f;
        // a fold to keep clear (a foldable's hinge): the band from (foldL, foldT) to (foldR, foldB); none when empty
        float foldL = 0.0f, foldT = 0.0f, foldR = 0.0f, foldB = 0.0f;
        bool foldFlat = false; // it lies open flat: only a crease in the picture, the top row stays together over it
        int screenClass = -1; // forced (the editor, tests); -1: from the screen's shape
        bool touch = false;   // [sa] a phone or tablet: Schema::edgeMargin and the rounded corners apply
        float cornerR = 0.0f; // [sa] the display's corner radius (UI coordinates; 0: Schema::cornerRadius)
        // [sa] TOUCHGAP switch back (SA_TOUCH_OLD_INSETS=1): fitted to the whole screen, and a phone's edge margin added to
        // the inset (now: fitted to the height the insets leave, each edge the larger of inset + margin and edgeMargin)
        bool oldInsets = false;
        bool modern = false; // [sa] TOUCHICONS: the controls' "modern" places
        bool noTrainer = false; // [sa] ui.trainer_menu off: the top row has no trainer button, the others close up
        uint32_t extras = 0;        // [stories] the extras that are on (extraBit)
        bool noMultiplayer = false; // [sa] nobody to play with: no multiplayer button. It stands behind the others, which never move for it
        bool operator==(const Screen &o) const
        {
            return w == o.w && h == o.h && u == o.u && scale == o.scale && topScale == o.topScale && insetL == o.insetL && insetT == o.insetT && insetR == o.insetR &&
                   insetB == o.insetB && leftHanded == o.leftHanded && picL == o.picL && picT == o.picT && picR == o.picR &&
                   picB == o.picB && foldL == o.foldL && foldT == o.foldT && foldR == o.foldR && foldB == o.foldB && foldFlat == o.foldFlat &&
                   screenClass == o.screenClass && touch == o.touch && cornerR == o.cornerR && oldInsets == o.oldInsets && noTrainer == o.noTrainer && noMultiplayer == o.noMultiplayer && modern == o.modern && extras == o.extras;
        }
        bool hasFold() const { return foldR > foldL && foldB > foldT; }
    };
    // A fold across the screen's middle (vertical: a line from top to bottom at w / 2), `gap` UI coordinates wide.
    void setFold(Screen &s, bool vertical, float gap);

    struct Placed
    {
        float cx = 0.0f, cy = 0.0f, r = 0.0f; // middle, size (as ControlSpec::size, in UI coordinates)
        int side = 0;                         // after the mirror
        Shape shape = Shape::Disc;
        float halfW() const { return r; }
        float halfH() const { return shape == Shape::Pill ? r * 0.65f : shape == Shape::Pedal ? r * 1.55f : r; }
        bool round() const { return shape == Shape::Disc || shape == Shape::Stick || shape == Shape::Dpad; }
    };

    struct Box
    {
        float l = 0.0f, t = 0.0f, r = 0.0f, b = 0.0f;
        bool valid = false;
    };

    class Layout
    {
    public:
        const Schema *schema = nullptr;
        Screen screen;
        std::vector<Placed> controls; // as schema->controls
        float d = 1.0f;               // UI coordinates per unit, scaled (u x size x fit)
        float safeL = 0.0f, safeT = 0.0f, safeR = 0.0f, safeB = 0.0f;
        float picL = 0.0f, picT = 0.0f, picR = 0.0f, picB = 0.0f; // the picture as laid out around
        int screenClass = -1;         // the class used
        std::vector<Placed> tops;     // as schema->top: the small buttons, in their row at the top unless the player moved them
        float topY = 0.0f, topHalfW = 0.0f, topHalfH = 0.0f; // the row: its middle, a button's size
        std::vector<bool> off, topsOff; // switched off by the player; topsOff: also the ones the Screen does without
        bool showOff = false;         // the editor: what is switched off can still be picked
        uint64_t away = 0; // [sa] TOUCHICONS: controls with no use just now (bit per control), not drawn or hit
        // [sa] The Debug button (touch.h setDebugButton): a disc in the top-left corner just below the weapon / look pill
        float debugX = 0.0f, debugY = 0.0f, debugR = 0.0f;

        // Lays out `schema` (kept by pointer) on `screen` with the editor's changes.
        void compute(const Schema &schema, const Screen &screen, const Edits &edits);
        // Old form: the editor's moves only, 2 per group (x, y), in units.
        void compute(const Schema &schema, const Screen &screen, const std::vector<float> &offsets);
        // The box of a group's controls shown in the contexts of `mask` (0 = every context).
        Box groupBox(int group, uint32_t mask) const;
        Box controlBox(int i) const;
        float slop() const { return schema ? schema->slop * d : 7.0f; }
        // how far around its shape a control takes a finger: the slop, more for a small one (a target is 9 mm or larger)
        float grow(const Placed &k) const { return std::max(slop(), 25.6f * d - std::min(k.halfW(), k.halfH())); }
        // (x, y) on a control's drawn shape, grown by `grow` on every side.
        bool contains(int i, float x, float y, float grow) const;
        // The control (not the stick) a touch at (x, y) presses in context `ctx`, or -1: on its shape or within the slop;
        // of two, the one whose middle is nearer relative to its size.
        int hit(float x, float y, int ctx) const;
        // The top-row button at (x, y), or -1 (its touch area a little larger than its drawing).
        int topHit(float x, float y, int ctx = -1) const;
        // Whether a top button is there in context `ctx` (-1: any). In our own menus only where it covers none of them: at the top.
        bool topShown(int i, int ctx) const;
        float topRowBottom() const; // where the buttons still at the top end; 0: none is there
        // A D-pad control's directions at (x, y): none in its middle, two at the diagonals.
        uint32_t dpadBits(int i, float x, float y) const;
        bool shownIn(int i, int ctx) const;
        // The stick's half: 0 left, 1 right (the left-handed preset puts it on the right).
        int stickSide() const;
    };
}
