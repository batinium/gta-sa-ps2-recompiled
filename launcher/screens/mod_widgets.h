// What the two halves of the Mods page (mods.cpp "My mods", mod_packs.cpp "Catalogue") share: a category's name in the player's
// language, the chips of a filter and the button that opens the filters. Internal to screens/.
#pragma once

#include "core/math.h"
#include "core/mods/mod_meta.h"

#include <string>
#include <string_view>
#include <vector>

namespace screens::modui
{
    // "Maps / World": the shared header's categoryLabel, translated
    std::string catLabel(core::modmeta::Category c);

    // a pill that filters: 40 dp tall, 48 dp to hit. True when pressed; `width`: what it took
    bool chip(float x, float y, std::string_view text, bool selected, float &width, float height = 40);
    // a row of them, wrapped; `picked` is the one pressed (else unchanged); the y under them
    float chipFlow(float x0, float w, float y, const std::vector<std::string> &labels, const std::vector<bool> &on, int &picked, float height = 40);
    float chipFlow(float x0, float w, float y, const std::vector<std::string> &labels, int selected, int &picked, float height = 40); // one of them is on

    // a small grey heading inside a panel; the y under it
    float panelHeading(float x0, float w, float y, const std::string &text);

    // the button beside a search box: the icon, and how many filters are on as a pink dot with the number; a press flips `open`
    void filterButton(std::string_view idLabel, core::Rect b, int active, bool &open);
}
