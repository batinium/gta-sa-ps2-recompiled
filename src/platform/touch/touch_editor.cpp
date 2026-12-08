// See touch_editor.h.
#include "platform/touch/touch_editor.h"

#include <algorithm>
#include <cmath>

namespace touch
{
    void EditorPanel::layout(const PanelModel &m, float w, float h, float u, float insetT, float insetB)
    {
        // the touch target: 44 points, never under 7 mm (a unit is 1/135 inch: 7 mm = 37 units); on a small screen
        // smaller until the panel fits (never under 4.5 mm)
        float t = std::round(std::max(44.0f, 37.0f * u));
        for (int i = 0; i < 8; ++i)
        {
            layoutAt(m, w, h, u, insetT, insetB, t);
            if (frame.h() <= h - insetT - insetB || t <= 24.0f * u)
                break;
            t = std::max(24.0f * u, std::round(t * 0.88f));
        }
    }

    void EditorPanel::layoutAt(const PanelModel &m, float w, float h, float u, float insetT, float insetB, float t)
    {
        (void)u;
        items.clear();
        target = t;
        fontSize = std::round(target * 0.4f);
        pad = std::round(target * 0.22f);
        const float gap = std::round(target * 0.14f);
        const float maxW = std::max(target * 4.0f, w - 2.0f * pad);

        struct Row
        {
            std::vector<PanelItem> items;
        };
        std::vector<Row> rows;
        auto button = [&](PanelAct act, const std::string &label, int arg = 0, bool on = false, bool enabled = true) {
            PanelItem it;
            it.act = act;
            it.arg = arg;
            it.label = label;
            it.on = on;
            it.enabled = enabled;
            it.r.x1 = std::max(target, textWidth(label) + 2.0f * pad);
            return it;
        };
        auto icon = [&](PanelAct act, PanelIcon ic, bool enabled = true) {
            PanelItem it;
            it.act = act;
            it.icon = ic;
            it.enabled = enabled;
            it.r.x1 = target;
            return it;
        };
        auto text = [&](const std::string &label, float minW = 0.0f) {
            PanelItem it;
            it.label = label;
            it.r.x1 = std::max(minW, textWidth(label) + pad);
            return it;
        };

        auto field = [&](float minW) {
            PanelItem it;
            it.field = true;
            it.r.x1 = minW;
            return it;
        };

        if (m.renaming)
        {
            Row head;
            head.items.push_back(text("Name for this layout (" + std::to_string(m.renameLimit) + " letters at most)"));
            rows.push_back(head);
            Row in;
            in.items.push_back(field(textWidth(std::string(static_cast<size_t>(m.renameLimit) + 2, 'm')) * 0.8f));
            PanelItem ok = button(PanelAct::RenameOk, "OK");
            ok.primary = true;
            in.items.push_back(ok);
            in.items.push_back(button(PanelAct::RenameCancel, "Cancel"));
            rows.push_back(in);
        }
        else
        {
        Row title;
        title.items.push_back(text("Edit layout - " + m.screenClass));
        title.items.push_back(button(PanelAct::Move, "Move panel"));
        PanelItem done = button(PanelAct::Done, "Done");
        done.primary = true;
        title.items.push_back(done);
        rows.push_back(title);

        Row ctx;
        for (size_t i = 0; i < m.contexts.size(); ++i)
            ctx.items.push_back(button(PanelAct::Context, m.contexts[i], static_cast<int>(i), static_cast<int>(i) == m.context));
        rows.push_back(ctx);

        Row sel;
        const bool any = !m.selection.empty();
        sel.items.push_back(text(any ? m.selection : "Tap a button to pick it", textWidth("Tap a button to pick it") * 0.5f));
        sel.items.push_back(button(PanelAct::Whole, m.whole ? "Whole group" : "This button", 0, m.whole));
        sel.items.push_back(icon(PanelAct::SizeDown, PanelIcon::Minus, any));
        sel.items.push_back(text(std::to_string(m.selectionSize) + " %", textWidth("200 %") + pad));
        sel.items.push_back(icon(PanelAct::SizeUp, PanelIcon::Plus, any));
        sel.items.push_back(button(PanelAct::ResetThis, "Reset this", 0, false, any));
        rows.push_back(sel);

        Row all;
        all.items.push_back(text("All:"));
        all.items.push_back(icon(PanelAct::AllSizeDown, PanelIcon::Minus));
        all.items.push_back(text("Size " + std::to_string(m.size) + " %", textWidth("Size 140 %") + pad));
        all.items.push_back(icon(PanelAct::AllSizeUp, PanelIcon::Plus));
        all.items.push_back(icon(PanelAct::OpacityDown, PanelIcon::Minus));
        all.items.push_back(text("Opacity " + std::to_string(m.opacity) + " %", textWidth("Opacity 100 %") + pad));
        all.items.push_back(icon(PanelAct::OpacityUp, PanelIcon::Plus));
        all.items.push_back(button(PanelAct::Snap, "Snap", 0, m.snap));
        all.items.push_back(button(PanelAct::ResetAll, "Reset all"));
        rows.push_back(all);

        Row lay;
        lay.items.push_back(icon(PanelAct::LayoutPrev, PanelIcon::Left));
        lay.items.push_back(text(m.layout, textWidth("Left-handed (in use)") + pad));
        lay.items.push_back(icon(PanelAct::LayoutNext, PanelIcon::Right));
        lay.items.push_back(button(PanelAct::Load, "Load", 0, false, m.layoutLoadable));
        lay.items.push_back(button(PanelAct::Save, "Save", 0, false, m.layoutSavable));
        lay.items.push_back(button(PanelAct::Rename, "Rename", 0, false, m.layoutCustom));
        lay.items.push_back(button(PanelAct::Delete, m.deleteArmed ? "Sure?" : "Delete", 0, m.deleteArmed, m.layoutCustom));
        rows.push_back(lay);

        }

        // lines: a row wraps where it is wider than the screen
        std::vector<std::vector<PanelItem>> lines;
        for (Row &r : rows)
        {
            std::vector<PanelItem> line;
            float x = 0.0f;
            for (PanelItem &it : r.items)
            {
                const float iw = std::min(it.r.x1, maxW);
                if (!line.empty() && x + gap + iw > maxW)
                {
                    lines.push_back(line);
                    line.clear();
                    x = 0.0f;
                }
                it.r.x0 = line.empty() ? 0.0f : x + gap;
                it.r.x1 = it.r.x0 + iw;
                x = it.r.x1;
                line.push_back(it);
            }
            lines.push_back(line);
        }
        float panelW = 0.0f;
        for (const auto &line : lines)
            panelW = std::max(panelW, line.empty() ? 0.0f : line.back().r.x1);
        const bool status = !m.status.empty();
        const float panelH = static_cast<float>(lines.size()) * target + static_cast<float>(lines.size() - 1) * gap +
                             (status ? fontSize * 1.4f : 0.0f);
        frame.x0 = std::round((w - panelW) / 2.0f) - pad;
        frame.x1 = frame.x0 + panelW + 2.0f * pad;
        const float fh = panelH + 2.0f * pad;
        const float top = insetT + pad, bottom = h - insetB - pad;
        frame.y0 = m.place == 1 ? top : m.place == 2 ? bottom - fh : std::round((h - fh) / 2.0f);
        frame.y0 = std::max(insetT, std::min(frame.y0, h - insetB - fh));
        frame.y1 = frame.y0 + fh;
        float y = frame.y0 + pad;
        for (auto &line : lines)
        {
            // each line centred in the panel
            const float lw = line.empty() ? 0.0f : line.back().r.x1, dx = frame.x0 + pad + std::round((panelW - lw) / 2.0f);
            for (PanelItem &it : line)
            {
                it.r.x0 += dx;
                it.r.x1 += dx;
                it.r.y0 = y;
                it.r.y1 = y + target;
                items.push_back(it);
            }
            y += target + gap;
        }
        if (status)
        {
            PanelItem it;
            it.label = m.status;
            it.r = PanelRect{frame.x0 + pad, y - gap, frame.x1 - pad, y - gap + fontSize * 1.4f};
            items.push_back(it);
        }
    }

    int EditorPanel::hit(float x, float y) const
    {
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].act != PanelAct::None && items[i].enabled && items[i].r.contains(x, y))
                return static_cast<int>(i);
        return -1;
    }
}
