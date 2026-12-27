#include "mod_widgets.h"

#include "core/game.h"
#include "core/i18n.h"
#include "render/draw.h"
#include "render/font.h"
#include "ui/theme.h"
#include "ui/widgets.h"

namespace screens::modui
{
    using namespace render;
    using core::Rect;
    using core::withAlpha;
    using ui::px;
    using Cat = core::modmeta::Category;

    // dup-ok: a table of names for the screen, the same shape as the other pages' name tables (moved here from mods.cpp)
    std::string catLabel(Cat c)
    {
        switch (c)
        {
        case Cat::Vehicles: return tr("Vehicles");
        case Cat::Weapons: return tr("Weapons");
        case Cat::Peds: return tr("Peds / Skins");
        case Cat::Maps: return tr("Maps / World");
        case Cat::Audio: return tr("Audio");
        case Cat::Scripts: return core::kGame.cleoFilter ? tr("Scripts / CLEO") : tr("Scripts");
        case Cat::UI: return tr("UI / Textures");
        case Cat::Missions: return tr("Missions");
        case Cat::WholeGame: return tr("Whole game");
        default: return tr("Other");
        }
    }

    bool chip(float x, float y, std::string_view text, bool selected, float &width, float height)
    {
        const float h = px(height);
        width = ui::buttonWidth(text) - px(18);
        const Rect r{x, y, width, h};
        const ui::Interaction in = ui::interact(ui::id(text), {x, y - px(4), width, h + px(8)}, true);
        const Color c = selected ? theme::kPink : theme::kDim;
        const Color top = selected ? withAlpha(theme::kPink, 0.16f + 0.06f * in.w->press) : theme::ink(0.04f + 0.05f * in.w->press);
        rectEx(r, top, selected ? withAlpha(theme::kPink, 0.12f) : top, r.h * 0.5f,
               selected ? withAlpha(theme::kPink, 0.45f) : theme::ink(0.10f), ui::hairline());
        ui::label(selected ? kFontSemibold : kFontBody, px(theme::smallText()), r.inset(px(8), 0), selected ? theme::kText : c, text, ui::Align::Centre);
        ui::focusRing(r, in.w->focus, r.h * 0.5f);
        return in.clicked;
    }

    float chipFlow(float x0, float w, float y, const std::vector<std::string> &labels, const std::vector<bool> &on, int &picked, float height)
    {
        float x = x0;
        for (size_t i = 0; i < labels.size(); ++i)
        {
            float cw = 0;
            const float need = ui::buttonWidth(labels[i]) - px(18);
            if (x + need > x0 + w && x > x0)
            {
                x = x0;
                y += px(height + 8);
            }
            if (chip(x, y, labels[i], i < on.size() && on[i], cw, height))
                picked = int(i);
            x += cw + px(8);
        }
        return y + px(height + 8);
    }

    float chipFlow(float x0, float w, float y, const std::vector<std::string> &labels, int selected, int &picked, float height)
    {
        std::vector<bool> on(labels.size(), false);
        if (selected >= 0 && size_t(selected) < on.size())
            on[size_t(selected)] = true;
        return chipFlow(x0, w, y, labels, on, picked, height);
    }

    float panelHeading(float x0, float w, float y, const std::string &text)
    {
        ui::label(kFontSemibold, px(theme::smallText()), {x0, y, w, px(22)}, theme::kFaint, text);
        return y + px(28);
    }

    void filterButton(std::string_view idLabel, Rect b, int active, bool &open)
    {
        const bool lit = open || active > 0;
        const Color fill = withAlpha(theme::kPink, open ? 0.20f : 0.10f);
        rectEx(b, lit ? fill : theme::kWell, lit ? fill : theme::kWellBottom, px(10), open ? theme::kPink : theme::ink(0.10f), px(1.2f));
        if (ui::iconButton(idLabel, theme::icon::kFilter, b, tr("Filters"), true, px(18)))
            open = !open;
        if (active > 0)
        {
            const float d = px(18);
            rect({b.right() - d + px(2), b.y - px(2), d, d}, theme::kPink, d * 0.5f);
            ui::label(kFontSemibold, px(11), {b.right() - d + px(2), b.y - px(2), d, d}, theme::kNight, std::to_string(active), ui::Align::Centre);
        }
    }
}
