// The look of the overlay UI: the settings menu (F2), the trainer (F5) and its pages, the Mod Bay card page,
// the report page (F10), the toasts and the fps readout. ONE place for the colours, the text sizes and the shared
// pieces (panel, header, section heading, selected row, scrollbar, help block), so every menu reads the same.
//
// Colours: shared dark surfaces and warm white text, with a title-specific accent for selections and controls.
// Green indicates a switch that is on. PS2X_MENU_TITLE_COLORS=0 restores the original sunset palette.
//
// Sizes (docs/SETTINGS.md "Menu size"): the body text size is chosen from the screen's physical size (platform::uiScreen):
// on a phone or tablet at least 3 mm tall, on a computer in proportion to the window; Settings > Display > Menu size
// (ui.scale) scales it. Every size is rounded to the screen's pixels, so Dear ImGui rasterises few sizes, each sharp.
#pragma once

#include "imgui.h"

#include <string>
#include <vector>

namespace ui::theme
{
    struct Palette
    {
        ImU32 fps; // the fps readout
        // surfaces, back to front
        ImU32 panel, header, surface, control, controlLine;
        // text
        ImU32 text, textSel, dim, faint, help;
        // signal colours
        ImU32 accent, accentHi, onAccent, green, gold, red, section;
        // lines over surfaces
        ImU32 edge, separator, track;
    };
    const Palette &palette();
    ImU32 rgba(int r, int g, int b, float a = 1.0f);
    ImU32 hex(unsigned rgb, float a = 1.0f);
    ImU32 withAlpha(ImU32 col, float a); // col with its alpha scaled

    // ---- sizes (UI coordinates), for this frame ----
    struct Metrics
    {
        float body = 16.0f;   // body text (row labels, values)
        float small = 14.0f;  // help text, footer hints, breadcrumbs
        float title = 21.0f;  // panel titles
        float px = 1.0f;      // one screen pixel
        float mm = 6.3f;      // one millimetre on the screen (from the screen's density)
        float scale = 1.0f;   // ui.scale as a factor (1 = Auto)
        bool touchDevice = false;
        // the part of the screen a menu may use: the viewport less the safe area (notches, rounded corners)
        float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    };
    const Metrics &metrics(); // recomputed once per Dear ImGui frame
    // A size rounded to whole screen pixels (Dear ImGui bakes each size it draws: few, exact sizes stay sharp).
    float snap(float size);
    // The body size times `factor`, rounded.
    float bodySize(float factor = 1.0f);
    ImFont *font();
    // "menu state" / tests: the sizes as text (body px, mm, dpi, scale).
    std::string describe();

    // ---- text ----
    // `text`, cut with an ellipsis to fit `maxW` (unchanged when it fits).
    std::string ellipsize(const std::string &text, float size, float maxW);
    // Draws `text` at x, y cut to end at maxX (an ellipsis when it does not fit); `align` 0 left .. 1 right within x..maxX.
    void text(ImDrawList *dl, float size, float x, float y, float maxX, ImU32 col, const std::string &text, float align = 0.0f);
    // `text` in capitals (UTF-8: accents, the Turkish i, Cyrillic), for a title that is drawn in capitals; look the text up first
    // (gametext::tr) so the capitals are the language's.
    std::string capitals(const std::string &text);
    // A heading: drawn twice a pixel apart (Inter has one weight here), so it reads bold.
    void bold(ImDrawList *dl, float size, float x, float y, ImU32 col, const char *text);
    // Wrapped text in a box; the size steps down (to 80 %) until it fits, then the last line is cut. Returns the size used.
    // `noteCut` false: a cut is not noted for ui_audit (the caller shows the whole text another way: F2's help a tap away).
    float wrapped(ImDrawList *dl, float size, float x0, float y0, float x1, float y1, ImU32 col, const std::string &text, bool noteCut = true);
    // [sa] One more line of wrapped text at `size`: the font's own line advance (wrapped() counts its lines with it).
    float lineAdvance(float size);
    // [sa] True when wrapped() at `size` in a box wrapW x boxH would draw the whole text (stepped down to 80 % at most).
    bool wrapFits(const std::string &text, float size, float wrapW, float boxH);

    // ---- clipping audit ([uipolish2]) ----
    // Every text the theme had to cut (ellipsis, or a wrapped block that did not fit) is noted for the frame; the control
    // channel's `ui clipped` lists those of every frame since its last call, so a hidden run can check every page at any window size.
    struct Clip
    {
        std::string text;
        float need = 0.0f, have = 0.0f; // text width and room, UI coordinates (wrapped: height)
    };
    // `s` cut after the last whole sentence that fits `boxH` when wrapped to `wrapW` (the bottom help line, with the help
    // panel beside it holding the rest); the text as it is when not even the first sentence fits.
    std::string fitSentences(const std::string &s, float size, float wrapW, float boxH);
    void noteClip(const std::string &text, float need, float have);
    std::vector<Clip> lastClips(); // every clip since the last call (once each), and forgets them
    // The help panel (settings ui.help_panel): where it goes for a menu panel drawn at x0..x1, y0..y1: right of it when the
    // viewport has room for at least 18 body-sizes, below it when it has 7 lines, else nothing (the bottom help line stays).
    struct HelpBox
    {
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        bool valid = false;
    };
    // True when the viewport has room beside a menu panel drawn at px0..px1 for the help panel (ui.help_panel on): the bottom
    // help line then keeps whole sentences and the panel the rest; without room the line gets more lines of its own.
    bool helpSideRoom(float px0, float px1);
    HelpBox helpBoxFor(float px0, float py0, float px1, float py1);
    // A card with a heading (the focused row's name) and the long text, word-wrapped; false text-wise cut is noted.
    void helpPanel(ImDrawList *dl, const HelpBox &box, const std::string &title, const std::string &text);

    // ---- pieces ----
    // The panel: a rounded card with a soft shadow, its header band (headH) and an accent line under it.
    void panel(ImDrawList *dl, float x0, float y0, float x1, float y1, float headH, float alpha = 0.94f);
    // A section heading row: small capitals in the section colour and a hairline to the right.
    void section(ImDrawList *dl, float x0, float x1, float y0, float y1, const std::string &label);
    // [sa] The width section() draws `label` at (capitals, letter spacing): what a fitted menu measures a heading with.
    float sectionWidth(const std::string &label);
    // The selected row: a tint and an accent bar at the left.
    void selected(ImDrawList *dl, float x0, float y0, float x1, float y1);
    // A hairline between rows.
    void separator(ImDrawList *dl, float x0, float x1, float y);
    // A scroll indicator at x (its right edge) from y0 to y1: `first` .. `first + shown` of `total`.
    void scrollbar(ImDrawList *dl, float x, float y0, float y1, float first, float shown, float total, float width = 0.0f);
}
