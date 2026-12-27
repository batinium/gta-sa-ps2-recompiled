// The title bar the launcher draws itself: the mark and the name, the current navigation and on
// Windows / Linux the window's buttons. It tells the platform where the caption is, so dragging, double-click, snapping
// and the system menu stay the OS's own. macOS: its own traffic lights stay (top left), so none are drawn here.
#include "shell.h"

#include "model/game_part.h"
#include "model/phone_hooks.h"
#include "core/i18n.h"
#include "platform/platform.h"

namespace screens
{
    using namespace render;
    using core::mix;
    using core::withAlpha;
    using core::rgb;
    using ui::label;

    namespace
    {
        [[maybe_unused]] bool windowButton(std::string_view idLabel, char32_t icon, Rect r, bool close)
        {
            const ui::Interaction in = ui::interact(ui::id(idLabel), r, false);
            const float hover = in.w->hover;
            if (close)
                rect(r, withAlpha(rgb(0xC42B1C), hover * (1.0f - 0.25f * in.w->press)));
            else
                rect(r, theme::ink(0.07f * hover + 0.05f * in.w->press));
            const Color c = close ? mix(theme::kDim, rgb(0xFFFFFF), hover) : mix(theme::kDim, theme::kText, hover);
            drawIcon(kFontIcons, px(10), r.cx(), r.cy(), platform::window.focused ? c : theme::kFaint, icon);
            return in.clicked;
        }

        bool navButton(std::string_view text, char32_t icon, Rect r, bool active, bool dot, std::vector<Rect> &hits, bool compact = false)
        {
            hits.push_back(r);
            const ui::Interaction in = ui::interact(ui::id(text), r, true);
            ui::Widget &w = *in.w;
            if (w.fresh)
                w.t = active ? 1.0f : 0.0f;
            ui::animate(w.t, active ? 1.0f : 0.0f, 16);
            const Rect pillRect = r.inset(0, px(7));
            rect(pillRect, theme::ink(0.08f * w.hover), px(14));
            rect(pillRect, withAlpha(theme::kPink, .16f * w.t), px(14));
            const Color c = mix(mix(theme::kDim, theme::kText, w.hover), theme::kText, w.t);
            const float iconX = compact ? r.cx() : r.x + px(19); // compact: the icon alone, when the words do not fit
            drawIcon(kFontIcons, px(13), iconX, r.cy(), c, icon);
            if (!compact)
                label(kFontBody, px(theme::smallText()), {r.x + px(32), r.y, r.w - px(38), r.h}, c, text);
            else
                ui::tooltip(ui::id(text), r, text);
            if (dot)
            {
                circle(iconX + px(6), r.cy() - px(6), px(3.5f), theme::kNight);
                circle(iconX + px(6), r.cy() - px(6), px(2.5f), theme::kPink);
            }
            if (w.focus > 0.01f)
                outline(pillRect.inset(-px(2)), withAlpha(theme::kPink, w.focus * 0.85f), px(2), px(9));
            return in.clicked;
        }

    }

    // what Setup is called where the disc is all there is to set up
    static const char *navText(bool setup, const char *text)
    {
        const launcher::Caps &c = launcher::caps();
        return setup && !c.hasSetupPipeline && !c.hasPackImport ? TR_NOOP("Disc") : text;
    }

    void discMark(float cx, float cy, float radius)
    {
        circle(cx, cy, radius, theme::kPink);
        circle(cx, cy, radius * .44f, theme::kBase);
        circle(cx, cy, radius * .17f, theme::kPink);
        line(cx + radius * .22f, cy - radius * .22f, cx + radius * .78f, cy - radius * .78f,
             radius * .17f, theme::kBase);
    }

    // The same home destination on every page. Keep the visual gear small inside a full-size touch target.
    float drawTouchHeader(Rect content)
    {
        const float h = px(theme::tap(phoneSideways() ? 44 : 52));
        const Rect bar{content.x, content.y, content.w, h};
        ui::beginLayer(kLayerSheet, false);
        const Layer old = setLayer(Layer::Overlay);
        rect({0, 0, layout.window.w, bar.bottom()}, withAlpha(theme::kBase, .98f));
        rect({0, bar.bottom() - ui::hairline(), layout.window.w, ui::hairline()}, theme::ink(.08f));
        const float size = px(17), side = px(theme::tap(44));
        const float width = measure(kFontSemibold, size, "DiscTailor") + px(44);
        const bool library = shell.sheet == Sheet::Library;
        const float actions = library && core::kGame.discord ? 2 * side + px(4) : side;
        const Rect brand{bar.x + px(8), bar.y, std::min(width, bar.w - actions - px(20)), h};
        const auto home = ui::interact(ui::id("#brand"), brand, true);
        rect(brand.inset(0, px(4)), theme::ink(.08f * home.w->press), px(12));
        ui::focusRing(brand.inset(0, px(4)), home.w->focus, px(12));
        discMark(brand.x + px(17), bar.cy(), px(11));
        label(kFontSemibold, size, {brand.x + px(36), bar.y, brand.w - px(36), h}, theme::kText, "DiscTailor");
        if (home.clicked)
            openSheet(Sheet::Library);
        if (library)
        {
            const Rect gear{bar.right() - actions - px(8), bar.cy() - side * .5f, side, side};
            circle(gear.cx(), gear.cy(), px(18), theme::kSurfaceHi);
            if (ui::iconButton("#launcher-settings", theme::icon::kSettings, gear, tr("Launcher settings")))
                openSheet(Sheet::LibraryOptions);
            if (core::kGame.discord)
            {
                const auto chat = gear.offset(side + px(4), 0);
                circle(chat.cx(), chat.cy(), px(18), theme::kSurfaceHi);
                if (ui::iconButton("#library-discord", theme::icon::kDiscord, chat, "Discord", true, px(18)))
                    shell.app->openDiscord();
            }
        }
        else if (!libraryPage(shell.sheet) && shell.sheet != Sheet::None)
        {
            const Rect title{brand.right() + px(8), bar.y, bar.right() - brand.right() - px(26), h};
            if (title.w > px(36))
                label(kFontBody, px(13), title, theme::kDim, shell.app->title(), ui::Align::Right);
        }
        setLayer(old);
        ui::endLayer();
        return h;
    }

    // The library has its own header. Only a selected game has a bottom tool strip.
    void drawTabStrip(Rect window)
    {
        App &app = *shell.app;
        if (layout.tabs <= 0 || libraryPage(shell.sheet))
            return;
        const platform::Insets &safe = platform::window.safeArea;
        const Rect bar{window.x, window.bottom() - layout.tabs, window.w, layout.tabs};
        ui::beginLayer(kLayerSheet, false); // usable under a sheet, not under a dialog
        struct EndLayer
        {
            ~EndLayer() { ui::endLayer(); }
        } endLayer;
        const Layer previous = setLayer(Layer::Overlay);
        rect(bar, withAlpha(theme::kBase, 0.96f));
        rect({bar.x, bar.y, bar.w, ui::hairline()}, theme::ink(0.08f));

        struct Tab
        {
            const char *text;
            char32_t icon;
            Sheet sheet;
        };
        std::vector<Tab> tabs{{TR_NOOP("Library"), theme::icon::kDisc, Sheet::Library}};
        {
            tabs.push_back({TR_NOOP("Play"), theme::icon::kPlay, Sheet::None});
            for (const Tab &t : {Tab{TR_NOOP("Mods"), theme::icon::kList, Sheet::Mods},
                                 Tab{TR_NOOP("Saves"), theme::icon::kSave, Sheet::Saves},
                                 Tab{TR_NOOP("Trophies"), theme::icon::kTrophy, Sheet::Achievements}})
                if (sheetAvailable(t.sheet))
                    tabs.push_back(t);
            tabs.push_back({TR_NOOP("Settings"), theme::icon::kSettings, Sheet::Settings});
        }
        const bool side = phoneSideways();
        const Rect row{bar.x + safe.left, bar.y, bar.w - safe.left - safe.right, px(theme::tap(side ? theme::kTabStripShort : theme::kTabStrip))};
        const float cell = row.w / float(tabs.size());
        for (size_t i = 0; i < tabs.size(); ++i)
        {
            const Tab &t = tabs[i];
            const Rect r{row.x + cell * float(i), row.y, cell, row.h};
            const bool active = shell.sheet == t.sheet ||
                (t.sheet == Sheet::Library && (shell.sheet == Sheet::LibraryDetail || shell.sheet == Sheet::LibraryRequest)) ||
                (t.sheet == Sheet::Settings && shell.sheet == Sheet::GameSettings);
            const ui::Interaction in = ui::interact(ui::id(t.text, int(i)), r, true);
            ui::Widget &w = *in.w;
            if (w.fresh)
                w.t = active ? 1.0f : 0.0f;
            ui::animate(w.t, active ? 1.0f : 0.0f, 16);
            // the indicator: a pill behind the icon, as wide as a thumb's tip
            const std::string &name = tr(t.text);
            // sideways the icon stands beside the name, so the strip is lower
            const float nameW = side ? std::min(measure(kFontBody, px(13), name) + px(4), r.w - px(52)) : 0.0f;
            const Rect pillRect = side ? core::centred(r, std::min(nameW + px(48), r.w - px(8)), px(34))
                                       : core::centred({r.x, r.y + px(7), r.w, px(30)}, std::min(px(60), r.w - px(8)), px(30));
            rect(pillRect, withAlpha(theme::kPink, 0.18f * w.t + 0.10f * w.press), pillRect.h * 0.5f);
            const Color c = mix(theme::kDim, theme::kPink, w.t);
            const float iconX = side ? pillRect.x + px(20) : r.cx();
            drawIcon(kFontIcons, px(19), iconX, pillRect.cy(), c, t.icon);
            float tabSize = px(side ? 13.0f : 11.5f);
            if (!side) // a long name (Achievements, a longer language) shrinks a little before it is cut
                while (tabSize > px(8.0f) && measure(w.t > 0.5f ? kFontSemibold : kFontBody, tabSize, name) > r.w - px(4))
                    tabSize = std::max(px(8.0f), tabSize - px(0.5f));
            label(w.t > 0.5f ? kFontSemibold : kFontBody, tabSize,
                  side ? Rect{pillRect.x + px(36), pillRect.y, nameW, pillRect.h} : Rect{r.x + px(2), r.y + px(38), r.w - px(4), px(16)},
                  mix(theme::kDim, theme::kText, w.t), name, side ? ui::Align::Left : ui::Align::Centre);
            if (t.sheet == Sheet::Settings && app.task && app.task->finished && !app.task->ok() && !app.task->cancelled)
            {
                circle(iconX + px(12), pillRect.y + px(5), px(4.5f), theme::kBase);
                circle(iconX + px(12), pillRect.y + px(5), px(3.5f), theme::kPink);
            }
            if (in.clicked)
                openSheet(t.sheet);
        }
        setLayer(previous);
    }

    namespace
    {
        // the titles' tabs (core/game.h kTitles, and the game part's own): the open one bright on a pill, the others quiet until hovered
        struct TitleTab
        {
            const char *name;
            const core::Title *title; // null: the part's
            float width;
        };

        std::vector<TitleTab> titleTabs(const App &app)
        {
            std::vector<TitleTab> out;
            const auto *host = launcher::phone::appHooks();
            if (!app.hasTabs() || (host && host->returnToLibrary))
                return out;
            for (const core::Title &t : core::kTitles)
                out.push_back({t.title, &t, 0});
            if (const char *part = launcher::gamePart().tab())
                out.push_back({part, nullptr, 0});
            for (TitleTab &t : out)
                t.width = measure(kFontSemibold, px(12.5f), t.name) + px(22);
            return out;
        }

        bool titleTab(const TitleTab &tab, Rect r, bool active, bool enabled)
        {
            const ui::Interaction in = ui::interact(ui::id(tab.name), r, true);
            ui::Widget &w = *in.w;
            if (w.fresh)
                w.t = active ? 1.0f : 0.0f;
            ui::animate(w.t, active ? 1.0f : 0.0f, 16);
            const Rect pillRect = r.inset(0, px(8));
            rect(pillRect, theme::ink(0.10f * w.t + (enabled ? 0.05f * w.hover : 0.0f)), px(8));
            const Color idle = enabled ? mix(theme::touchFirst ? theme::kDim : theme::kFaint, theme::kDim, w.hover) : theme::kFaint;
            label(kFontSemibold, px(12.5f), {r.x + px(10), r.y, r.w - px(12), r.h},
                  mix(idle, platform::window.focused ? theme::kText : theme::kDim, w.t), tab.name);
            if (w.focus > 0.01f)
                outline(pillRect.inset(-px(2)), withAlpha(theme::kPink, w.focus * 0.85f), px(2), px(9));
            return in.clicked && enabled && !active;
        }

        void titleTabRow(App &app, const std::vector<TitleTab> &tabs, Rect &left, std::vector<Rect> *hits)
        {
            std::string why;
            const bool can = app.canSwitch(&why);
            for (const TitleTab &t : tabs)
            {
                const Rect tab = core::cutLeft(left, t.width);
                const bool active = t.title ? !app.partTab && app.gameId == t.title->id : app.partTab;
                if (hits)
                    hits->push_back(tab);
                if (titleTab(t, tab, active, can) && (t.title ? app.selectTitle(t.title->id) : app.selectPartTab()))
                    shell.sheet = Sheet::None;
                if (!can && !active)
                    ui::tooltip(ui::id(t.name), tab, why);
            }
        }
    }

    float drawTitleSwitch(float x, float y, float w)
    {
        std::vector<TitleTab> tabs = titleTabs(*shell.app);
        float all = 0;
        for (const TitleTab &t : tabs)
            all += t.width;
        if (tabs.empty())
            return 0;
        for (TitleTab &t : tabs)
            t.width *= std::min(1.0f, w / all);
        const float inset = px(10); // the first name, not its pill, stands on the page's edge
        Rect row{x - inset, y, std::min(w, all) + inset, px(theme::tap(40))};
        titleTabRow(*shell.app, tabs, row, nullptr);
        return std::min(w, all);
    }

    float drawTitleBar(Rect window)
    {
        App &app = *shell.app;
        const float h = px(theme::titleBar());
        Rect bar{window.x, window.y, window.w, h};
        ui::beginLayer(kLayerSheet, false); // usable under a sheet, not under a dialog
        struct EndLayer
        {
            ~EndLayer() { ui::endLayer(); }
        } endLayer;
        rect(bar, withAlpha(theme::kBase, .97f));
        // a hairline under it once something scrolls or a sheet covers the content
        rect({bar.x, bar.bottom() - 1, bar.w, 1}, theme::ink(0.04f));

        Rect left = bar;
#if defined(__APPLE__)
        // macOS keeps its own window buttons (the traffic lights, top left over our title bar, centred on it by
        // platform_macos.mm's placeWindowButtons: 15 pt in, the last one ending at 69 pt): room for them
        core::cutLeft(left, px(86 / theme::factor)); // the system's window buttons
#else
        core::cutLeft(left, px(16));
#endif
        std::vector<Rect> hits;

        struct Nav
        {
            const char *text;
            char32_t icon;
            Sheet sheet;
            bool setup = false; // Setup: a mode of its own, not a sheet (Home has no Setup card)
        };
        // right to left, the sheets this launcher has (caps), and Setup
        const bool browsing = libraryPage(shell.sheet);
        const std::vector<Nav> navs = browsing ? std::vector<Nav>{
            {TR_NOOP("Launcher settings"), theme::icon::kSettings, Sheet::LibraryOptions},
            {TR_NOOP("Library"), theme::icon::kDisc, Sheet::Library}
        } : std::vector<Nav>{
            {TR_NOOP("Manage game"), theme::icon::kSettings, Sheet::Settings},
            {TR_NOOP("Setup"), theme::icon::kRepair, Sheet::None, true},
            {TR_NOOP("Saves"), theme::icon::kSave, Sheet::Saves},
            {TR_NOOP("Media"), theme::icon::kImage, Sheet::Media},
            {TR_NOOP("Achievements"), theme::icon::kTrophy, Sheet::Achievements},
            {TR_NOOP("Mods"), theme::icon::kList, Sheet::Mods},
            {TR_NOOP("Library"), theme::icon::kDisc, Sheet::Library}
        };
        const char *name = "DiscTailor";
        const std::vector<TitleTab> tabs = browsing ? std::vector<TitleTab>{} : titleTabs(app);
        float tabsW = 0;
        for (const TitleTab &t : tabs)
            tabsW += t.width;
        const float nameW = measure(kFontSemibold, px(12.5f), name);
#if defined(__APPLE__)
        const float rightLimit = bar.right() - px(10);
#else
        const float rightLimit = bar.right() - px(46) * 3 - px(21);
#endif
        float fullW = 0, iconsW = 0, mediaW = 0;
        for (const Nav &n : navs)
            if (sheetAvailable(n.sheet))
            {
                const float wl = measure(kFontBody, px(theme::smallText()), tr(navText(n.setup, n.text))) + px(46);
                fullW += wl + px(4);
                iconsW += px(38) + px(4);
                if (n.sheet == Sheet::Media)
                    mediaW = wl - px(38);
            }
        const bool showDiscord = browsing && core::kGame.discord;
        const float room = rightLimit - left.x - px(24) - (showDiscord ? px(42) : 0);
        const float brandFull = px(26) + nameW + px(12);
        const bool titledPage = shell.sheet == Sheet::Settings || shell.sheet == Sheet::GameSettings ||
            shell.sheet == Sheet::Saves || shell.sheet == Sheet::Achievements || shell.sheet == Sheet::Media;
        const bool showTitle = !browsing && !titledPage && tabs.empty() && brandFull + px(164) + fullW <= room;
        const bool compact = brandFull + tabsW + fullW > room;
        const bool mediaNamed = !compact || brandFull + tabsW + iconsW + mediaW <= room;
        {

            const float w = nameW;
            // The shared brand always opens the catalogue, regardless of the hosting title.
            const Rect brand{left.x - px(6), bar.y + px(7), px(26) + w + px(20), h - px(14)};
            hits.push_back(brand);
            const ui::Interaction home = ui::interact(ui::id("#brand"), brand, true);
            rect(brand, theme::ink(0.07f * home.w->hover), px(8));
            ui::focusRing(brand, home.w->focus, px(8));
            if (home.clicked)
                openSheet(Sheet::Library);
            const float cx = left.x + px(9);
            discMark(cx, bar.cy(), px(9));
            core::cutLeft(left, px(26));
            label(kFontSemibold, px(12.5f), {left.x, bar.y, w + px(4), h}, theme::kText, name);
            core::cutLeft(left, w + px(12));
            if (!tabs.empty())
            {
                auto visible = tabs;
                const float available = std::max(0.f, room - brandFull - (compact ? iconsW : fullW));
                for (auto &tab : visible)
                    tab.width *= std::min(1.f, available / tabsW);
                if (available >= px(50) * visible.size())
                    titleTabRow(app, visible, left, &hits);
            }
            if (showTitle)
                label(kFontBody, px(12.5f), {left.x, bar.y, px(164), h}, theme::kDim, app.title());
        }

        Rect right = bar;
#if defined(__APPLE__)
        const Rect maxR{};
        core::cutRight(right, px(10));
#else
        const float bw = px(46);
        const Rect closeR = core::cutRight(right, bw), maxR = core::cutRight(right, bw), minR = core::cutRight(right, bw);
        hits.push_back(closeR);
        hits.push_back(minR);
        if (windowButton("#close", theme::icon::kClose, closeR, true))
            requestQuit(app);
        if (windowButton("#max", platform::window.maximized ? theme::icon::kRestore : theme::icon::kMaximize, maxR, false))
            platform::toggleMaximize();
        if (windowButton("#min", theme::icon::kMinimize, minR, false))
            platform::minimize();
        core::cutRight(right, px(10));
        rect({right.right(), bar.y + px(14), 1, h - px(28)}, theme::ink(0.08f));
        core::cutRight(right, px(10));
#endif

        if (showDiscord)
        {
            const Rect chat = core::cutRight(right, px(38)).inset(0, px(4));
            hits.push_back(chat);
            if (ui::iconButton("#library-discord", theme::icon::kDiscord, chat, "Discord", true, px(16)))
                app.openDiscord();
            core::cutRight(right, px(4));
        }
        for (const Nav &n : navs)
        {
            if (!sheetAvailable(n.sheet))
                continue;
            const std::string &text = tr(navText(n.setup, n.text));
            const bool iconOnly = compact && !(n.sheet == Sheet::Media && mediaNamed);
            const float w = iconOnly ? px(38) : measure(kFontBody, px(theme::smallText()), text) + px(46);
            const Rect r = core::cutRight(right, w);
            const bool dot = n.sheet == Sheet::Settings && app.task && app.task->finished && !app.task->ok() && !app.task->cancelled;
            if (n.setup)
            {
                // open while setup is needed too (then Setup is what shows anyway); a second click goes back Home
                const bool active = shell.mode == Mode::Setup && shell.sheet == Sheet::None;
                if (navButton(text, n.icon, r, active, false, hits, iconOnly))
                {
                    if (active && shell.setupOpen)
                        shell.setupOpen = false, shell.pinnedStep = -1;
                    else
                        openSetup(-1);
                }
            }
            else if (navButton(text, n.icon, r, shell.sheet == n.sheet ||
                               (browsing && sheetBehind(shell.sheet) == n.sheet && shell.sheet != Sheet::LibraryOptions),
                               dot, hits, iconOnly))
                openSheet(shell.sheet == n.sheet && n.sheet != Sheet::Library ? sheetBehind(n.sheet) : n.sheet);
            core::cutRight(right, px(4));
        }

        platform::Chrome chrome;
        chrome.caption = bar;
        chrome.maximizeButton = maxR;
        chrome.buttons = hits;
        platform::setChrome(chrome);
        return h;
    }
}
