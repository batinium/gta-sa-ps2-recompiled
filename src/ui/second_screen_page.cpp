// See second_screen_page.h.
#include "ui/second_screen_page.h"

#include "core/capture/record_second.h"
#include "core/input/tool_keys.h"
#include "platform/platform.h"
#include "platform/second_screen.h"
#include "render/gs_hud_second.h"
#include "render/presenter.h"
#include "render/second_screen.h"
#include "rhi/rhi.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "ui/menu_touch.h"
#include "ui/overlay_exit.h"
#include "ui/page_icons.h"
#include "ui/stats_bar.h"
#include "ui/settings_menu.h"
#include "ui/theme.h"
#include "ui/theme_size.h"
#include "util/env.h"
#include "util/settings_rows.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

namespace ui::secondpage
{
    namespace
    {
        namespace ps = platform::second;
        namespace th = ui::theme;
        namespace tm = ui::touchmenu;
        constexpr int kMaxParts = gs_hud_second::kParts - 1;

        enum Mode
        {
            Auto = 0, // menus and HUD, on a handheld's own second screen only (not on a TV or a monitor)
            Off = 1,
            Menus = 2,
            MenusHud = 3,
        };
        std::atomic<int> g_mode{Auto};

        // main thread
        Game g_game;
        int g_layout = LargeMain;
        bool g_swap = false;
        uint32_t g_partsOn = 0;            // the switches
        std::vector<bool> g_buttonsOn;

        std::atomic<uint32_t> g_there{0}; // the parts on the second screen

        // ---- the test display (SA_SECOND_SCREEN, `screen2 plug`) -----------------------------------------------------
        ps::Display g_test;
        std::atomic<bool> g_testPlugged{false};
        std::atomic<bool> g_testShown{false}; // its "window" was asked for
        std::mutex g_testMutex;

        void testShow(bool on)
        {
            ps::Display d;
            {
                std::lock_guard<std::mutex> lock(g_testMutex);
                d = g_test;
            }
            g_testShown = on;
            if (on && g_testPlugged.load())
                ps::surfaceReady(nullptr, d.width, d.height, d.dpi);
            else if (!on)
                ps::surfaceGone(0); // the main thread itself asks: it lets go at the next frame
        }

        bool plugTest(const std::string &spec)
        {
            int w = 0, h = 0;
            float dpi = 320.0f;
            if (std::sscanf(spec.c_str(), "%dx%d@%f", &w, &h, &dpi) < 2 || w < 64 || h < 64 || w > 8192 || h > 8192)
                return false;
            ps::Display d;
            d.present = true;
            d.builtIn = spec.find(" tv") == std::string::npos; // "... tv": a big display, which Auto leaves alone
            d.width = w, d.height = h, d.dpi = dpi;
            {
                std::lock_guard<std::mutex> lock(g_testMutex);
                g_test = d;
            }
            g_testPlugged = true;
            ps::setHost({&testShow, nullptr});
            ps::setDisplay(d);
            if (g_testShown.load()) // plugged in again while wanted: its surface comes back at once, as Android's does
                ps::surfaceReady(nullptr, w, h, dpi);
            return true;
        }

        void unplugTest() // from another thread than the main one, as Android's UI thread does
        {
            g_testPlugged = false;
            ps::setDisplay({});
            ps::surfaceGone(500);
        }

        // ---- the main thread ----------------------------------------------------------------------------------------
        bool g_live = false; // a display is there, or was at the last frame
        uint32_t g_lostSeen = 0;
        int g_retries = 0;
        double g_lostAt = 0.0;
        Group g_groups[kMaxGroups];
        Rect g_boxes[kMaxParts]; // of the parts there, as the game gave them
        Plan g_plan;
        std::vector<int> g_shownButtons; // the plan's buttons, by their number in the game's list
        const char *g_pressed = nullptr;  // the button under the finger, by its key
        std::string g_note = "off";
        bool g_stripOn = false; // display.second_show_fps
        bool g_menu = false;       // the frame's page was laid out for an open menu
        uint32_t g_drawn = 0;      // the HUD parts that were in the picture when it opened (gs_hud_second::partsDrawn)
        double g_waitUntil = 0.0;  // it closed: they are waited for until then at most
        uint32_t g_testHidden = 0; // `screen2 hide`: parts as if the game did not draw them now

        // a screen that is drawn there; the others stay on the main one
        bool menuOpen()
        {
            for (const ui::overlay::Info &i : ui::overlay::all())
                for (const char *id : g_game.overlays)
                    if (i.id == id && i.isOpen && i.isOpen())
                        return true;
            return false;
        }

        void openOverlay(const char *id)
        {
            for (const ui::overlay::Info &i : ui::overlay::all())
                if (i.id == id && i.open)
                    i.open();
        }

        bool hudMode() // the settings put parts of the HUD there
        {
            const int mode = g_mode.load(std::memory_order_relaxed);
            return (mode == MenusHud || mode == Auto) && g_layout != ButtonsOnly && g_partsOn;
        }

        void setThere(uint32_t parts)
        {
            if (g_there.load(std::memory_order_relaxed) == parts)
                return;
            g_there.store(parts, std::memory_order_relaxed);
            gs_hud_second::setOn(parts != 0);
            if (g_game.taken)
                g_game.taken(parts);
        }

        // The ground the HUD parts stand on: light enough for the darkest of them (the money's green) and dark enough for the white ones; the
        // games' own black outlines show on it. Only while the game draws a HUD: none in a film or under the pause menu.
        void drawPanels(rhi::Texture &target)
        {
            static double seen = -1.0;
            const double now = ImGui::GetTime();
            if (gs_hud_second::available())
                seen = now;
            else if (now - seen > 0.3) // a frame without one does not blink
                return;
            const float w = static_cast<float>(target.desc().width), h = static_cast<float>(target.desc().height), round = gapOf(w, h) * 0.9f;
            ImDrawList list(ImGui::GetDrawListSharedData());
            list._ResetForNewFrame();
            list.PushTexture(ImGui::GetIO().Fonts->TexRef);
            list.PushClipRect(ImVec2(0.0f, 0.0f), ImVec2(w, h));
            for (const Rect &r : g_plan.panel)
                if (r.valid())
                {
                    list.AddRectFilled(ImVec2(r.l, r.t), ImVec2(r.r, r.b), th::hex(0x7C7586), round);
                    list.AddRect(ImVec2(r.l, r.t), ImVec2(r.r, r.b), th::hex(0x9A92A4), round, 0, std::max(1.0f, round * 0.12f));
                }
            ImDrawData data;
            data.Valid = true;
            data.DisplaySize = ImVec2(w, h);
            data.FramebufferScale = ImVec2(1.0f, 1.0f);
            data.AddDrawList(&list);
            rhi::PassDesc pass;
            pass.color = &target;
            pass.name = "second screen panels";
            present::device()->beginPass(pass);
            present::drawUi(&data);
            present::device()->endPass();
        }

        // Under the menus, into the texture: the HUD parts at the plan's places (present::second::setUnder)
        void drawUnder(rhi::Texture &target)
        {
            const uint32_t there = g_there.load(std::memory_order_relaxed);
            if (!there)
                return;
            drawPanels(target);
            gs_hud_second::Place places[gs_hud_second::kParts];
            for (int i = 0; i < static_cast<int>(g_game.parts.size()); ++i)
            {
                const Group &g = g_groups[g_game.parts[static_cast<size_t>(i)].group];
                const Placed &p = g_plan.group[g_game.parts[static_cast<size_t>(i)].group];
                if (there >> i & 1u)
                    places[i + 1] = {g.box.l, g.box.t, p.at.l, p.at.t, p.k * g.pixelAspect, p.k};
            }
            gs_hud_second::draw(target, places);
        }

        // The frame's page is complete (present::second::setUnder). Not in the frame a menu opens or closes in: the page was laid out before
        // that. Nor before the game has drawn the parts again that the menu took away, for 0.15 s at most: it may have stopped drawing them.
        bool pageWhole()
        {
            if (menuOpen() != g_menu)
                return false;
            return g_menu || ImGui::GetTime() >= g_waitUntil || !(g_there.load(std::memory_order_relaxed) << 1 & g_drawn & ~gs_hud_second::partsDrawn());
        }

        // Checks: every picture shown there, a quarter of its size, one below the other, and the milliseconds since the one before
        struct Watch
        {
            bool on = false;
            uint64_t drawn = 0;
            int width = 0, height = 0;
            double last = 0.0;
            std::vector<uint8_t> rgb;
            std::string gaps;
        } g_watch;

        void watchPicture()
        {
            const uint64_t drawn = present::second::outputStats().drawn;
            std::vector<uint8_t> rgb;
            int w = 0, h = 0;
            if (drawn == g_watch.drawn || g_watch.rgb.size() > (64u << 20) || !present::second::readOutput(rgb, w, h))
                return;
            g_watch.drawn = drawn, g_watch.width = w / 4, g_watch.height += h / 4;
            for (int y = 0; y < h / 4; ++y)
                for (int x = 0; x < w / 4; ++x)
                    g_watch.rgb.insert(g_watch.rgb.end(), &rgb[(static_cast<size_t>(y) * w + x) * 12], &rgb[(static_cast<size_t>(y) * w + x) * 12] + 3);
            const double now = ImGui::GetTime();
            g_watch.gaps += " " + std::to_string(g_watch.last > 0.0 ? static_cast<int>((now - g_watch.last) * 1000.0) : 0);
            g_watch.last = now;
        }

        // The width a menu is comfortable to read in there: 38 lines' height of its text, by the player's own Menu size
        float menuWidth(float h, const platform::UiScreen &screen)
        {
            return th::chooseSizes({h - screen.insetT - screen.insetB, screen.dpi, true, ps::menuScale(settings::value("ui.scale")), 1.0f}).body * 38.0f;
        }

        // The frame rate's letters: the player's Size, a little larger than in the corner of the main screen
        float stripSize()
        {
            const th::Metrics &m = th::metrics();
            return std::round(1.3f * ui::statsbar::stripTextSize(m.y1 - m.y0, m.mm, m.px, true, settings::value(ui::statsbar::kSize)));
        }

        // Where everything goes, and which parts are there. Inside the Scope. `menu`: one is open, the HUD stays only where it fits beside it.
        void placeParts(bool menu)
        {
            g_shownButtons.clear();
            for (int i = 0; !menu && i < static_cast<int>(g_game.buttons.size()) && static_cast<int>(g_shownButtons.size()) < kMaxButtons; ++i)
                if (const Button &b = g_game.buttons[static_cast<size_t>(i)]; g_buttonsOn[static_cast<size_t>(i)] && (!b.there || b.there()))
                    g_shownButtons.push_back(i);
            const bool hud = hudMode();
            std::fill(std::begin(g_groups), std::end(g_groups), Group{});
            uint32_t want = 0;
            int groups = 0;
            for (int i = 0; hud && i < static_cast<int>(g_game.parts.size()); ++i)
            {
                const Part &p = g_game.parts[static_cast<size_t>(i)];
                Now now{p.box};
                if (!(g_partsOn >> i & 1u))
                    continue;
                if (g_game.now)
                    g_game.now(i, now);
                if (!now.box.valid())
                    continue;
                Group &g = g_groups[p.group];
                g.box = g.box.united(now.box);
                g_boxes[i] = now.box;
                g.pixelAspect = now.pixelAspect;
                groups = std::max(groups, p.group + 1);
                if (now.shown && !(g_testHidden >> i & 1u)) // a part that comes and goes: its room stays, so nothing jumps
                    want |= 1u << i;
            }
            int w = 0, h = 0;
            ps::size(w, h);
            const float fw = static_cast<float>(w), fh = static_cast<float>(h);
            const Layout layout = static_cast<Layout>(g_layout);
            ps::setMenuArea(0.0f, 0.0f);
            const platform::UiScreen screen = ps::outputUiScreen();
            const float strip = g_stripOn ? stripSize() * 1.5f : 0.0f;
            if (menu)
            {
                Beside b = besideMenu(fw, fh, screen.insetL, menuWidth(fh, screen), g_swap);
                if (b.hud.valid() && !groups) // no HUD there: the menu has the middle
                {
                    const float move = (fw - b.menu.l - b.menu.r) * 0.5f;
                    b.menu = b.menu.moved(move, 0.0f);
                }
                g_plan = Plan{};
                if (b.hud.valid())
                    g_plan.strip = takeStrip(b.hud, strip, gapOf(fw, fh)), layOutHud(b.hud, gapOf(fw, fh), g_groups, groups, layout, g_swap, g_plan);
                ps::setMenuArea(b.menu.l, b.menu.r);
            }
            else
                g_plan = layOut(fw, fh, screen.insetL, tm::targetSize(), static_cast<int>(g_shownButtons.size()), hud, g_groups, groups, layout, g_swap, strip);
            uint32_t there = 0;
            for (int i = 0; i < static_cast<int>(g_game.parts.size()); ++i)
                if ((want >> i & 1u) && g_plan.group[g_game.parts[static_cast<size_t>(i)].group].k > 0.0f)
                    there |= 1u << i;
            setThere(!g_game.hudUp || g_game.hudUp() ? there : 0u);
        }

        // The game's own frame rate strip (ui/stats_bar.h) in its row. Inside the Scope.
        void drawFrameRate()
        {
            const bool there = g_plan.strip.valid();
            ui::statsbar::setElsewhere(g_stripOn, there);
            if (there)
                ui::statsbar::drawIn(ImGui::GetForegroundDrawList(), g_plan.strip.moved(ps::kOriginX, 0.0f), stripSize());
        }

        // What the game draws over its parts itself. Inside the Scope.
        void drawGamesMarks()
        {
            ImDrawList *dl = ImGui::GetForegroundDrawList();
            if (g_game.drawOver)
                for (int i = 0; i < static_cast<int>(g_game.parts.size()); ++i)
                    if (partThere(i))
                    {
                        const int group = g_game.parts[static_cast<size_t>(i)].group;
                        const Placed &p = g_plan.group[group];
                        g_game.drawOver(i, {dl, p.at.moved(ps::kOriginX, 0.0f), g_groups[group].box, p.k * g_groups[group].pixelAspect, p.k});
                    }
        }

        // No menu up: the buttons (the HUD is drawn under them). Inside the Scope.
        void homePage()
        {
            const th::Metrics &m = th::metrics();
            const th::Palette &pal = th::palette();
            ImDrawList *dl = ImGui::GetForegroundDrawList();
            const tm::Pointer p = tm::pointer();
            const float px = p.x - ps::kOriginX;
            const Button *over = nullptr;
            for (int i = 0; i < g_plan.buttonCount; ++i)
                if (const Rect &r = g_plan.buttons[i]; px >= r.l && px < r.r && p.y >= r.t && p.y < r.b)
                    over = &g_game.buttons[static_cast<size_t>(g_shownButtons[static_cast<size_t>(i)])];
            static bool wasDown = false;
            if (p.down && !wasDown)
                g_pressed = over ? over->key : nullptr;
            const bool tapped = !p.down && wasDown && over && over->key == g_pressed;
            float fs = m.body;
            for (int i = 0; i < g_plan.buttonCount; ++i)
            {
                const Rect &r = g_plan.buttons[i];
                const Button &b = g_game.buttons[static_cast<size_t>(g_shownButtons[static_cast<size_t>(i)])];
                const bool pressed = p.down && over == &b && g_pressed == b.key, lit = b.lit && b.lit();
                const float sink = pressed ? std::max(1.0f, r.h() * 0.03f) : 0.0f; // it gives way under the finger
                const ImVec2 a(ps::kOriginX + r.l + sink, r.t + sink), z(ps::kOriginX + r.r - sink, r.b - sink);
                const float round = r.h() * 0.2f;
                const ImU32 ink = pressed ? pal.onAccent : lit ? pal.accentHi : pal.text;
                dl->AddRectFilled(a, z, pressed ? pal.accent : lit ? th::withAlpha(pal.accent, 0.22f) : pal.control, round);
                dl->AddRect(a, z, pressed || lit ? pal.accent : pal.controlLine, round, 0, std::max(1.0f, m.px * (lit ? 3.0f : 1.5f)));
                const float cy = (a.y + z.y) * 0.5f, icon = std::min(r.h() * 0.46f, r.w() * 0.2f), between = icon * 0.4f, pad = icon * 0.45f;
                const float room = r.w() - pad * 2.0f - icon - between;
                if (i == 0) // one size for all: a long word makes them smaller, down to the small text, before it ends in "..."
                {
                    fs = std::min(m.title, r.h() * 0.36f);
                    for (int k = 0; k < g_plan.buttonCount; ++k)
                        if (const float need = th::font()->CalcTextSizeA(fs, 1e9f, 0.0f, gametext::tr(g_game.buttons[static_cast<size_t>(g_shownButtons[static_cast<size_t>(k)])].text).c_str()).x; need > room)
                            fs *= room / need * 0.99f;
                    fs = th::snap(std::max(m.small * 0.9f, fs));
                }
                const std::string label = th::ellipsize(b.text, fs, room);
                const float tw = th::font()->CalcTextSizeA(fs, 1e9f, 0.0f, label.c_str()).x, both = icon + between + tw;
                float x = (a.x + z.x - both) * 0.5f;
                if (ui::pageicons::draw(dl, b.key, x + icon * 0.5f, cy, icon, pressed ? pal.onAccent : lit ? pal.accentHi : pal.accent))
                    x += icon + between;
                else
                    x = (a.x + z.x - tw) * 0.5f;
                dl->AddText(th::font(), fs, ImVec2(x, cy - fs * 0.5f), ink, label.c_str());
            }
            if (!p.down)
                g_pressed = nullptr;
            wasDown = p.down;
            if (!tapped)
                return;
            wasDown = false;
            std::fprintf(stderr, "[screen2] %s %s\n", over->overlay ? "opened" : "did", over->key);
            if (over->overlay)
            {
                ui::overlay::setTouchOwned(true); // opened by a finger here: the pad stays with the game
                openOverlay(over->overlay);
            }
            else if (over->run)
                over->run();
        }

        std::string partsThere()
        {
            std::string out;
            for (int i = 0; i < static_cast<int>(g_game.parts.size()); ++i)
                if (partThere(i))
                    out += (out.empty() ? "" : ",") + std::string(g_game.parts[static_cast<size_t>(i)].key);
            return out.empty() ? "none" : out;
        }

        // " NAME=x,y,x,y" in 0..1 of the screen
        std::string placeText(const char *name, const Rect &r, int w, int h)
        {
            char t[128];
            std::snprintf(t, sizeof t, " %s=%.4f,%.4f,%.4f,%.4f", name, r.l / static_cast<float>(w), r.t / static_cast<float>(h), r.r / static_cast<float>(w), r.b / static_cast<float>(h));
            return t;
        }
    }

    bool menusThere() { return ps::outputActive() && g_mode.load(std::memory_order_relaxed) != Off; }
    bool partThere(int part) { return part >= 0 && part < kMaxParts && (g_there.load(std::memory_order_relaxed) >> part & 1u); }
    bool sendPart(int part)
    {
        if (!partThere(part))
            return false;
        gs_hud_second::setPart(part + 1);
        return true;
    }

    void frame()
    {
        if (!ps::displayPresent() && !g_live)
            return;
        g_live = ps::displayPresent();
        const int mode = g_mode.load(std::memory_order_relaxed);
        const ps::Display d = ps::secondDisplay();
        bool want = g_live && mode != Off && (mode != Auto || d.builtIn) && present::second::supported();
        // the window was lost without the system saying so: asked for again, three times at most for one display
        if (!g_live)
            g_retries = 0;
        if (const uint32_t lost = present::second::lostCount(); lost != g_lostSeen)
        {
            g_lostSeen = lost;
            g_lostAt = ImGui::GetTime();
            if (g_retries++ < 3)
                ps::want(false); // and wanted again below
        }
        else if (g_retries && g_retries <= 3 && ps::outputActive() && ImGui::GetTime() > g_lostAt + 10.0)
            g_retries = 0; // it holds
        if (g_retries > 3)
            want = false;
        ps::want(want);

        const bool active = g_live && ps::outputActive(); // (its output closes a frame after the display went: the parts are taken back now, this is the last frame() without one)
        const bool menu = active && menuOpen();
        if (menu && !g_menu)
            g_drawn = gs_hud_second::partsDrawn();
        else if (g_menu && !menu)
            g_waitUntil = ImGui::GetTime() + 0.15;
        g_menu = menu;
        if (ui::overlay::touchOwned() && (!menu || ui::settingsMenuWaitingForKey()))
            ui::overlay::setTouchOwned(false); // closed; or a field that wants the keyboard or the pad
        if (!active)
        {
            setThere(0);
            ui::statsbar::setElsewhere(false, false);
            core::record::secondStop(); // its picture is gone
            g_note = "off";
            return;
        }
        present::second::setUnder(&drawUnder, &pageWhole);
        present::second::setPeriodMs(menu || ps::secondFingerDown() ? 16.0 : 33.0);
        {
            ps::Scope there;
            placeParts(menu); // with a menu that leaves no room the HUD is back in the main picture for as long
            drawGamesMarks();
            drawFrameRate();
            if (!menu)
                homePage();
        }
        g_note = menu ? "menu" : hudMode() ? "hud" : "buttons";
        core::record::secondFrame();
        if (g_watch.on)
            watchPicture();
    }

    std::vector<Button> usualButtons(bool (*trainerThere)(), void (*save)(), void (*load)(), bool (*savesThere)())
    {
        return {{"trainer", TR_NOOP("Trainer button"), TR_NOOP("Trainer menu"), "trainer", nullptr, true, trainerThere, nullptr},
                {"settings", TR_NOOP("Settings button"), TR_NOOP("Settings"), "settings", nullptr, true, nullptr, nullptr},
                {"multiplayer", TR_NOOP("Multiplayer button"), TR_NOOP("Multiplayer"), "multiplayer", nullptr, true, nullptr, nullptr},
                {"achievements", TR_NOOP("Achievements button"), TR_NOOP("Achievements"), "achievements", nullptr, true, nullptr, nullptr},
                {"quicksave", TR_NOOP("Quick save button"), TR_NOOP("Quick save"), nullptr, save, false, savesThere, nullptr},
                {"quickload", TR_NOOP("Quick load button"), TR_NOOP("Quick load"), nullptr, load, false, savesThere, nullptr},
                {"screenshot", TR_NOOP("Screenshot button"), TR_NOOP("Screenshot"), nullptr, [] { core::toolkeys::startTool(core::toolkeys::Tool::Screenshot); }, false, nullptr, nullptr}};
    }

    void setGameParts(Game game)
    {
        g_game = std::move(game);
        if (g_game.parts.size() > static_cast<size_t>(kMaxParts))
            g_game.parts.resize(static_cast<size_t>(kMaxParts));
        for (Part &p : g_game.parts)
            p.group = std::clamp(p.group, 0, kMaxGroups - 1);
        g_partsOn = (1u << g_game.parts.size()) - 1u;
        g_buttonsOn.clear();
        for (const Button &b : g_game.buttons)
            g_buttonsOn.push_back(b.on);
    }

    void registerSettings()
    {
        const settings::Rows rows{"Display", "Second screen"};
        const auto add = [](settings::Spec s) {
            s.shown = [] { return ps::displayPresent(); };
            settings::add(std::move(s));
        };
        settings::Spec s = rows.spec("display.second_screen", "Show there",
                                     "What a second display shows. Auto: menus and the HUD, on a handheld's own second screen.", settings::Type::Choice, Auto,
                                     "SA_SECOND_SCREEN_MODE");
        s.choices = {{"Auto", Auto}, {"Off", Off}, {"Menus", Menus}, {"Menus and HUD", MenusHud}};
        s.onChange = [](int v) { g_mode = v; };
        add(s);

        s = rows.spec("display.second_layout", TR_NOOP("Second screen layout"),
                      TR_NOOP("What is large on the second screen. Buttons only: the HUD stays on the main screen."), settings::Type::Choice, LargeMain);
        s.choices = {{TR_NOOP("Large minimap"), LargeMain}, {TR_NOOP("Large status"), LargeRest}, {TR_NOOP("Same size"), Equal}, {TR_NOOP("Buttons only"), ButtonsOnly}};
        s.onChange = [](int v) { g_layout = std::clamp(v, 0, static_cast<int>(ButtonsOnly)); };
        add(s);

        s = rows.spec("display.second_side", TR_NOOP("Minimap side"), TR_NOOP("Where the minimap is: left or right on a wide screen, at the bottom or the top of a tall one."),
                      settings::Type::Choice, 0);
        s.choices = {{TR_NOOP("Left / bottom"), 0}, {TR_NOOP("Right / top"), 1}};
        s.onChange = [](int v) { g_swap = v != 0; };
        add(s);

        const settings::Rows hud{"Display", "Second screen HUD"}, buttons{"Display", "Second screen buttons"};
        for (size_t i = 0; i < g_game.parts.size(); ++i)
        {
            s = hud.spec(std::string("display.second_show_") + g_game.parts[i].key, g_game.parts[i].label,
                          TR_NOOP("On: on the second screen. Off: it stays on the main screen."), settings::Type::Toggle, 1);
            s.onChange = [i](int v) { g_partsOn = v ? g_partsOn | 1u << i : g_partsOn & ~(1u << i); };
            add(s);
        }
        s = hud.spec("display.second_show_fps", TR_NOOP("Frame rate there"),
                     TR_NOOP("The small frame rate line is on the second screen instead of the main one, also while Show frame rate is off."), settings::Type::Toggle, 0);
        s.onChange = [](int v) { g_stripOn = v != 0; };
        add(s);
        for (size_t i = 0; i < g_game.buttons.size(); ++i)
        {
            s = buttons.spec(std::string("display.second_button_") + g_game.buttons[i].key, g_game.buttons[i].label,
                          TR_NOOP("A button for it on the second screen. There is room for eight."), settings::Type::Toggle, g_game.buttons[i].on ? 1 : 0);
            s.onChange = [i](int v) { g_buttonsOn[i] = v != 0; };
            add(s);
        }
    }

    void install()
    {
        ps::installHost();
        if (const char *e = sa_env::nonEmpty("SA_SECOND_SCREEN"))
            if (!plugTest(e))
                std::fprintf(stderr, "[screen2] SA_SECOND_SCREEN=%s not understood (WxH or WxH@dpi)\n", e);
        ps2control::addCommand("screen2", [](const std::string &args, ps2control::Reply reply) {
            const size_t space = std::min(args.find(' '), args.size());
            const std::string verb = args.substr(0, space), rest = space < args.size() ? args.substr(space + 1) : "";
            int w = 0, h = 0;
            ps::size(w, h);
            if (verb.empty() || verb == "state")
            {
                const present::second::Stats s = present::second::outputStats();
                char b[320];
                std::snprintf(b, sizeof b,
                              "ok display=%d active=%d size=%dx%d shows=%s mode=%d hudverts=%u touchowned=%d drawn=%llu shown=%llu skipped=%llu "
                              "opened=%llu lost=%u draw_ms=%.3f show_ms=%.3f",
                              ps::displayPresent() ? 1 : 0, ps::outputActive() ? 1 : 0, w, h, g_note.c_str(), g_mode.load(), gs_hud_second::drawn(),
                              ui::overlay::touchOwned() ? 1 : 0, static_cast<unsigned long long>(s.drawn), static_cast<unsigned long long>(s.shown),
                              static_cast<unsigned long long>(s.skipped), static_cast<unsigned long long>(s.opened), present::second::lostCount(),
                              s.drawn ? s.drawMs / static_cast<double>(s.drawn) : 0.0, s.drawn ? s.showMs / static_cast<double>(s.drawn) : 0.0);
                return reply(b + std::string(" parts=") + partsThere());
            }
            if (verb == "buttons") // their middles, 0..1 of the screen
            {
                std::string out = "ok";
                for (int i = 0; i < g_plan.buttonCount && w && h && i < static_cast<int>(g_shownButtons.size()); ++i)
                {
                    const Rect &r = g_plan.buttons[i];
                    char t[96];
                    std::snprintf(t, sizeof t, " %s=%.4f,%.4f", g_game.buttons[static_cast<size_t>(g_shownButtons[static_cast<size_t>(i)])].key,
                                  (r.l + r.r) * 0.5f / static_cast<float>(w), (r.t + r.b) * 0.5f / static_cast<float>(h));
                    out += t;
                }
                return reply(out);
            }
            if (verb == "parts") // the parts there: where on the second screen (0..1), and where the game draws them
            {
                std::string out = "ok";
                for (int i = 0; i < static_cast<int>(g_game.parts.size()) && w && h; ++i)
                {
                    const Part &p = g_game.parts[static_cast<size_t>(i)];
                    if (!partThere(i))
                        continue;
                    const Group &g = g_groups[p.group];
                    const Placed &to = g_plan.group[p.group];
                    const float kx = to.k * g.pixelAspect;
                    out += placeText(p.key, {to.at.l + (g_boxes[i].l - g.box.l) * kx, to.at.t + (g_boxes[i].t - g.box.t) * to.k, to.at.l + (g_boxes[i].r - g.box.l) * kx, to.at.t + (g_boxes[i].b - g.box.t) * to.k}, w, h) +
                           placeText((std::string("main_") + p.key).c_str(), g_boxes[i], 640, 448);
                }
                return reply(out);
            }
            if (verb == "hide") // a part that comes and goes
            {
                g_testHidden = 0;
                for (size_t i = 0; i < g_game.parts.size(); ++i)
                    if (rest == g_game.parts[i].key)
                        g_testHidden = 1u << i;
                return reply(g_testHidden || rest.empty() ? "ok" : "error no such part");
            }
            if (verb == "plug")
                return reply(plugTest(rest) ? "ok" : "error usage: screen2 plug WxH[@dpi] [tv]");
            if (verb == "unplug")
            {
                std::thread(unplugTest).detach(); // the control channel answers on the main thread, which must let go of it
                return reply("ok");
            }
            if (verb == "touch")
            {
                char what[16] = "";
                float fx = 0.0f, fy = 0.0f;
                if (std::sscanf(rest.c_str(), "%15s %f %f", what, &fx, &fy) != 3)
                    return reply("error usage: screen2 touch down|move|up|cancel FX FY (0..1)");
                const std::string k = what;
                const int phase = k == "down" ? 0 : k == "move" ? 1 : k == "up" ? 2 : 3;
                ps::touch(phase, 1, fx * static_cast<float>(w), fy * static_cast<float>(h));
                return reply("ok");
            }
            if (verb == "shot")
            {
                std::vector<uint8_t> rgb;
                if (rest.empty() || !present::second::readOutput(rgb, w, h) || !platform::writePng(rest.c_str(), rgb.data(), w, h))
                    return reply("error no picture");
                return reply("ok " + std::to_string(w) + "x" + std::to_string(h));
            }
            if (verb == "watch" && rest == "start")
            {
                g_watch = {};
                g_watch.on = true;
                return reply("ok");
            }
            if (verb == "watch")
            {
                g_watch.on = false;
                const bool good = g_watch.height && platform::writePng(rest.c_str(), g_watch.rgb.data(), g_watch.width, g_watch.height);
                return reply(good ? "ok" + g_watch.gaps : "error no pictures, or no file named");
            }
            if (verb == "record") // tools/screen2_video.py
                return reply(rest == "stop" ? core::record::secondStop() : core::record::secondStart(rest));
            reply("error usage: screen2 [state | buttons | parts | hide [PART] | plug WxH[@dpi] [tv] | unplug | touch down|move|up|cancel FX FY | shot FILE | watch start | watch FILE.png | record FILE.mp4 | record stop]");
        });
    }
}
