// Player-facing highlights from the title guides. Keep platform and content requirements explicit.
#pragma once

#include "shell.h"
#include "core/library.h"

namespace screens
{
    void libraryGallery(render::Rect r, float &y, const core::library::Entry &entry);

    inline std::string previewDescription(const core::library::Entry &e)
    {
        struct Preview { std::string_view id; const char *line; };
        static constexpr Preview previews[] = {
            {"bully", TR_NOOP("Explore a modded Bullworth or team up for missions and races in experimental co-op.")},
        };
        for (const auto &preview : previews)
            if (preview.id == e.id)
                return tr(preview.line);
        return {};
    }

    inline void featureGroup(render::Rect r, float &y, const std::string &heading,
                             const char *const *items, size_t count)
    {
        const float pad = px(15), indent = px(16), size = px(theme::bodyText());
        const float width = std::max(px(1), r.w - 2 * pad - indent);
        const float title = px(17);
        const float header = ui::paragraphHeight(render::kFontSemibold, title, width + indent, heading) + px(8);
        std::vector<float> heights(count);
        float total = 0;
        for (size_t i = 0; i < count; ++i)
        {
            heights[i] = ui::paragraphHeight(render::kFontBody, size, width, tr(items[i]));
            total += heights[i] + (i ? px(5) : 0);
        }
        const render::Rect card{r.x, y, r.w, total + 2 * pad + header};
        render::rect(card, theme::ink(.055f), px(16));
        render::outline(card, theme::ink(.10f), ui::hairline(), px(16));
        ui::paragraph(render::kFontSemibold, title, {r.x + pad, y + pad, width + indent, 0}, theme::kTeal, heading);
        float lineY = y + pad + header;
        for (size_t i = 0; i < count; ++i)
        {
            render::circle(r.x + pad + px(4), lineY + size * .65f, px(2.5f), theme::kTeal);
            ui::paragraph(render::kFontBody, size, {r.x + pad + indent, lineY, width, heights[i]}, theme::kText, tr(items[i]));
            lineY += heights[i] + px(5);
        }
        y = card.bottom() + px(12);
    }

    inline void gameFeatures(render::Rect r, float &y, const core::library::Entry &e)
    {
        static constexpr const char *wide = TR_NOOP("Widescreen and higher resolutions");
        static constexpr const char *input = TR_NOOP("Keyboard, mouse, gamepad and touch controls");
        static constexpr const char *menus = TR_NOOP("In-game settings and trainer (F2 and F5)");
        static constexpr const char *unlocked = TR_NOOP("Adjustable frame rate, including unlimited");
        static constexpr const char *storiesFps = TR_NOOP("Frame rates up to 240 fps");
        static constexpr const char *storiesMods = TR_NOOP("GTA III, Vice City and San Andreas PC mods");
        static constexpr const char *storiesMulti = TR_NOOP("Up to four players online (experimental). Missions and saving are unavailable during shared play.");
        static constexpr const char *storiesSaves = TR_NOOP("Quick saves and autosaves");
        static constexpr const char *sa[] = {
            wide, input, menus, unlocked,
            TR_NOOP("Timers and rhythm fixed at high fps"),
            TR_NOOP("Free roam: up to 8 online (experimental)"),
            TR_NOOP("Local co-op with a second controller"),
            TR_NOOP("PC models and textures, CLEO and Lua mods (.dff, .txd, .cs, .lua). PC .asi and .dll plug-ins do not run.")
        };
        static constexpr const char *bullyMods[] = {
            TR_NOOP("Run compatible Lua collections made for Derpy's Script Loader without the PC plug-in."),
            TR_NOOP("Give Bullworth a new look with HD textures and map mods that replace buildings, trees and terrain.")
        };
        static constexpr const char *bully[] = {
            TR_NOOP("Play missions and race with up to four players in experimental co-op."),
            TR_NOOP("Widescreen up to 32:9 and an unlocked frame rate"),
            TR_NOOP("Bring classes and missions from your own PC copy of Scholarship Edition."),
            input
        };
        static constexpr const char *lcs[] = {
            wide, input, menus, storiesFps,
            TR_NOOP("Fixes bike braking at high frame rates"),
            TR_NOOP("Fixes mission object movement at high fps"),
            storiesMods, TR_NOOP("PC models and textures (.dff, .txd)"), storiesMulti, storiesSaves,
            TR_NOOP("Cars, boats and helicopters on three islands")
        };
        static constexpr const char *vcs[] = {
            wide, input, menus, storiesFps,
            TR_NOOP("Fixes pulsing rain at high frame rates"),
            storiesMods, TR_NOOP("PC models and textures (.dff, .txd)"), storiesMulti, storiesSaves,
            TR_NOOP("Swim in Vice City. The experimental two-city mode needs both games and a Windows desktop.")
        };
        struct Features
        {
            std::string_view id;
            const char *const *items;
            size_t count;
            const char *const *mods = nullptr;
            size_t modCount = 0;
        };
        static constexpr Features features[] = {
            {"sa", sa, std::size(sa)}, {"bully", bully, std::size(bully), bullyMods, std::size(bullyMods)},
            {"lcs", lcs, std::size(lcs)}, {"vcs", vcs, std::size(vcs)}
        };
        for (const auto &f : features)
            if (f.id == e.id)
            {
                if (f.modCount)
                    featureGroup(r, y, tr("Mod support"), f.mods, f.modCount);
                featureGroup(r, y, tr("Game features"), f.items, f.count);
                return;
            }
    }
}
