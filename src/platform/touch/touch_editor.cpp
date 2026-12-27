// See touch_editor.h.
#include "platform/touch/touch_editor.h"
#include "util/str.h"

#include <algorithm>
#include <cmath>

namespace touch
{
    float overlapArea(const PanelRect &a, const PanelRect &b)
    {
        const float w = std::min(a.x1, b.x1) - std::max(a.x0, b.x0), h = std::min(a.y1, b.y1) - std::max(a.y0, b.y0);
        return w > 0.0f && h > 0.0f ? w * h : 0.0f;
    }

    namespace
    {
        using Rows = std::vector<std::vector<PanelItem>>;

        PanelItem panelButton(PanelAct act, const std::string &label, float w)
        {
            PanelItem it;
            it.act = act;
            it.label = label;
            it.r.x1 = w;
            return it;
        }
        PanelItem panelIcon(PanelAct act, PanelIcon icon, float w, bool enabled = true)
        {
            PanelItem it = panelButton(act, "", w);
            it.icon = icon;
            it.enabled = enabled;
            return it;
        }

        // The rows' places from (0, 0) on: `t` high, `gap` apart. Returns the size (pad around it).
        PanelRect layRows(Rows &rows, float t, float gap, float pad)
        {
            PanelRect box;
            float y = pad;
            for (auto &row : rows)
            {
                float x = pad;
                for (PanelItem &it : row)
                {
                    const float w = it.r.x1;
                    it.r = PanelRect{x, y, x + w, y + t};
                    x += w + gap;
                }
                box.x1 = std::max(box.x1, x - gap + pad);
                y += t + gap;
            }
            box.y1 = y - gap + pad;
            return box;
        }

        void addRowItems(std::vector<PanelItem> &items, const Rows &rows, const PanelRect &at)
        {
            for (const auto &row : rows)
                for (PanelItem it : row)
                {
                    it.r = PanelRect{it.r.x0 + at.x0, it.r.y0 + at.y0, it.r.x1 + at.x0, it.r.y1 + at.y0};
                    items.push_back(it);
                }
        }

        PanelRect rectAt(float x, float y, float w, float h) { return PanelRect{x, y, x + w, y + h}; }

        // w x h kept inside `area` (its top left corner stays in when it is too large)
        PanelRect keptIn(float x, float y, float w, float h, const PanelRect &area)
        {
            return rectAt(std::max(area.x0, std::min(x, area.x1 - w)), std::max(area.y0, std::min(y, area.y1 - h)), w, h);
        }

        // The place in `area` for w x h that costs least, looked for in steps.
        template <class Cost> PanelRect bestSpot(float w, float h, const PanelRect &area, float step, Cost cost, float *least = nullptr)
        {
            PanelRect best = keptIn(area.x0, area.y0, w, h, area);
            float bestCost = cost(best);
            const float lastX = std::max(area.x0, area.x1 - w), lastY = std::max(area.y0, area.y1 - h);
            for (float y = area.y0;; y = std::min(y + step, lastY))
            {
                for (float x = area.x0;; x = std::min(x + step, lastX))
                {
                    const PanelRect r = rectAt(x, y, w, h);
                    if (const float c = cost(r); c < bestCost)
                    {
                        bestCost = c;
                        best = r;
                    }
                    if (x >= lastX)
                        break;
                }
                if (y >= lastY)
                    break;
            }
            if (least)
                *least = bestCost;
            return best;
        }

        float covered(const PanelRect &r, const std::vector<PanelRect> &others, float gap)
        {
            float a = 0.0f;
            for (const PanelRect &o : others)
                a += overlapArea(r, o.grown(gap));
            return a;
        }

        // how far apart two boxes are (0: they touch)
        float panelGap(const PanelRect &a, const PanelRect &b)
        {
            return std::hypot(std::max({0.0f, a.x0 - b.x1, b.x0 - a.x1}), std::max({0.0f, a.y0 - b.y1, b.y0 - a.y1}));
        }

        constexpr float kGap = 0.1f, kPad = 0.1f; // of the touch target
    }

    float EditorPanel::textWidth(const std::string &s, float size) { return static_cast<float>(sa_util::utf8Length(s)) * size * 0.58f; }

    void EditorPanel::layout(const PanelModel &m, const PanelRect &safe, float u)
    {
        items.clear();
        sheet = tools = PanelRect{};
        status = m.status;
        if (!(safe == m_safe))
        {
            m_safe = safe;
            m_barPlaced = m_barMoved = false;
            m_toolsFor = -1;
            m_toastFor.clear();
        }
        // the touch target: 44 points, never under 7 mm (a unit is 1/135 inch: 7 mm = 37 units)
        target = std::round(std::max(44.0f, 37.0f * u));
        layoutBar(m);
        sheetFrom = items.size();
        if (m.page != PanelPage::None)
            layoutSheet(m);
        else if (m.selection >= 0 && !m.busy)
        {
            layoutTools(m);
            sheetFrom = items.size();
        }
        else
            m_toolsFor = -1; // placed again once the finger is up

        if (m.status.empty())
        {
            toast = PanelRect{};
            m_toastFor.clear();
        }
        else if (const std::string key = m.status + "/" + std::to_string(static_cast<int>(m.page)) + "/" + std::to_string(m_toolsFor);
                 !m.busy && (key != m_toastFor || overlapArea(toast, bar) > 0.0f))
        {
            m_toastFor = key;
            const float size = target * 0.36f;
            toast = PanelRect{}; // not in its own way
            toast = spotFor(std::min(textWidth(m.status, size) + target * 0.6f, safe.w()), target * 0.7f);
        }
    }

    void EditorPanel::layoutBar(const PanelModel &m)
    {
        const std::string context = m.context >= 0 && m.context < static_cast<int>(m.contexts.size()) ? m.contexts[m.context] : m.tr("Menus");
        const std::string done = m.tr("Done");
        const float size = target * 0.4f, gap = target * kGap, pad = target * kPad;
        float longest = textWidth(context, size); // the context button as wide as its longest name: the bar keeps its size
        for (const std::string &c : m.contexts)
            longest = std::max(longest, textWidth(c, size));
        auto build = [&](Rows &rows) {
            float contextW = longest + target * (m_barNarrow ? 0.1f : 0.9f), doneW = std::max(target, textWidth(done, size) + target * (m_barNarrow ? 0.15f : 0.7f));
            const float grip = target * 0.45f, others = grip + 2.0f * target + 4.0f * gap + 2.0f * pad;
            if (const float room = m_safe.w() - others; contextW + doneW > room) // a narrow screen: the words shrink
            {
                const float k = std::max(0.0f, room) / (contextW + doneW);
                contextW = std::max(target, contextW * k);
                doneW = std::max(target, doneW * k);
            }
            rows.assign(1, {});
            rows[0].push_back(panelIcon(PanelAct::Grip, PanelIcon::Grip, grip));
            PanelItem ctx = panelButton(PanelAct::Contexts, context, contextW);
            ctx.icon = PanelIcon::Down;
            ctx.on = m.page == PanelPage::Contexts;
            rows[0].push_back(ctx);
            rows[0].push_back(panelIcon(PanelAct::Undo, PanelIcon::Undo, target, m.canUndo));
            PanelItem more = panelIcon(PanelAct::More, PanelIcon::More, target);
            more.on = m.page == PanelPage::More || m.page == PanelPage::Layouts || m.page == PanelPage::Rename;
            rows[0].push_back(more);
            PanelItem dn = panelButton(PanelAct::Done, done, doneW);
            dn.primary = true;
            rows[0].push_back(dn);
            return layRows(rows, target, gap, pad);
        };
        Rows rows;
        PanelRect box = build(rows);
        if (m_barMoved)
            bar = keptIn(bar.x0, bar.y0, box.w(), box.h(), m_safe);
        else if (!m_barPlaced || std::fabs(bar.w() - box.w()) > 0.5f ||
                 (!m.busy && m.page == PanelPage::None && m.obstacles != m_obstacles && covered(bar, m.obstacles, 0.0f) > 0.0f))
        {
            // the edge where it covers no control: the bottom or the top, as near its middle as there is room; where there is
            // none, a bar with less air around its words
            const float mid = (m_safe.x0 + m_safe.x1) / 2.0f;
            for (const bool narrow : {false, true})
            {
                m_barNarrow = narrow;
                box = build(rows);
                const float clear = target * (narrow ? 0.02f : 0.08f);
                bar = bestSpot(box.w(), box.h(), m_safe, target / (narrow ? 12.0f : 5.0f), [&](const PanelRect &r) {
                    return covered(r, m.obstacles, clear) * 1000.0f / target + 2.0f * std::min(r.y0 - m_safe.y0, m_safe.y1 - r.y1) +
                           0.5f * std::fabs((r.x0 + r.x1) / 2.0f - mid);
                });
                if (covered(bar, m.obstacles, 0.0f) <= 0.0f)
                    break;
            }
            m_barPlaced = true;
            m_toolsFor = -1;
        }
        if (!m.busy)
            m_obstacles = m.obstacles;
        addRowItems(items, rows, bar);
    }

    void EditorPanel::moveBar(float x, float y)
    {
        m_barMoved = true;
        bar = keptIn(x, y, bar.w(), bar.h(), m_safe);
        m_toolsFor = -1;
        m_toastFor.clear();
    }

    void EditorPanel::layoutTools(const PanelModel &m)
    {
        const float gap = target * kGap, pad = target * kPad, oneW = std::max(target * 1.3f, textWidth("200 %", target * 0.36f) + gap);
        const float valueW = m.canFade ? std::max(oneW, 2.0f * target + gap) : oneW; // [stories] four buttons in the second line
        const int now = m.fading ? m.selectionOpacity : m.selectionSize, low = m.fading ? 20 : 50, high = m.fading ? 150 : 200;
        PanelItem group = panelIcon(PanelAct::Whole, PanelIcon::Group, target, m.hasGroup);
        group.on = m.whole && m.hasGroup;
        PanelItem value = panelButton(PanelAct::None, std::to_string(now) + " %", oneW);
        PanelItem off = panelIcon(PanelAct::OnOff, m.selectionOff ? PanelIcon::EyeOff : PanelIcon::Eye, target);
        off.on = m.selectionOff;
        const PanelItem minus = panelIcon(PanelAct::SizeDown, PanelIcon::Minus, target, now > low),
                        plus = panelIcon(PanelAct::SizeUp, PanelIcon::Plus, target, now < high),
                        reset = panelIcon(PanelAct::ResetThis, PanelIcon::Reset, target, m.selectionChanged);
        // one line; where that does not fit, two
        Rows shapes[] = {{{minus, value, plus, group, off, reset}}, {{minus, value, plus}, {group, off, reset}}};
        shapes[1][0][1].r.x1 = valueW;
        if (m.canFade)
        {
            PanelItem fade = panelIcon(PanelAct::Fade, PanelIcon::Fade, target);
            fade.on = m.fading;
            shapes[0][0].insert(shapes[0][0].begin() + 3, fade);
            shapes[1][1].insert(shapes[1][1].begin(), fade);
        }
        auto over = [&](const PanelRect &r, float gap) { return overlapArea(r, m.selectionBox.grown(target * gap)) + overlapArea(r, bar.grown(target * gap)); };
        auto shape = [&](int i, PanelRect &box) {
            Rows rows = shapes[i];
            if (i == 1)
                for (size_t k = 0; k < rows[1].size(); ++k) // the second line as wide as the first
                    rows[1][k].r.x1 = (valueW + 2.0f * target - (m.canFade ? gap : 0.0f)) / static_cast<float>(rows[1].size());
            box = layRows(rows, target, gap, pad);
            return rows;
        };
        if (m_toolsFor == m.selection)
        {
            // where they are, while that is still beside the control (the size buttons do not run away from the finger)
            PanelRect box;
            const Rows rows = shape(m_toolsShape, box);
            if (over(m_toolsAt, 0.03f) <= 0.0f && panelGap(m_toolsAt, m.selectionBox) < m_toolsApart + target)
            {
                tools = m_toolsAt;
                return addRowItems(items, rows, tools);
            }
        }
        float least = 0.0f;
        for (int i = 0; i < 2; ++i)
        {
            PanelRect box;
            shape(i, box);
            const float cx = (m.selectionBox.x0 + m.selectionBox.x1) / 2.0f, cy = (m.selectionBox.y0 + m.selectionBox.y1) / 2.0f;
            float cost = 0.0f;
            const PanelRect r = bestSpot(box.w(), box.h(), m_safe, target / 5.0f, [&](const PanelRect &p) {
                return over(p, 0.1f) * 1000.0f / target + 3.0f * covered(p, m.obstacles, 0.0f) / target + std::fabs(panelGap(p, m.selectionBox) - target * 0.35f) +
                       0.25f * std::hypot((p.x0 + p.x1) / 2.0f - cx, (p.y0 + p.y1) / 2.0f - cy);
            }, &cost);
            cost += static_cast<float>(i) * target + (box.w() > m_safe.w() ? 1e6f : 0.0f); // wider than the screen: not that one
            if (i == 0 || cost < least)
            {
                least = cost;
                m_toolsAt = r;
                m_toolsShape = i;
            }
        }
        m_toolsFor = m.selection;
        m_toolsApart = panelGap(m_toolsAt, m.selectionBox);
        tools = m_toolsAt;
        PanelRect box;
        addRowItems(items, shape(m_toolsShape, box), tools);
    }

    void EditorPanel::layoutSheet(const PanelModel &m)
    {
        float t = target;
        for (int attempt = 0;; ++attempt)
        {
            const float size = t * 0.4f, gap = t * kGap, pad = t * 0.2f, maxW = m_safe.w() - 2.0f * pad;
            auto width = [&](const std::string &s) { return textWidth(s, size) + t * 0.6f; };
            Rows rows;
            auto grid = [&](const std::vector<std::vector<PanelItem>> &cells, int columns) {
                for (size_t i = 0; i < cells.size(); ++i)
                {
                    if (i % static_cast<size_t>(columns) == 0)
                        rows.emplace_back();
                    rows.back().insert(rows.back().end(), cells[i].begin(), cells[i].end());
                }
            };
            auto widest = [&](const std::vector<std::string> &words) {
                float w = t;
                for (const std::string &s : words)
                    w = std::max(w, width(s));
                return w;
            };
            switch (m.page)
            {
            case PanelPage::Contexts:
            {
                const float w = std::min(std::max(widest(m.contexts), t * 2.0f), (maxW - 2.0f * gap) / 3.0f);
                std::vector<std::vector<PanelItem>> cells;
                for (size_t i = 0; i < m.contexts.size(); ++i)
                {
                    PanelItem it = panelButton(PanelAct::Context, m.contexts[i], w);
                    it.arg = static_cast<int>(i);
                    it.on = it.arg == m.context;
                    cells.push_back({it});
                }
                grid(cells, 3);
                break;
            }
            case PanelPage::More:
            {
                const std::string words[] = {m.tr("Size"), m.tr("Opacity"), m.tr("Snap to grid"), m.tr("Saved layouts"), m.tr("Undo all changes"),
                                             m.armed == PanelAct::ResetAll ? m.tr("Sure?") : m.tr("Reset all")};
                const float value = std::max(t * 1.3f, textWidth("100 %", size) + gap), steps = value + 2.0f * t + 3.0f * gap;
                float w = std::max(widest({words[0], words[1]}) + steps, widest({words[2], words[3]}) + t * 1.2f);
                w = std::min(std::max(w, widest({words[4], words[5]})), maxW);
                auto stepper = [&](const std::string &label, int v, int low, int high, PanelAct down, PanelAct up) {
                    PanelItem name = panelButton(PanelAct::None, label, w - steps);
                    name.left = true;
                    return std::vector<PanelItem>{name, panelIcon(down, PanelIcon::Minus, t, v > low),
                                                  panelButton(PanelAct::None, std::to_string(v) + " %", value), panelIcon(up, PanelIcon::Plus, t, v < high)};
                };
                PanelItem snap = panelButton(PanelAct::Snap, words[2], w), layouts = panelButton(PanelAct::Layouts, words[3], w),
                          undo = panelButton(PanelAct::UndoAll, words[4], w), reset = panelButton(PanelAct::ResetAll, words[5], w);
                snap.on = m.snap;
                snap.toggle = snap.left = layouts.left = undo.left = reset.left = true;
                layouts.icon = PanelIcon::Right;
                undo.enabled = m.canUndo;
                reset.danger = m.armed == PanelAct::ResetAll;
                // one column where the screen is tall, else two
                const bool two = 2.0f * w + gap <= maxW && 6.0f * (t + gap) + 2.0f * pad > m_safe.h() * 0.5f;
                grid({stepper(words[0], m.size, 70, 140, PanelAct::AllSizeDown, PanelAct::AllSizeUp),
                      stepper(words[1], m.opacity, 30, 100, PanelAct::OpacityDown, PanelAct::OpacityUp), {snap}, {layouts}, {undo}, {reset}},
                     two ? 2 : 1);
                break;
            }
            case PanelPage::Layouts:
            {
                const std::string saveNew = m.tr("Save as new");
                int columns = 4;
                float cell = t * 2.9f;
                for (; columns > 2 && static_cast<float>(columns) * (cell + gap) - gap > maxW; --columns)
                    ;
                cell = std::min(cell, (maxW + gap) / static_cast<float>(columns) - gap);
                const float full = static_cast<float>(columns) * (cell + gap) - gap;
                PanelItem add = panelButton(PanelAct::SaveNew, saveNew, std::min(width(saveNew), full * 0.5f));
                add.enabled = m.slotFree;
                PanelItem title = panelButton(PanelAct::None, m.tr("Saved layouts"), full - t - add.r.x1 - 2.0f * gap);
                title.left = true;
                rows.push_back({panelIcon(PanelAct::Back, PanelIcon::Left, t), title, add});
                std::vector<std::vector<PanelItem>> cells;
                for (const PanelLayout &l : m.layouts)
                {
                    PanelItem it = panelButton(PanelAct::Load, l.name, cell);
                    it.arg = l.index;
                    it.on = l.inUse;
                    it.picked = l.picked;
                    cells.push_back({it});
                }
                grid(cells, columns);
                if (m.slotPicked)
                {
                    const float w = (full - 2.0f * gap) / 3.0f;
                    PanelItem del = panelButton(PanelAct::Delete, m.armed == PanelAct::Delete ? m.tr("Sure?") : m.tr("Delete"), w);
                    del.danger = m.armed == PanelAct::Delete;
                    rows.push_back({panelButton(PanelAct::Save, m.tr("Save"), w), panelButton(PanelAct::Rename, m.tr("Rename"), w), del});
                }
                break;
            }
            case PanelPage::Rename:
            {
                const std::string ok = "OK", cancel = m.tr("Cancel");
                const float okW = std::max(t * 1.2f, width(ok)), cancelW = width(cancel);
                const float full = std::min(std::max(static_cast<float>(m.renameLimit) * size * 0.7f, t * 3.0f) + okW + cancelW + 2.0f * gap, maxW);
                PanelItem name = panelButton(PanelAct::None, "", full - okW - cancelW - 2.0f * gap);
                name.field = true;
                PanelItem okItem = panelButton(PanelAct::RenameOk, ok, okW);
                okItem.primary = true;
                rows.push_back({name, okItem, panelButton(PanelAct::RenameCancel, cancel, cancelW)});
                break;
            }
            default: return;
            }
            const PanelRect box = layRows(rows, t, gap, pad);
            const float above = bar.y0 - m_safe.y0, below = m_safe.y1 - bar.y1, space = target * 0.1f;
            // a very small screen: smaller buttons until the sheet fits (never under 4.5 mm)
            if (box.h() > m_safe.h() && attempt < 6)
            {
                t = std::max(target * 0.65f, std::round(t * 0.9f));
                continue;
            }
            // from the bar towards the side with more room; the name field at the top, clear of the on-screen keyboard
            const float x = (bar.x0 + bar.x1 - box.w()) / 2.0f;
            const float y = m.page == PanelPage::Rename ? m_safe.y0 + pad : above > below ? bar.y0 - space - box.h() : bar.y1 + space;
            sheet = keptIn(x, y, box.w(), box.h(), m_safe);
            addRowItems(items, rows, sheet);
            return;
        }
    }

    PanelRect EditorPanel::spotFor(float w, float h) const
    {
        return bestSpot(w, h, m_safe, target / 5.0f, [&](const PanelRect &r) {
            return (overlapArea(r, bar.grown(target * 0.1f)) + overlapArea(r, tools) + overlapArea(r, sheet) + overlapArea(r, toast.grown(target * 0.1f)) + covered(r, m_obstacles, 0.0f)) * 100.0f / target +
                   panelGap(r, bar) + 0.3f * std::fabs((r.x0 + r.x1 - bar.x0 - bar.x1) / 2.0f);
        });
    }

    int EditorPanel::hit(float x, float y) const
    {
        for (size_t i = items.size(); i-- > 0;)
            if ((i >= sheetFrom || !sheet.contains(x, y)) && items[i].act != PanelAct::None && items[i].act != PanelAct::Grip && items[i].enabled && items[i].r.contains(x, y))
                return static_cast<int>(i);
        return -1;
    }
}
