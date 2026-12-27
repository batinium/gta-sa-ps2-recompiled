// See name_tags.h.
#include "core/net/name_tags.h"

#include "net/protocol.h"
#include "render/presenter.h"
#include "runtime/gs/gs_hw.h"
#include "ui/theme.h"
#include "util/strfmt.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <vector>

namespace
{
    using sa_str::fmt;

    // Frame generation shows a picture between two real ones, with the people halfway: the names go there as well
    struct NamePlace
    {
        int64_t shown = 0; // the picture's game time
        ImVec2 now, before;
    };
    struct NameLetters
    {
        int first, last; // of the background list's corners
        ImVec2 back;
    };
    NamePlace g_namePlaces[sa_net::kMaxPlayers]; // main thread
    std::vector<NameLetters> g_nameLetters;
    ImDrawList *g_nameList = nullptr; // where they are: after the frame's end ImGui has no current list to ask for
    int g_nameFrame = -1;
    void namesBetween(bool between)
    {
        ImDrawList *dl = g_nameList;
        if (g_nameLetters.empty() || !dl || g_nameFrame != ImGui::GetFrameCount())
            return;
        for (const NameLetters &n : g_nameLetters)
            for (int v = n.first; v < std::min(n.last, dl->VtxBuffer.Size); ++v)
            {
                ImVec2 &at = dl->VtxBuffer[v].pos;
                at = between ? ImVec2(at.x + n.back.x, at.y + n.back.y) : ImVec2(at.x - n.back.x, at.y - n.back.y);
            }
    }
    std::vector<ImVec4> g_used; // left, top, right, bottom of the names written so far
}

namespace core::net::nametags
{
    void begin()
    {
        g_nameLetters.clear(), g_used.clear();
        present::setUiBetweenPictures(namesBetween);
    }

    void draw(const Tag &t)
    {
        if (t.player < 0 || t.player >= sa_net::kMaxPlayers || t.x < -0.1f || t.x > 1.1f || t.y < -0.1f || t.y > 1.1f)
            return;
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        float x0 = 0, y0 = 0, w = 0, h = 0;
        const float aspect = present::displayAspect(true);
        present::fitRect(aspect, aspect, vp->Size.x, vp->Size.y, x0, y0, w, h);
        if (w < 8.0f)
            return;
        const ui::theme::Metrics &m = ui::theme::metrics();
        ImFont *font = ui::theme::font();
        ImDrawList *dl = ImGui::GetBackgroundDrawList();
        g_nameList = dl, g_nameFrame = ImGui::GetFrameCount();
        const float written = ui::theme::snap(m.small * 1.43f); // one size for all, scaled below: no new letters and no steps while somebody comes closer
        const ImVec2 corner(vp->Pos.x + 8.0f, vp->Pos.y + 8.0f);
        const float scale = m.small * 1.3f * std::clamp(1.15f - t.away / 200.0f, 0.8f, 1.1f) / written, size = written * scale;
        const auto wide = [&](const std::string &text) { return font->CalcTextSizeA(written, 1e9f, 0.0f, text.c_str()).x * scale; };
        // the distance comes slowly from 15 m on, and takes the same room whatever its digits are: the name does not hop
        const std::string far = fmt<32>("  %.0f m", t.away);
        std::string room = far;
        std::replace_if(room.begin(), room.end(), [](char d) { return d >= '0' && d <= '9'; }, '0');
        const float shows = std::clamp((t.away - 15.0f) / 3.0f, 0.0f, 1.0f), nameWide = wide(t.name), tw = nameWide + shows * wide(room);
        ImVec2 to(vp->Pos.x + x0 + t.x * w - tw * 0.5f, vp->Pos.y + y0 + t.y * h - size);
        for (size_t again = 0; again < g_used.size(); ++again) // who stands together or rides in one car: one name above the other, the lowest number at the bottom
            for (const ImVec4 &u : g_used)
                if (to.x < u.z && to.x + tw > u.x && to.y < u.w - size * 0.2f && to.y + size * 0.8f > u.y)
                    to.y = u.y - size;
        g_used.push_back(ImVec4(to.x, to.y, to.x + tw, to.y + size));
        NamePlace &place = g_namePlaces[t.player];
        if (const int64_t shown = gsHwShownStampNs(); shown != place.shown)
        {
            const bool next = shown > place.shown && shown - place.shown < 250000000ll && std::hypot(to.x - place.now.x, to.y - place.now.y) < 0.2f * w;
            place = {shown, to, next ? place.now : to};
        }
        const int letters = dl->VtxBuffer.Size;
        // Text is put on whole pixels: a name that moves would shake. Written in the corner, then its letters are moved to the exact place.
        const auto write = [&](const std::string &text, float x, float alpha) {
            const int first = dl->VtxBuffer.Size;
            for (const ImVec2 d : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1), ImVec2(1.4f, 1.4f), ImVec2(0, 0)})
            {
                const bool own = d.x == 0.0f && d.y == 0.0f;
                const int copy = dl->VtxBuffer.Size;
                dl->AddText(font, written, corner, ui::theme::withAlpha(own ? t.guarded ? IM_COL32(200, 200, 205, 255) : IM_COL32(t.colour[0], t.colour[1], t.colour[2], 255) : IM_COL32(0, 0, 0, 150), alpha), text.c_str());
                for (int v = copy; v < dl->VtxBuffer.Size; ++v)
                    dl->VtxBuffer[v].pos.x += d.x * m.px, dl->VtxBuffer[v].pos.y += d.y * m.px;
            }
            for (int v = first; v < dl->VtxBuffer.Size; ++v)
            {
                ImVec2 &at = dl->VtxBuffer[v].pos;
                at = ImVec2(x + (at.x - corner.x) * scale, to.y + (at.y - corner.y) * scale);
            }
        };
        write(t.name, to.x, t.alpha);
        if (t.guarded)
        {
            const ImVec2 s(to.x - size * 0.95f, to.y + size * 0.1f);
            const float wide2 = size * 0.7f, high = size * 0.85f;
            for (const bool back : {true, false})
            {
                const float o = back ? 1.5f * m.px : 0.0f;
                const ImVec2 edge[] = {{s.x - o, s.y + high * 0.12f - o}, {s.x + wide2 * 0.5f, s.y - o}, {s.x + wide2 + o, s.y + high * 0.12f - o}, {s.x + wide2 + o, s.y + high * 0.55f}, {s.x + wide2 * 0.5f, s.y + high + o}, {s.x - o, s.y + high * 0.55f}};
                dl->AddConvexPolyFilled(edge, static_cast<int>(std::size(edge)), ui::theme::withAlpha(back ? IM_COL32(0, 0, 0, 170) : IM_COL32(235, 235, 240, 255), t.alpha));
            }
        }
        if (shows > 0.0f)
            write(far, to.x + nameWide, t.alpha * shows);
        g_nameLetters.push_back({letters, dl->VtxBuffer.Size, ImVec2((place.before.x - to.x) * 0.5f, (place.before.y - to.y) * 0.5f)});
    }
}
