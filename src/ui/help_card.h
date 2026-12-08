// [sa] The help block under a menu's rows and its help card (docs/UX_MENUS.md "Short screens"), shared by the settings menu
// (F2) and the trainer / unified menu (F5). A help too long for its block shows the whole sentences that fit and a "more" tag;
// a tap / click on the block, Tab or Triangle opens the card over the rows: the row's name, the whole help (a drag / the wheel
// scrolls it when even the card is too short) and how to close it. So no help is out of reach with the help panel
// (ui.help_panel) off. Switch: SA_MENU_ROWS_FIRST (menufit::rowsFirstOn; =0 the old cut with "...").
#pragma once

#include "ui/menu_touch.h"

#include <string>

struct ImDrawList;
typedef unsigned int ImU32;

namespace ui::helpcard
{
    // The help block as drawn this frame: what it shows, cut or whole, where (the well is what a tap hits).
    struct Block
    {
        std::string line;                // what the block shows (whole sentences)
        std::string help;                // the whole help
        bool tabKey = true;              // Tab opens the card (false: the page uses Tab, "click: more" on a keyboard)
        bool cut = false;                // not the whole help: the "more" tag, the card
        touchmenu::Rect well, text;      // the block and its text box
        float moreX0 = 0.0f;             // where the "more" tag starts (cut)
    };
    // The card over the rows: its box and its (scrolled) text box.
    struct Card
    {
        touchmenu::Rect box, text;
        float textH = 0.0f; // the whole help, wrapped
    };
    // Open or not, and how far the card's text is scrolled. One per menu.
    struct State
    {
        bool open = false;
        float scroll = 0.0f;
        std::string of; // the help it shows (another row / page: closed)
    };

    // The "more" tag in the words of the device in use ("Tab: more" on a keyboard; `tabKey` false: "click: more").
    std::string moreTag(bool tabKey = true);
    // Fits `help` (text size `size`) into the block. `canCut` false (a refusal, the help panel beside has the whole text, the
    // switch off): the old behaviour, the whole sentences that fit and "..." (noted for ui_audit).
    Block fitBlock(const std::string &help, float size, float fs, const touchmenu::Rect &well, const touchmenu::Rect &text, bool canCut,
                   bool tabKey = true);
    // Draws the block's text (a cut one is not noted for ui_audit: it is a tap away) and its "more" tag.
    void drawBlock(ImDrawList *dl, const Block &b, float size, ImU32 col);
    // The card in `box` (the rows and the help block), its text `size` with the `pad` of the menu.
    Card cardIn(const touchmenu::Rect &box, float size, float pad, const std::string &help);
    // A drag on the card / the wheel (`wheel`, already 0 when the pointer is elsewhere) scrolls its text.
    void scrollCard(const Card &c, State &st, touchmenu::Gesture &g, float wheel, float size);
    // The card: opaque, the row's name, the whole help scrolled, a scroll bar and how to close it.
    void drawCard(ImDrawList *dl, const Card &c, State &st, float size, float pad, float fs, const std::string &title, const std::string &help);
    // The keys and a tap, the same in every menu: Tab / Triangle (`key`) toggles the card of a cut help; a tap on the card closes
    // it, a tap on a cut block opens it (onTap: true when the tap was used). The card closes by itself when the block shows
    // another help or a whole one.
    void onKey(State &st, const Block &b, bool key);
    bool onTap(State &st, const Block &b, float x, float y);
} // namespace ui::helpcard
