// See sa_keymap_view.h.
#include "game/sa_keymap_view.h"

#include "game/sa_keymap.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "game/sa_padchord.h"
#include "ui/menu_touch.h"
#include "ui/overlay_exit.h"
#include "ui/pad_nav.h"
#include "ui/prompts.h"
#include "ui/settings_menu.h"
#include "ui/theme.h"
#include "util/str.h"

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace gtasa::keymap::view
{
    namespace
    {
        namespace tm = ui::touchmenu;
        namespace th = ui::theme;

        std::atomic<bool> g_open{false};
        bool g_fromMenu = false; // opened from F2: closing goes back there
        bool g_list = false;     // the list instead of the picture
        int g_sel = platform::KEY_F9; // the selected key (a platform::Key)
        int g_row = 0;           // list view: the selected row
        float g_scroll = 0.0f;   // list view: pixels scrolled
        Snapshot g_snap;
        double g_snapAt = -10.0;

        // the control channel's requests, taken by the next frame
        std::atomic<int> g_cmdOpen{0}, g_cmdView{0}, g_cmdSel{0}; // open: 1 open 2 close; view: 1 picture 2 list; sel: a key
        std::mutex g_stateMu;
        std::string g_state = "closed";

        // ---- colours: one per owner ----
        ImU32 ownerColor(Owner o)
        {
            switch (o)
            {
            case Owner::Game: return th::rgba(59, 130, 196);
            case Owner::Menu: return th::rgba(224, 136, 58);
            case Owner::Tool: return th::rgba(47, 174, 155);
            case Owner::Mod: return th::rgba(155, 107, 209);
            case Owner::Free: break;
            }
            return th::palette().control;
        }

        const KeyInfo *infoOf(int key)
        {
            for (const KeyInfo &k : g_snap.keys)
                if (k.key == key)
                    return &k;
            return nullptr;
        }
        bool chordOnly(const KeyInfo &k) // the tint comes from a chord tool alone: a plain press reaches nobody
        {
            // [sa] the drawing follows the mode in force: in Chord mode every tool key is a chord (F3 / F4 as F8 / F12), whatever a use says
            const bool chordMode = g_snap.in.mode == ToolMode::Chord;
            for (const Use &u : k.uses)
                if (!(u.owner == Owner::Tool && (u.chord || chordMode)))
                    return false;
            return !k.uses.empty();
        }
        bool hasMod(const KeyInfo &k)
        {
            for (const Use &u : k.uses)
                if (u.owner == Owner::Mod)
                    return true;
            return false;
        }

        // ---- the list view's rows: grouped by owner, one per use ----
        struct ListRow
        {
            bool heading = false;
            Owner owner = Owner::Free;
            int key = 0;
            std::string title, text, tag;
        };
        std::vector<ListRow> ownerRows()
        {
            std::vector<ListRow> rows;
            for (Owner o : {Owner::Menu, Owner::Tool, Owner::Game, Owner::Mod})
            {
                std::vector<ListRow> part;
                for (const KeyInfo &k : g_snap.keys)
                    for (const Use &u : k.uses)
                    {
                        if (u.owner != o || u.modifier)
                            continue;
                        ListRow r;
                        r.owner = o;
                        r.key = k.key;
                        r.title = keyLabel(k.key);
                        if (o == Owner::Tool && u.chord)
                            r.title = g_snap.in.chord + "+" + r.title;
                        r.text = o == Owner::Mod ? u.mod + "  -  " + sa_util::leafName(u.file) : u.what;
                        r.tag = k.clash && o == Owner::Mod ? "clash" : o == Owner::Mod ? (u.exact ? "seen" : "guess") : "";
                        part.push_back(std::move(r));
                    }
                if (part.empty())
                    continue;
                ListRow h;
                h.heading = true;
                h.owner = o;
                h.title = ownerTitle(o);
                rows.push_back(std::move(h));
                for (ListRow &r : part)
                    rows.push_back(std::move(r));
            }
            return rows;
        }
        std::string freeKeysText()
        {
            std::string s;
            for (const Cell &c : pictureLayout())
            {
                if (c.key >= platform::KEY_MOUSE_LEFT)
                    continue;
                const KeyInfo *k = infoOf(c.key);
                if (!k || k->uses.empty())
                    s += (s.empty() ? "" : "  ") + keyLabel(c.key);
            }
            return s;
        }

        // ---- input ----
        struct Rep
        {
            bool prev = false;
            double next = 0.0;
        };
        bool repeat(Rep &r, bool now, double t)
        {
            bool fire = false;
            if (now && !r.prev)
                fire = true, r.next = t + 0.38;
            else if (now && t >= r.next)
                fire = true, r.next = t + 0.075;
            r.prev = now;
            return fire;
        }

        void reloadOwners(bool force)
        {
            const double t = ImGui::GetTime();
            if (!force && t - g_snapAt < 0.5)
                return;
            g_snapAt = t;
            g_snap = currentOwners(false);
        }

        void publishState(const std::string &s)
        {
            std::lock_guard<std::mutex> l(g_stateMu);
            g_state = s;
        }

        int rowCount(const std::vector<ListRow> &rows)
        {
            return static_cast<int>(rows.size());
        }
        // the next selectable row from `i` in direction `dir` (headings are skipped); i itself when there is none
        int stepRow(const std::vector<ListRow> &rows, int i, int dir)
        {
            for (int j = i + dir; j >= 0 && j < rowCount(rows); j += dir)
                if (!rows[static_cast<size_t>(j)].heading)
                    return j;
            return i;
        }
        int firstRow(const std::vector<ListRow> &rows)
        {
            return stepRow(rows, -1, 1) == -1 ? 0 : stepRow(rows, -1, 1);
        }
        int rowOfKey(const std::vector<ListRow> &rows, int key)
        {
            for (int j = 0; j < rowCount(rows); ++j)
                if (!rows[static_cast<size_t>(j)].heading && rows[static_cast<size_t>(j)].key == key)
                    return j;
            return -1;
        }

        void drawLegend(ImDrawList *dl, float x, float y, float maxX, float fs, float &usedH) // dl null: measure only
        {
            const th::Palette &P = th::palette();
            struct Item
            {
                const char *label;
                Owner o;
                int style; // 0 solid, 1 chord (faint with a border), 2 free, 3 clash (red border)
            };
            const Item items[] = {{"Game control", Owner::Game, 0}, {"Port menu", Owner::Menu, 0}, {"Port tool", Owner::Tool, 0},
                                  {"Tool chord", Owner::Tool, 1}, {"Mod key", Owner::Mod, 0},       {"Free", Owner::Free, 2},
                                  {"Clash", Owner::Free, 3}};
            const float sq = fs * 0.95f, gap = fs * 0.5f;
            float cx = x, cy = y;
            for (const Item &it : items)
            {
                const float w = sq + gap * 0.5f + th::font()->CalcTextSizeA(fs, 1e9f, 0.0f, it.label).x;
                if (cx + w > maxX && cx > x)
                    cx = x, cy += sq + gap * 0.6f;
                const ImVec2 a(cx, cy), b(cx + sq, cy + sq);
                if (!dl)
                {
                    cx += w + gap;
                    continue;
                }
                if (it.style == 1)
                {
                    dl->AddRectFilled(a, b, th::withAlpha(ownerColor(it.o), 0.30f), 3.0f);
                    dl->AddRect(a, b, ownerColor(it.o), 3.0f, 0, 2.0f);
                }
                else if (it.style == 3)
                {
                    dl->AddRectFilled(a, b, P.control, 3.0f);
                    dl->AddRect(a, b, P.red, 3.0f, 0, 2.0f);
                }
                else
                    dl->AddRectFilled(a, b, it.style == 2 ? P.control : th::withAlpha(ownerColor(it.o), 0.85f), 3.0f);
                if (it.style == 2)
                    dl->AddRect(a, b, P.controlLine, 3.0f);
                dl->AddText(th::font(), fs, ImVec2(cx + sq + gap * 0.5f, cy), P.dim, it.label);
                cx += w + gap;
            }
            usedH = (cy - y) + sq;
        }

        std::string toolKeysLine()
        {
            const Inputs &in = g_snap.in;
            switch (in.mode)
            {
            case ToolMode::Chord: return "Tool keys: chord, " + in.chord + " + the tool's key";
            case ToolMode::Off: return "Tool keys: off (the menu's Tools page only)";
            case ToolMode::Plain: break;
            }
            return "Tool keys: plain F-keys";
        }

        // "Pad: hold View, press Menu opens the menu" ("" with the chord off)
        std::string padChordLine()
        {
            const std::string t = gtasa::padchord::chordText();
            return t.empty() ? std::string() : "Pad: " + t + " opens the menu";
        }

        tm::Gesture g_gesture;
        void closeNow()
        {
            if (!g_open.load())
                return;
            g_open = false;
            ui::overlay::closed();
            if (g_fromMenu)
                ui::openSettingsMenu("Keyboard & mouse");
            g_fromMenu = false;
            publishState("closed");
        }
    } // namespace

    bool pageIsOpen() { return g_open.load(); }

    void showPage(bool fromSettingsMenu)
    {
        if (!pageOn())
            return;
        if (fromSettingsMenu)
            ui::closeSettingsMenu();
        g_fromMenu = fromSettingsMenu;
        g_open = true;
    }
    void closePage() { g_cmdOpen = 2; }

    std::string command(const std::string &verb, const std::string &rest)
    {
        if (verb == "open")
            return g_cmdOpen = 1, "ok";
        if (verb == "close")
            return g_cmdOpen = 2, "ok";
        if (verb == "view")
        {
            if (rest != "picture" && rest != "list")
                return "error usage: keymap view picture|list";
            return g_cmdView = rest == "list" ? 2 : 1, "ok";
        }
        if (verb == "select")
        {
            for (const Cell &c : pictureLayout())
                if (sa_util::lower(keyLabel(c.key)) == sa_util::lower(sa_util::trim(rest)) || sa_util::lower(c.label) == sa_util::lower(sa_util::trim(rest)))
                    return g_cmdSel = c.key, "ok";
            return "error unknown key: " + rest;
        }
        std::lock_guard<std::mutex> l(g_stateMu);
        return "ok " + g_state;
    }

    void registerSettings()
    {
        if (!pageOn())
            return;
        settings::Spec s;
        s.key = "controls.keymap_page";
        s.page = "Keyboard & mouse";
        s.section = "Menus";
        s.label = "Keyboard map";
        s.help = "See what every key does, including mod keys.";
        s.type = settings::Type::Action;
        s.button = "Show";
        s.onChange = [](int) { showPage(true); };
        settings::add(s);
    }

    void draw()
    {
        if (!pageOn())
            return;
        static bool declared = false;
        if (!declared)
        {
            declared = true;
            ui::overlay::declare({"keymap", [] { return g_open.load(); }, [] { g_cmdOpen = 1; }, [] { g_cmdOpen = 2; }, nullptr});
        }
        // requests of the control channel
        if (const int c = g_cmdOpen.exchange(0))
        {
            if (c == 1 && !g_open.load())
                g_fromMenu = false, g_open = true;
            else if (c == 2)
                closeNow();
        }
        static bool wasOpen = false;
        const bool isUp = g_open.load();
        if (isUp && !wasOpen)
        {
            ui::overlay::swallow(); // the press that opened it is not its close
            g_gesture.reset();
            reloadOwners(true);
        }
        wasOpen = isUp;
        if (!isUp || ui::settingsMenuOpen())
            return;
        reloadOwners(false);
        if (const int v = g_cmdView.exchange(0))
            g_list = v == 2;
        if (const int k = g_cmdSel.exchange(0))
            g_sel = k;
        if (ui::overlay::keys().any())
        {
            closeNow();
            wasOpen = false;
            return;
        }

        const th::Metrics &M = th::metrics();
        const th::Palette &P = th::palette();
        const bool touchy = tm::touchMode();
        const float fs = M.small, body = M.body;
        const float lineH = th::lineAdvance(fs);
        const float margin = std::max(8.0f, fs * 0.6f);
        const float topInset = tm::topInset();
        float px0 = M.x0 + margin, px1 = M.x1 - margin;
        const float py0 = M.y0 + margin + topInset, py1 = M.y1 - margin;
        if (g_list)
        {
            const float w = std::min(px1 - px0, 64.0f * fs);
            px0 = (px0 + px1 - w) * 0.5f, px1 = px0 + w;
        }
        const float pad = fs * 0.7f;
        const float ix0 = px0 + pad, ix1 = px1 - pad; // the content's edges

        // the picture needs keys big enough to read: else the list
        const float headH = std::max(body * 2.0f, touchy ? tm::targetSize() + 4.0f : 0.0f);
        const float statusH = std::max(lineH * 1.3f, touchy ? tm::targetSize() : 0.0f);
        const std::string padLine = padChordLine(); // [sa] the pad's menu chord, under the tool keys line
        const float padLineH = padLine.empty() ? 0.0f : lineH * 1.15f;
        const float footH = lineH * 1.6f;
        float legendH = 0.0f;
        drawLegend(nullptr, ix0, 0.0f, ix1, fs, legendH); // measured the way it is drawn
        const float detailH = lineH * 6.4f;
        const float pictureH = (py1 - py0) - pad * 2 - headH - statusH - padLineH - legendH - footH - detailH - fs * 1.2f;
        const float unit = std::min((ix1 - ix0) / layoutWidth(), pictureH / layoutHeight());
        const bool pictureFits = unit >= fs * 1.55f;
        const bool listNow = g_list || !pictureFits;

        // ---- input: this frame's moves ----
        const bool hidden = ps2control::hiddenMode();
        const double now = ImGui::GetTime();
        static Rep rl, rr, ru, rd, rpu, rpd;
        auto held = [&](int key) { return !hidden && platform::keyDown(key); };
        // [sa] the shared pad map (ui/pad_nav.h): D-pad or left stick move from key to key, L1 / R1 / L2 / R2 page the list, Square switches
        // picture and list; ui.pad_nav off: the page's own pad reading
        const bool pn = ui::padnav::navOn();
        ui::padnav::Tracker &pt = ui::padnav::tracker();
        const bool pad_ok = !hidden && platform::gamepadConnected() && !pn;
        const float sx = pad_ok ? platform::gamepadAxis(platform::AXIS_LEFT_X) : 0.0f, sy = pad_ok ? platform::gamepadAxis(platform::AXIS_LEFT_Y) : 0.0f;
        auto inj = [&](int key) { return ps2control::keyPressed(key); };
        const bool goL = repeat(rl, held(platform::KEY_LEFT) || (pad_ok && (platform::gamepadButton(platform::GAMEPAD_DPAD_LEFT) || sx < -0.6f)), now) || inj(platform::KEY_LEFT) || (pn && pt.repeat(ui::padnav::Left));
        const bool goR = repeat(rr, held(platform::KEY_RIGHT) || (pad_ok && (platform::gamepadButton(platform::GAMEPAD_DPAD_RIGHT) || sx > 0.6f)), now) || inj(platform::KEY_RIGHT) || (pn && pt.repeat(ui::padnav::Right));
        const bool goU = repeat(ru, held(platform::KEY_UP) || (pad_ok && (platform::gamepadButton(platform::GAMEPAD_DPAD_UP) || sy < -0.6f)), now) || inj(platform::KEY_UP) || (pn && pt.repeat(ui::padnav::Up));
        const bool goD = repeat(rd, held(platform::KEY_DOWN) || (pad_ok && (platform::gamepadButton(platform::GAMEPAD_DPAD_DOWN) || sy > 0.6f)), now) || inj(platform::KEY_DOWN) || (pn && pt.repeat(ui::padnav::Down));
        const bool pgU = repeat(rpu, held(platform::KEY_PAGE_UP) || (pad_ok && platform::gamepadButton(platform::GAMEPAD_LEFT_SHOULDER)), now) || inj(platform::KEY_PAGE_UP) ||
                         (pn && (pt.edge(ui::padnav::TabPrev) || pt.edge(ui::padnav::PagePrev)));
        const bool pgD = repeat(rpd, held(platform::KEY_PAGE_DOWN) || (pad_ok && platform::gamepadButton(platform::GAMEPAD_RIGHT_SHOULDER)), now) || inj(platform::KEY_PAGE_DOWN) ||
                         (pn && (pt.edge(ui::padnav::TabNext) || pt.edge(ui::padnav::PageNext)));
        static bool prevWest = false;
        const bool west = !hidden && platform::gamepadConnected() && !pn && platform::gamepadButton(platform::GAMEPAD_WEST);
        const bool toggle = (west && !prevWest) || (!hidden && platform::keyPressed(platform::KEY_TAB)) || inj(platform::KEY_TAB) || (pn && pt.edge(ui::padnav::Alt));
        prevWest = west;

        tm::Gesture &gesture = g_gesture;
        tm::feed(gesture, tm::pointer());
        const tm::Pointer ptr = tm::pointer();

        // ---- the window ----
        ImGui::SetNextWindowPos(ImVec2(px0, py0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(px1 - px0, py1 - py0), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::ColorConvertU32ToFloat4(th::withAlpha(P.panel, 0.96f)));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(P.controlLine));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        if (ImGui::Begin("##keymap", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                             ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoNav))
        {
            ImDrawList *dl = ImGui::GetWindowDrawList();
            float y = py0 + pad;

            // header: the title, the page's own close button
            tm::Rect backR, closeR;
            tm::headerButtons(px0, py0 + pad * 0.5f, px1, headH, false, P.accent, backR, closeR);
            th::bold(dl, body, ix0, py0 + pad + (headH - body) * 0.5f - pad * 0.5f, P.accent, "KEYBOARD MAP");
            if (gesture.tapped() && closeR.contains(gesture.downX(), gesture.downY()))
            {
                closeNow();
                wasOpen = false;
                ImGui::End();
                ImGui::PopStyleVar(3);
                ImGui::PopStyleColor(2);
                return;
            }
            y += headH;

            // status: the tool keys mode, and the picture / list switch
            const char *switchLabel = listNow ? "Picture" : "List";
            const float swW = th::font()->CalcTextSizeA(fs, 1e9f, 0.0f, "Picture").x + fs * 1.6f;
            tm::Rect sw{ix1 - swW, y, ix1, y + statusH};
            const bool canSwitch = pictureFits || !listNow;
            th::text(dl, fs, ix0, y + (statusH - fs) * 0.5f, ix1 - swW - fs * 0.5f, P.dim, toolKeysLine());
            if (canSwitch)
            {
                dl->AddRectFilled(ImVec2(sw.x0, sw.y0), ImVec2(sw.x1, sw.y1), th::withAlpha(P.accent, 0.25f), 4.0f);
                dl->AddRect(ImVec2(sw.x0, sw.y0), ImVec2(sw.x1, sw.y1), th::withAlpha(P.accent, 0.7f), 4.0f);
                dl->AddText(th::font(), fs, ImVec2(sw.x0 + (swW - th::font()->CalcTextSizeA(fs, 1e9f, 0.0f, switchLabel).x) * 0.5f, y + (statusH - fs) * 0.5f),
                            P.text, switchLabel);
            }
            const bool tapSwitch = canSwitch && gesture.tapped() && sw.contains(gesture.downX(), gesture.downY());
            y += statusH;
            if (padLineH > 0.0f) // [sa] the pad's chord is not a key: it has its own line
            {
                th::text(dl, fs, ix0, y + (padLineH - fs) * 0.5f - fs * 0.15f, ix1, P.dim, padLine);
                y += padLineH;
            }

            // ---- legend ----
            float used = 0.0f;
            drawLegend(dl, ix0, y + fs * 0.2f, ix1, fs, used);
            y += legendH + fs * 0.6f;

            const float detailY = py1 - pad - footH - detailH;
            std::vector<ListRow> rows;
            if (listNow)
            {
                rows = ownerRows();
                if (g_row < 0 || g_row >= rowCount(rows) || rows[static_cast<size_t>(g_row)].heading)
                    g_row = std::max(0, rowOfKey(rows, g_sel) >= 0 ? rowOfKey(rows, g_sel) : firstRow(rows));
            }
            if (toggle || tapSwitch)
            {
                if (canSwitch)
                {
                    g_list = !listNow;
                    if (g_list)
                    {
                        rows = ownerRows();
                        const int r = rowOfKey(rows, g_sel);
                        g_row = r >= 0 ? r : firstRow(rows);
                    }
                    g_scroll = 0.0f;
                }
            }

            if (!listNow)
            {
                // ---- the picture ----
                const float gw = unit * layoutWidth();
                const float ox = ix0 + (ix1 - ix0 - gw) * 0.5f, oy = y + (detailY - y - unit * layoutHeight() - fs) * 0.5f;
                const float gap = std::max(2.0f, unit * 0.07f);
                if (goL || goR || goU || goD)
                    g_sel = neighbour(g_sel, goL ? Dir::Left : goR ? Dir::Right : goU ? Dir::Up : Dir::Down);
                for (const Cell &c : pictureLayout())
                {
                    const float x0 = ox + c.x * unit, y0 = oy + c.y * unit, x1 = x0 + c.w * unit - gap, y1 = y0 + c.h * unit - gap;
                    const KeyInfo *k = infoOf(c.key);
                    const Owner o = k ? k->tint : Owner::Free;
                    const bool chordy = k && chordOnly(*k);
                    const ImVec2 a(x0, y0), b(x1, y1);
                    if (o == Owner::Free)
                        dl->AddRectFilled(a, b, P.control, 4.0f);
                    else
                        dl->AddRectFilled(a, b, th::withAlpha(ownerColor(o), chordy ? 0.30f : 0.85f), 4.0f);
                    if (chordy)
                        dl->AddRect(a, b, ownerColor(o), 4.0f, 0, 2.0f);
                    else if (o == Owner::Free)
                        dl->AddRect(a, b, P.controlLine, 4.0f);
                    if (k && k->clash)
                        dl->AddRect(a, b, P.red, 4.0f, 0, 2.5f);
                    if (k && hasMod(*k) && o != Owner::Mod) // a mod uses it too: a purple corner
                    {
                        const float d = std::min(unit * 0.32f, fs * 0.7f);
                        dl->AddTriangleFilled(ImVec2(x1 - d, y0), ImVec2(x1, y0), ImVec2(x1, y0 + d), ownerColor(Owner::Mod));
                    }
                    if (c.key == g_sel)
                        dl->AddRect(ImVec2(x0 - 1, y0 - 1), ImVec2(x1 + 1, y1 + 1), P.textSel, 4.0f, 0, 2.5f);
                    // the label: the size that fits the key
                    const float lfs = std::min(fs, unit * 0.40f);
                    const ImVec2 ts = th::font()->CalcTextSizeA(lfs, 1e9f, 0.0f, c.label);
                    const float shown = std::min(ts.x, x1 - x0 - 2.0f);
                    const float lsz = ts.x > x1 - x0 - 2.0f ? lfs * (x1 - x0 - 2.0f) / ts.x : lfs;
                    dl->AddText(th::font(), lsz, ImVec2(x0 + (x1 - x0 - shown) * 0.5f, y0 + (y1 - y0 - lsz) * 0.5f), P.text, c.label);
                    if (gesture.tapped() && gesture.downX() >= x0 && gesture.downX() < x1 && gesture.downY() >= y0 && gesture.downY() < y1)
                        g_sel = c.key;
                }
                // a used key the picture has no cell for (a rare binding): named once
                std::string extra;
                for (const KeyInfo &k : g_snap.keys)
                    if (!cellOf(k.key))
                        extra += (extra.empty() ? "" : "  ") + keyLabel(k.key);
                if (!extra.empty())
                    th::text(dl, fs, ix0, detailY - lineH * 1.1f, ix1, P.dim, "Also bound: " + extra);
            }
            else
            {
                // ---- the list ----
                const float areaY0 = y, areaY1 = detailY - fs * 0.4f;
                const bool wide = (ix1 - ix0) >= fs * 34.0f;
                const float rowH = wide ? lineH * 1.5f : lineH * 2.4f, headRowH = lineH * 1.5f;
                const float tapH = touchy ? std::max(rowH, tm::targetSize()) : rowH;
                const std::string freeText = freeKeysText();
                float total = 0.0f;
                std::vector<float> ys;
                for (const ListRow &r : rows)
                    ys.push_back(total), total += r.heading ? headRowH : tapH;
                const float freeY = total + fs * 0.4f;
                const float freeBoxH = freeText.empty() ? 0.0f : lineH * 3.2f;
                total += fs * 0.4f + freeBoxH;
                const float viewH = areaY1 - areaY0;
                // moves
                int move = (goD ? 1 : 0) - (goU ? 1 : 0);
                if (move)
                    g_row = stepRow(rows, g_row, move);
                if (pgD || pgU)
                    for (int i = 0; i < 5; ++i)
                        g_row = stepRow(rows, g_row, pgD ? 1 : -1);
                if (!rows.empty())
                {
                    g_sel = rows[static_cast<size_t>(g_row)].key;
                    const float top = ys[static_cast<size_t>(g_row)], bot = top + tapH;
                    if (move || pgD || pgU)
                    {
                        if (top < g_scroll)
                            g_scroll = rows[static_cast<size_t>(g_row)].heading ? top : std::max(0.0f, top - headRowH);
                        if (bot > g_scroll + viewH)
                            g_scroll = bot - viewH;
                    }
                }
                if (gesture.dragging() || gesture.flinging())
                    g_scroll += gesture.takePixels();
                if (ptr.wheel != 0.0f)
                    g_scroll -= ptr.wheel * tapH * 2.0f;
                g_scroll = std::clamp(g_scroll, 0.0f, std::max(0.0f, total - viewH));
                dl->PushClipRect(ImVec2(ix0, areaY0), ImVec2(ix1, areaY1), true);
                for (size_t i = 0; i < rows.size(); ++i)
                {
                    const ListRow &r = rows[i];
                    const float y0 = areaY0 + ys[i] - g_scroll, h = r.heading ? headRowH : tapH;
                    if (y0 + h < areaY0 || y0 > areaY1)
                        continue;
                    if (r.heading)
                    {
                        dl->AddRectFilled(ImVec2(ix0, y0 + h * 0.2f), ImVec2(ix0 + fs * 0.35f, y0 + h * 0.85f), ownerColor(r.owner), 2.0f);
                        th::bold(dl, fs, ix0 + fs * 0.8f, y0 + (h - fs) * 0.5f, P.text, r.title.c_str());
                        continue;
                    }
                    const bool sel = static_cast<int>(i) == g_row;
                    if (sel)
                        dl->AddRectFilled(ImVec2(ix0, y0), ImVec2(ix1, y0 + h), th::withAlpha(P.accent, 0.22f), 4.0f);
                    dl->AddRectFilled(ImVec2(ix0 + 1, y0 + 2), ImVec2(ix0 + 4, y0 + h - 2), ownerColor(r.owner));
                    const float tx = ix0 + fs * 0.8f;
                    if (wide)
                    {
                        const float nameW = fs * 9.5f, tagW = r.tag.empty() ? 0.0f : fs * 4.5f;
                        th::text(dl, fs, tx, y0 + (h - fs) * 0.5f, tx + nameW - fs * 0.4f, P.text, r.title);
                        th::text(dl, fs, tx + nameW, y0 + (h - fs) * 0.5f, ix1 - tagW - fs * 0.4f, P.dim, r.text);
                        if (!r.tag.empty())
                            th::text(dl, fs, ix1 - tagW, y0 + (h - fs) * 0.5f, ix1 - fs * 0.3f, r.tag == "clash" ? P.red : P.faint, r.tag);
                    }
                    else
                    {
                        th::text(dl, fs, tx, y0 + lineH * 0.15f, ix1 - fs * 5.0f, P.text, r.title);
                        if (!r.tag.empty())
                            th::text(dl, fs, ix1 - fs * 4.6f, y0 + lineH * 0.15f, ix1 - fs * 0.3f, r.tag == "clash" ? P.red : P.faint, r.tag, 1.0f);
                        th::text(dl, fs, tx, y0 + lineH * 1.2f, ix1 - fs * 0.3f, P.dim, r.text);
                    }
                    if (gesture.tapped() && gesture.downX() >= ix0 && gesture.downX() < ix1 && gesture.downY() >= std::max(y0, areaY0) &&
                        gesture.downY() < std::min(y0 + h, areaY1))
                        g_row = static_cast<int>(i), g_sel = r.key;
                }
                if (!freeText.empty())
                {
                    const float y0 = areaY0 + freeY - g_scroll;
                    if (y0 + freeBoxH > areaY0 && y0 < areaY1)
                    {
                        dl->AddRectFilled(ImVec2(ix0, y0 + 2), ImVec2(ix0 + fs * 0.35f, y0 + freeBoxH - 2), P.controlLine, 2.0f);
                        th::wrapped(dl, fs, ix0 + fs * 0.8f, y0, ix1, y0 + freeBoxH, P.dim, "Free keys (mods may use them): " + freeText);
                    }
                }
                dl->PopClipRect();
            }

            // ---- the selected key ----
            {
                dl->AddLine(ImVec2(ix0, detailY - fs * 0.3f), ImVec2(ix1, detailY - fs * 0.3f), P.separator);
                KeyInfo none;
                none.key = g_sel;
                const KeyInfo *k = infoOf(g_sel);
                const std::string text = detailText(k ? *k : none, g_snap.in, [](int key) { return keyLabel(key); });
                const size_t nl = text.find('\n');
                const std::string head = text.substr(0, nl), rest = nl == std::string::npos ? std::string() : text.substr(nl + 1);
                const ImU32 tint = k ? ownerColor(k->tint) : th::palette().controlLine;
                dl->AddRectFilled(ImVec2(ix0, detailY), ImVec2(ix0 + fs * 0.35f, detailY + detailH - fs * 0.4f), tint, 2.0f);
                th::bold(dl, fs, ix0 + fs * 0.8f, detailY, P.text, th::ellipsize(head, fs, ix1 - ix0 - fs).c_str());
                if (!rest.empty())
                    th::wrapped(dl, fs, ix0 + fs * 0.8f, detailY + lineH * 1.2f, ix1, detailY + detailH, P.dim, rest);
            }

            // ---- footer: the buttons of the device in use ----
            {
                using ui::prompts::Act;
                using ui::prompts::Hint;
                std::vector<Hint> hints;
                hints.push_back({Act::Text, "move", "Arrows", "D-pad: move", ""});
                hints.push_back({Act::Square, canSwitch ? (listNow ? "picture" : "list") : "", "Tab", "", ""});
                hints.push_back({Act::Back, "close", "Esc", "", ""});
                if (!canSwitch)
                    hints.erase(hints.begin() + 1);
                const std::vector<ui::prompts::Item> its = ui::prompts::items(hints);
                ui::prompts::draw(dl, ix0, py1 - pad - footH * 0.5f, ix1, fs, its, P.dim, 1);
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);

        // the state for `keymap state`
        {
            const KeyInfo *k = infoOf(g_sel);
            publishState(std::string("open=1 view=") + (listNow ? "list" : "picture") + " fits=" + (pictureFits ? "1" : "0") + " sel=" + keyLabel(g_sel) +
                     " owner=" + (k ? ownerName(k->tint) : "free") + " unit=" + std::to_string(static_cast<int>(unit)) +
                     " keys=" + std::to_string(g_snap.keys.size()) + " mode=" + toolModeName(g_snap.in.mode));
        }
    }
}
