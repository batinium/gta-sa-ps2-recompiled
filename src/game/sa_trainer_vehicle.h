// [sa] The trainer's Tuning garage and Vehicle tools pages (rows for the Field Kit panel). The panel (sa_trainer_menu.inc) shows
// these rows like its own: a page is a number, a row with `sub` >= 0 opens that page. The work is done by sa_tuning.h.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace gtasa::trainer::vehicle
{
    struct Row
    {
        enum Kind { Item, Sub, Toggle, Adjust, Info } kind = Item;
        std::string label, value;
        bool on = false;
        int sub = -1; // Sub: the page it opens
        std::function<void()> enter, left, right;
    };
    enum Page
    {
        PageTuning = 0,   // the garage: part slots, wheels, paint, paintjob, extras
        PagePaint = 1,    // the four colours (grid under the panel)
        PagePaintjob = 2,
        PageTools = 3,    // repair, flip, nitro, lights, doors (also on the Vehicle page)
        PageSlot = 100,   // + slot type: the parts of one slot
    };
    const char *pageTitle(int page);
    // `chip`: on PageTuning, only that category's rows (garageChips(); "" = every row, as before the chips)
    void rows(int page, std::vector<Row> &out, const std::string &chip = "");
    // [sa] docs/UX_MENUS.md "Tuning categories": the garage page is split by category chips (Body, Wheels, Paint, Performance,
    // Extras) so a phone's sheet shows a few rows at a time; a category with one slot (Wheels) lists its parts directly.
    // ui.tune_chips / SA_TUNE_CHIPS=0: the one long list of before.
    std::vector<std::string> garageChips(); // the categories with rows for the car being tuned; empty when no session runs
    // once per host frame from the panel: `tuningOpen` = a garage page is on the panel's stack (starts / ends the session);
    // `page` / `sel` = the page shown and its highlighted row (the camera turns to that part)
    void frame(bool tuningOpen, int page, int sel);
    // under the panel (x, y = its bottom-left corner, w = its width, fs = font size): the colour grid on the paint page
    void drawBelow(int page, float x, float y, float w, float fs, float alpha);
    bool isGaragePage(int page); // pages that belong to a garage session (the tools page does not)
}
