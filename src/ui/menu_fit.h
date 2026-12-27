// [sa] How big the overlay menus are and where they go (docs/UX_MENUS.md): the trainer's page (F5) and the settings menu
// (F2) take their row height, padding, help lines, width and place from here, so the desktop and the phone layouts are
// one rule. The sizes, widths and placement are plain C++ (no Dear ImGui, no game, no settings): tests/menu_fit,
// tools/menu_fit_check.py. The measuring of a page's rows
// is the caller's (it has the font); this file only turns numbers into a layout.
#pragma once

#include <string>
#include <vector>

namespace ui::menufit
{
    // ---- switches (settings, each with an environment override for tests; menu_fit_draw.cpp, the game side) ----
    // ui.menu_fit / SA_MENU_FIT: 2 Compact (default: short rows), 1 Roomy (tall rows). Both fit the width to the page.
    enum class Style { Roomy = 1, Compact = 2 };
    Style style();
    // ui.menu_sheet / SA_MENU_SHEET (default on): touch menus use the safe area, with a bottom sheet upright.
    bool sheetOn();
    bool responsiveOn(); // PS2X_UI_RESPONSIVE=0 restores the previous touch menu sizing and placement
    // ui.help_panel / SA_UI_HELP_PANEL (default off since 2026-11-29): the long help card beside F2 and the trainer's ABOUT panel.
    bool helpPanelOn();
    // [sa] ui.tune_chips / SA_TUNE_CHIPS (default on, 2026-11-29): the tuning garage's page is split by category chips (Body,
    // Wheels, Paint, Performance, Extras); 0: the one long list of before.
    bool tuneChipsOn();
    // [sa] SA_MENU_RAIL_X (default on): the tab list shown alone (bottom sheet, narrow layout) has a close X in its header.
    bool railCloseOn();
    // [sa] SA_F2_FIT (default on): the settings menu (F2) is as wide as its page's rows too (settingsWidth).
    bool f2FitOn();
    // [sa] SA_MENU_FIT_FULL (default on, ui_audit 2026-11-29): the fitted F2 also holds its headings (as drawn: capitals),
    // breadcrumb and footer hints, and a heading too long for its row ends in "..." (noted for ui_audit) instead of losing
    // letters; 0: the rows and title only, headings cut letter by letter, as UX2 shipped it.
    bool fitFullOn();
    // [sa] SA_MENU_ROWS_FIRST (default on, phone layout 2026-11-29): F2 keeps at least ~5 rows by shrinking its help block (down
    // to one line, the rest a tap / click away), and the panel stays inside the screen at every Menu size (stackRows); 0: the
    // help block keeps its height, at least 3 rows even off the bottom of the screen, as before.
    bool rowsFirstOn();
    void registerSettings(bool tuningGarage = true); // tuningGarage: the game has one (its row) // the settings (Interface > Menus); with the other add()s
    // Tests: -1 = by the setting, 0.. = forced.
    void setForTests(int style, int sheet, int helpPanel);

    // ---- sizes, in body text sizes ----
    struct Sizes
    {
        float row = 1.9f, pad = 0.8f, head = 2.9f, foot = 1.9f;
        int helpLines = 3;
    };
    Sizes sizes(Style s);
    // Fit finger targets to the safe viewport on short screens, retaining a usable minimum.
    float touchTarget(float unit, float safeW, float safeH);

    // ---- width ----
    // The page width for content that needs `need` (UI coordinates; 0 = not measured yet) in `availW` of safe area at body
    // size `fs`: `need` between 15 and 24 fs (touch 18 and 27 fs). Never more than 95 % of availW.
    float pageWidth(float need, float fs, bool touch, float availW);
    // The settings menu's (F2) width: `need` between 18 and 30 fs (touch 20 and 32 fs); `fit` false: the widest.
    float settingsWidth(float need, float fs, bool touch, float availW, bool fit);

    // A page's content width, kept while the page stays the same (`key`): the widest row seen, so a value that grows and
    // shrinks does not make the panel jump. begin() with another key starts again.
    class Need
    {
    public:
        void begin(const std::string &key);
        void add(float w);
        float value() const { return w_; }
        const std::string &key() const { return key_; }

    private:
        std::string key_;
        float w_ = 0.0f;
    };
    Need &trainerNeed(); // the trainer page's (sa_trainer_menu.inc fills it, unified_menu_draw.cpp reads it)

    // ---- height: the rows first (F2, rowsFirstOn) ----
    struct StackIn
    {
        float room = 0;           // the height the panel may take (its top to the lowest edge it may reach)
        float headH = 0, footH = 0, rowH = 1, pad = 0; // the header, footer, one row, the padding (pad * 0.5 under the rows)
        float helpWant = 0;       // the help block the page would like (its longest help, capped)
        float helpMin = 0;        // the smallest help block (one line)
        int rows = 0, maxRows = 12; // the page's rows; at most this many shown at once
        int minRows = 5;          // shown before the help block keeps more than helpMin
    };
    struct Stack
    {
        int shown = 1;   // rows shown (the rest scrolls); at least 1
        float helpH = 0; // the help block's height
        float h = 0;     // the panel's height: headH + rows + helpH + footH (more than room only when one row and helpMin do not fit)
    };
    // The help block gives way until min(minRows, rows) rows fit, never below helpMin; then as many rows as fit (never more than
    // maxRows or rows, never fewer than 1).
    Stack stackRows(const StackIn &in);
    // The same allocation for lists with wrapped or two-line rows.
    Stack stackRows(const StackIn &in, const std::vector<float> &heights);

    // ---- placement ----
    enum class Place
    {
        Left,   // a panel at the left edge (desktop, a touch screen held sideways): the old place
        Bottom, // a bottom sheet under the game picture, the full safe width (a touch screen held upright)
        Full,   // the second screen: the whole safe area
        Wide,   // an expanded touch panel inside the safe area below the touch controls
    };
    struct Screen
    {
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0; // the safe area (theme::metrics)
        float picX0 = 0, picX1 = 0, picY1 = 0; // the game picture (present::fitRect), UI coordinates
        float topInset = 0;                    // the touch controls' top row (touchmenu::topInset), from the viewport top
        float vpY0 = 0;                        // the viewport's top
        float target = 0;                       // minimum touch target in UI coordinates
        bool responsive = true;
        bool touch = false;
    };
    struct Box
    {
        Place place = Place::Left;
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0; // Bottom: the sheet; Left: x0 and the lowest y1 (the caller keeps its own top)
    };
    // Where a menu goes. On touch screens, `sheet` enables a bottom sheet upright. Other touch layouts use a wide panel.
    // A constrained sheet may overlap the picture to make room for rows.
    Box placeFor(const Screen &s, float fs, bool sheet);
    const char *placeName(Place p); // "left" / "bottom" / "full" / "wide"

    // ---- the tuning camera ----
    // How far right of the middle the car goes (NDC, -1..1) for a panel whose right edge is at `panelX1` in a picture from
    // picX0 to picX1 (the middle of what the panel leaves free); 0 for a bottom sheet (the picture is all free).
    float freeCentreNdc(const Box &b, float panelX1, float picX0, float picX1);

    // ---- the game side (menu_fit_draw.cpp: Dear ImGui, the theme, the presenter; not in the headless test) ----
    // The unit the width limits count in: the text size, or more where finger targets are big beside small text.
    float widthUnit(float fs);
    Screen screenNow();       // this frame's safe area, picture, touch mode
    Box placeNow(float fs);   // placeFor(screenNow(), fs, sheetOn()); on the second screen Full
}
