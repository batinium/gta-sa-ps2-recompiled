// The widgets the screens are made of. Each draws itself in its rectangle and animates by itself (hover, press, focus,
// springs); they take logical sizes through ui::px and colours from theme.h.
#pragma once

#include "render/font.h"
#include "ui/ui.h"

#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{
    enum class ButtonStyle
    {
        Primary,   // the hot pink gradient: the one thing to do next
        Secondary, // a raised control
        Second,    // beside a Primary and as tall: the other way to start (Multiplayer), in the dusk's plum
        Ghost,     // text until hovered
        Danger,
    };

    // ---- text -----------------------------------------------------------------------------------------------------
    enum class Align
    {
        Left,
        Centre,
        Right
    };
    // one line, vertically centred in r, cut with an ellipsis when too long
    void label(render::Font font, float size, Rect r, Color color, std::string_view text, Align align = Align::Left);
    // wrapped at r.w from r.y down; returns the height used
    float paragraph(render::Font font, float size, Rect r, Color color, std::string_view text, float lineHeight = 1.45f);
    float paragraphHeight(render::Font font, float size, float width, std::string_view text, float lineHeight = 1.45f);
    // a small capitals label above a title
    void eyebrow(float x, float y, Color color, std::string_view text);

    // the ring of a widget the keyboard is on (`amount`: Interaction::w->focus)
    void focusRing(const Rect &r, float amount, float radius);

    // ---- controls -------------------------------------------------------------------------------------------------
    // badge: a small solid pink tag after the label ("NEW"), counted in the width
    float buttonWidth(std::string_view label, char32_t icon = 0, float size = 0, render::Font font = render::kFontSemibold,
                      std::string_view badge = {});
    bool button(std::string_view label, Rect r, ButtonStyle style = ButtonStyle::Secondary, char32_t icon = 0,
                bool enabled = true, float size = 0, render::Font font = render::kFontSemibold, std::string_view badge = {});
    // a row of buttons that wraps when a language is long (rows `height` dp tall, theme::tap() for a finger); moves y under
    // it and returns the index pressed, or -1
    struct RowButton
    {
        std::string label;
        ButtonStyle style = ButtonStyle::Ghost;
        char32_t icon = 0;
        bool enabled = true;
    };
    int buttonRow(Rect r, float &y, const std::vector<RowButton> &buttons, float height);
    bool iconButton(std::string_view idLabel, char32_t icon, Rect r, std::string_view tooltip, bool enabled = true,
                    float iconSize = 0);
    bool segmented(std::string_view idLabel, Rect r, const std::vector<std::string> &options, int &selected,
                   bool enabled = true);
    bool toggle(std::string_view idLabel, Rect r, bool &value, bool enabled = true);
    // a selectable row with a radio dot, a title and a line under it
    bool choiceRow(std::string_view idLabel, Rect r, std::string_view title, std::string_view detail, bool selected,
                   bool enabled = true);

    // the press area of a row that opens and closes what is under it, with its arrow centred on x: true when pressed
    bool foldRow(std::string_view idLabel, Rect r, float arrowX, bool open);

    // ---- surfaces and marks ---------------------------------------------------------------------------------------
    void card(Rect r, Color fill = 0, Color edge = 0); // 0: the theme's surface; edge: a coloured left edge
    float pillWidth(std::string_view text);
    void pill(Rect r, std::string_view text, Color color);
    void spinner(float cx, float cy, float radius, Color color, float thickness);
    void checkMark(float cx, float cy, float size, Color color, float thickness, float progress = 1);
    void crossMark(float cx, float cy, float size, Color color, float thickness, float progress = 1);

    enum class Status
    {
        Checking,
        Good,
        Warning,
        Missing,
        Failed,
        Running,
    };
    // a round badge that morphs between states: a spinner becomes a check that draws itself, or a cross
    void statusBadge(Id id, float cx, float cy, float radius, Status status, int number = 0);

    // value 0..1 eased toward; negative: indeterminate (a sliding band)
    void progressBar(Id id, Rect r, float value, Color from, Color to);
    // a number whose digits roll like an odometer when it changes; returns its width
    float rollingNumber(Id id, render::Font font, float size, float x, float baseline, Color color, int value);

    // ---- scrolling ------------------------------------------------------------------------------------------------
    // content between begin and end is drawn at view.y - offset; end() takes the content's bottom (in content
    // coordinates, as drawn) to know how far it can scroll, and draws a scrollbar that shows while it matters
    float beginScroll(Id id, Rect view, bool followEnd = false); // followEnd: stays at the end while it is there (logs)
    void endScroll(Id id, float contentBottom);
    void scrollToEnd(Id id);
    // the area keeps its place while it is not drawn (a list left for a details page and come back to): call before beginScroll
    void keepScroll(Id id);
    // brings the rows [top, bottom] (as drawn, like endScroll's contentBottom) into the view the next frame: a text field
    // that has the soft keyboard in front of it
    void scrollIntoView(Id id, float top, float bottom);
    void scrollBy(Id id, float distance); // a drag near the edge of the list: it runs on, down for a positive distance
    Rect scrollView(Id id);               // where the area was drawn last
    bool scrolledToEnd(Id id);
    std::string_view shownText(std::string_view label); // the part of a label before "##"

    // a monospace log, only its visible lines drawn; follows the end while it is there
    void logView(Id id, Rect r, const std::deque<std::string> &lines);
}
