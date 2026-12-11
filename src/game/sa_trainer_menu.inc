// [sa] The trainer's keyboard menu ("Field Kit"). Included by sa_trainer.cpp inside its anonymous namespace: it uses the
// trainer's actions (spawnVehicle, teleport, giveWeapon ...) directly.
//
// Interaction: a panel on the left of the screen that never takes the game's input. Up / Down move the selection, Enter
// opens a submenu / applies / toggles, Left / Right change a value, Backspace goes back one level (from the first level it
// closes the panel). F5 or Insert opens and closes it. While it is open the game does not
// see Up, Down, Left, Right, Enter and Backspace (menuTakesKey, asked by the pad mapping); everything else, WASD and the
// mouse included, still reaches the game, and the mouse stays captured. The panel has no text input: no key is ever captured
// except those. Vehicle, pedestrian and weapon lists have category chips (All, then the categories): Left / Right, Tab (next),
// Shift+Tab (previous), L1 / R1 on a pad or a click on a chip change the category from any row, PageUp / PageDown page the list,
// Backspace goes back; see sa_trainer_pick.inc. The gamepad (D-pad, South = Enter, East = Back, L1 / R1 = category) and the mouse
// wheel move the selection too: while the panel is open the pad mapping hides those pad buttons and the wheel from the game
// (padFilter). The panel hides itself while the pause menu or the settings menu is up.

        // ---- keys: this frame's state, edges, auto-repeat. Physical and injected (control channel) keys alike. ----
        // gamepad buttons as virtual keys of the tracker (indices above the real ones)
        enum PadKey { kPadUp = 480, kPadDown, kPadLeft, kPadRight, kPadSouth, kPadEast, kPadNorth, kPadL1, kPadR1, kPadStart, kPadWest, kPadL2, kPadR2, kPadSelect }; // = the order of padlock::filter's bits
        std::atomic<unsigned> g_padHeld{0}, g_padInject{0}; // bit (key - kPadUp); physical (from the pad mapping) / `trainer pad` (tests)
        struct KeyTracker : ui::KeyRepeat // now / prev / nextRepeat / t, edge, repeat (ui/key_repeat.h)
        {
            double since[512] = {};
            void begin()
            {
                t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
                for (int k = 0; k < 512; ++k)
                {
                    prev[k] = now[k];
                    now[k] = k >= kPadUp ? (((g_padHeld.load() | g_padInject.load() | padlock::bitsOfActs(ui::padnav::injected())) >> (k - kPadUp)) & 1u) != 0
                                         : platform::keyDown(k) || ps2control::keyDown(k);
                }
                applyNumpad(); // [sa] the keypad is the arrow keys (ui/key_repeat.h)
                for (int k = 0; k < 512; ++k)
                    if (now[k] && !prev[k])
                    {
                        since[k] = t;
                        nextRepeat[k] = t + 0.38;
                    }
            }
            bool edge2(int a, int b) const { return edge(a) || edge(b); }
            bool repeat2(int a, int b)
            {
                const bool x = repeat(a), y = repeat(b); // both advance their timers
                return x || y;
            }
        } g_keys;

        // ---- the menu's levels ----
        enum class Lv
        {
            Root, Player, Vehicle, VehicleList, Peds, Skin, Weapons, Teleport, TeleportList, World, Weather, Misc, Cheats, Status, Settings,
            Ext,    // [sa] a page of the world tools (sa_trainer_world.h): arg = page | (page argument << 8)
            Tuning, // [sa] Tuning garage / Vehicle tools pages (sa_trainer_vehicle.h); arg = the page
            Coop,   // [sa] two-player mode (sa_coop.h)
            Experimental, // [sa] Experimental page (sa_trainer_quest.inc); arg = quest::Page
            Mods,         // [sa] unified menu: the Mods tab (sa_menu_tabs.cpp); arg = menu::ModsPage
            Cleo          // [sa] unified menu: the CLEO tab
        };
        struct Level
        {
            Lv id = Lv::Root;
            int sel = 0, top = 0; // top: the first row in view (for reports); the list itself is scrolled by `scroll` pixels
            float scroll = 0.0f;
            int arg = 0;        // TeleportList: region index, -1 = all places
        };
        struct Row
        {
            enum Kind { Item, Sub, Toggle, Adjust, Info } kind = Item;
            std::string label, value;
            bool on = false;
            int item = -1; // list rows: the id of the item (vehicle model, weapon type ...) or the place index
            bool tapApply = true; // Adjust rows: a second tap / Go runs `enter` (false: Enter only steps the value)
            std::function<void()> enter, left, right;
            std::string help; // [sa] the description panel's own text for this row ("" = the registry's)
            // [sa] a two-line row (the Mods tab), see world::Row
            std::string sub;
            std::vector<world::Row::Mark> marks;
            int stripe = -1;
            std::function<void()> open; // [sa] a Toggle row that also opens a page (a mod): Enter / a tap on the row / the chevron
            bool longName = false;      // [sa] a name from the player's files: wrapped, the row grows
            bool wholeSub = false;      // [sa] the second line wraps too (it names mods)
            int indent = 0;             // [sa] a part of an open pack: starts this many steps to the right
        };
        std::deque<Level> g_stack; // a deque: rows run `enter` callbacks that push() while the frame still holds a Level* (a vector reallocated under it)
        std::atomic<bool> g_takeKeys{false}; // read by the pad mapping (game thread)
        double g_takeUntil = 0.0; // [sa] steady-clock seconds until which the nav keys stay taken after closing: the key that closed it may still be down (frames are no measure: a hidden run draws 350 a second, and the Escape that closed the menu then paused the game behind it)
        bool g_menuWasOpen = false;
        float g_panelAlpha = 0.86f;
        // [sa] touch (ui/menu_touch.h): the pointer's taps / drags, whether the list follows the selection (keys) or was
        // scrolled by a drag, and where the category chips were drawn last frame
        ui::touchmenu::Gesture g_gesture;
        bool g_follow = true;
        ui::helpcard::State g_helpCard; // [sa] the highlighted row's whole help over the rows (ui/help_card.h, as in F2)
        // the shared list scroll (ui/list_scroll.h): the tab rail's position, the category chips' (sideways), and the sizes they
        // were last drawn at (a changed Menu size brings the selection back into view)
        float g_railOff = 0.0f, g_railFs = 0.0f, g_pageFs = 0.0f;
        std::string g_railTab;
        float g_chipOff = 0.0f, g_chipContentW = 0.0f, g_chipViewW = 0.0f;
        int g_chipLast = -1;
        ui::touchmenu::Rect g_chipRegion;
        std::vector<std::pair<ui::touchmenu::Rect, int>> g_chipHits;
        std::string g_shellInfo; // `trainer menu` (tests): the shell's plan
        std::mutex g_gotoMx; // [uipolish2] `trainer goto`
        std::string g_gotoPath, g_auditDump;
        std::atomic<bool> g_audit{false}; // `trainer rows` asked: drawPanel keeps a dump of the rows
        std::string g_panelHelp; // [uipolish2] the help line drawn last (`trainer menu`, tests)
        std::string g_panelInfo; // `trainer menu` (tests): where the rows and the selected row's controls are (fractions)

        struct MenuVals
        {
            int health = 100, armour = 100, money = 10000, wanted = 3, hour = 12, minute = 0, ammo = 250, rawVeh = 411, rawPed = 0, rawSkin = 0;
            bool freeze = false;
        } g_mv;

        // [sa] the last places picked from the lists (Teleport page, "recent"): newest first, three at most
        struct RecentPlace
        {
            std::string name;
            float x, y, z;
            int interior;
        };
        std::vector<RecentPlace> g_recent;
        void noteRecent(const places::Place &p)
        {
            g_recent.erase(std::remove_if(g_recent.begin(), g_recent.end(), [&](const RecentPlace &r) { return r.name == p.name; }), g_recent.end());
            g_recent.insert(g_recent.begin(), RecentPlace{p.name, p.x, p.y, p.z, p.interior});
            if (g_recent.size() > 3)
                g_recent.resize(3);
        }

        using sa_util::lower; // std::tolower byte by byte (util/str.h)
        std::vector<std::string> regionNames()
        {
            std::vector<std::string> r;
            for (const places::Place &p : places::all())
                if (std::find(r.begin(), r.end(), p.region) == r.end())
                    r.push_back(p.region);
            return r;
        }
        void adjust(int &v, int step, int lo, int hi, int dir) { v = std::clamp(v + step * dir, lo, hi); }

        const char *levelTitle(const Level &l)
        {
            switch (l.id)
            {
            case Lv::Root: return "Tools";
            case Lv::Player: return "Player";
            case Lv::Vehicle: return "Vehicle";
            case Lv::VehicleList: return "Spawn";
            case Lv::Peds: return "Pedestrians";
            case Lv::Skin: return "Skin";
            case Lv::Weapons: return "Weapons";
            case Lv::Teleport: return "Teleport";
            case Lv::TeleportList: return "Places";
            case Lv::World: return "World / Time";
            case Lv::Weather: return "Weather";
            case Lv::Misc: return "Misc / Debug";
            case Lv::Cheats: return "Cheats";
            case Lv::Status: return "Status";
            case Lv::Coop: return "Two players";
            case Lv::Settings: return "Settings";
            case Lv::Ext: return world::pageTitle(l.arg & 0xFF);
            case Lv::Tuning: return vehicle::pageTitle(l.arg);
            case Lv::Experimental: return quest::pageTitle(l.arg);
            case Lv::Mods: return menu::modsTitle(l.arg);
            case Lv::Cleo: return "CLEO scripts";
            }
            return "";
        }
        // the lists with category chips (sa_trainer_pick.inc)
        int chipKind(Lv id) { return id == Lv::VehicleList ? PK_Veh : id == Lv::Peds || id == Lv::Skin ? PK_Ped : id == Lv::Weapons ? PK_Wep : -1; }
        // row 0 there is the Model id / Ammo number; [sa] on the Weapons page row 1 opens the Ammo set (when the world tools are on)
        int firstItemRow(Lv id) { return id == Lv::Experimental ? (quest::g_confirmed ? 0 : 6) : id == Lv::Peds ? 1 : id == Lv::Skin ? 3 : id == Lv::Weapons ? (world::enabled() ? 2 : 1) : 0; }
        // [sa] the Mods tab's first page has chips too (category), unless SA_MODMGR_NEWUI=0
        int chipKindOf(const Level &l)
        {
            if (l.id == Lv::Mods && l.arg == menu::kModsHome && menu::modChipCount() > 1)
                return PK_Mod;
            if (l.id == Lv::Skin && l.arg == 1) // the mod peds page has no categories
                return -1;
            // [sa] docs/UX_MENUS.md "Tuning categories": the garage's own page, while a session runs (ui.tune_chips)
            if (l.id == Lv::Tuning && l.arg == vehicle::PageTuning)
                return ui::menufit::tuneChipsOn() && !vehicle::garageChips().empty() ? PK_Tune : -1;
            return chipKind(l.id);
        }
        // after a category change the cursor goes to the first mod of the list (the install / reload rows come first on that page)
        int firstRowAfterChip(const Level &l, const std::vector<Row> &rows)
        {
            if (chipKindOf(l) == PK_Mod)
                for (size_t i = 0; i < rows.size(); ++i)
                    if (rows[i].kind == Row::Toggle)
                        return static_cast<int>(i);
            return firstItemRow(l.id);
        }
        int visRows(const Level &l) { return chipKindOf(l) >= 0 ? 9 : 12; }
        void push(Lv id, int arg = 0)
        {
            Level l;
            l.id = id;
            l.arg = arg;
            l.sel = firstItemRow(id);
            g_stack.push_back(l);
        }

        // ---- [sa] the unified menu (ui/unified_nav.h): one window, tabs on a rail at the left. The stack's first
        // level is the tab's page and Backspace on it hands the focus to the rail ----
        ui::unified::Nav g_nav;
        unsigned g_navGen = ~0u;
        bool g_tabsReady = false;
        // the narrow layout (and the compact pages, ui/unified_nav.h) show the rail or the page, not both: the page's back button at
        // its first level opens the rail
        bool narrowToRail()
        {
            return g_stack.size() <= 1 && !g_nav.railFocus() &&
                   !ui::unified::plan(ui::theme::bodySize(1.0f), ui::touchmenu::touchMode(), false).showRail;
        }
        // the control channel's `trainer open TAB` / `trainer tab ...` run on another thread: they leave a note the frame picks up
        std::mutex g_cmdMutex;
        std::string g_cmdTab, g_cmdFocus;
        void cmdNav(const std::string &tab, const std::string &focus)
        {
            std::lock_guard<std::mutex> lock(g_cmdMutex);
            if (!tab.empty())
                g_cmdTab = tab;
            if (!focus.empty())
                g_cmdFocus = focus;
        }
        void closeMenu()
        {
            padchord::clearOpenedByChord(); // [sa] the pad gets the game back
            g_open = false;
            g_helpCard.open = false;
            g_nav.close();
        }
        // the first level of a tab
        Level tabRootLevel(const std::string &tab)
        {
            Level l;
            l.id = tab == "vehicle" ? Lv::Vehicle
                   : tab == "weapons"      ? Lv::Weapons
                   : tab == "world"        ? Lv::World
                   : tab == "teleport"     ? Lv::Teleport
                   : tab == "coop"         ? Lv::Coop
                   : tab == "experimental" ? Lv::Experimental
                   : tab == "mods"         ? Lv::Mods
                   : tab == "cleo"         ? Lv::Cleo
                   : tab == "settings"     ? Lv::Settings
                   : tab == "tools"        ? Lv::Root
                                           : Lv::Player;
            l.arg = l.id == Lv::Experimental ? static_cast<int>(quest::kHome) : 0;
            l.sel = firstItemRow(l.id);
            return l;
        }
        void resetStack()
        {
            g_stack.clear();
            g_stack.push_back(tabRootLevel(g_nav.tab()));
            g_navGen = g_nav.generation();
        }
        // what a Link tab does (the rail's Enter / a tap on it)
        void activateTab(const std::string &id)
        {
            (void)id; // no Link tab now (the Reports tab became the Tools page)
        }
        void ensureTabs()
        {
            if (g_tabsReady)
                return;
            g_tabsReady = true;
            menu::registerEntries();
            menu::setCloseHook([] { closeMenu(); });
            menu::setToolsCloseHook([] { closeMenu(); });
            using ui::unified::Tab;
            using ui::unified::TabKind;
            std::vector<Tab> t;
            auto add = [&](const char *id, const char *title, const char *group, const char *help, const char *key, TabKind k, std::function<bool()> avail) {
                t.push_back({id, title, group, help, key, k, std::move(avail)});
            };
            add("player", "Player", "Game", "Health, armour, money, the wanted level, no-clip and other things about CJ.", "", TabKind::Page, nullptr);
            add("vehicle", "Vehicle", "Game", "Spawn vehicles, the tuning garage and tools for the car you sit in.", "", TabKind::Page, nullptr);
            add("weapons", "Weapons", "Game", "Give yourself any weapon with the ammunition you choose.", "", TabKind::Page, nullptr);
            add("world", "World", "Game", "Time, weather, pedestrians, the free camera, the game's own cheats and the status readout.", "", TabKind::Page, nullptr);
            add("teleport", "Teleport", "Game", "Go to a saved place, a city or interior, or the map marker. Save where you are.", "", TabKind::Page, nullptr);
            add("coop", "Two players", "Game", "A second player on the second controller: start, end and the controller mode.", "", TabKind::Page, nullptr);
            add("experimental", "Experimental", "Game", "Risky tools: replay a story mission. A backup of your saves is made first.", "", TabKind::Page, [] { return quest::enabled(); });
            add("mods", "Mods", "Add-ons", "The mods folder: switch mods on and off, install, reload, see conflicts and the load order.", "", TabKind::Page,
                [] { return modmgr::available(); });
            add("cleo", "CLEO", "Add-ons", "Script threads of the enabled mods: which run, start and stop them, reload.", "", TabKind::Page,
                [] { return cleo::menuEnabled(); });
            add("tools", "Tools", "More", "Report a problem, capture, screenshot, video, debug overlay, performance log, and the keys that start them.", "", TabKind::Page, nullptr);
            add("settings", "Settings", "More", "The menu's own options, and the full settings menu (F2).", "F2", TabKind::Page, nullptr);
            ui::unified::setTabs(std::move(t));
        }
        // the keys the rail's entries show follow the rebinding in F2 > Keyboard & mouse
        void refreshTabKeys()
        {
            static int lastMenu = -1, lastReport = -1, lastMode = -1;
            const int mk = settings::value("controls.menu_key"), rk = settings::value("controls.report_key") + 1000 * settings::value("controls.tool_keys");
            if (mk == lastMenu && rk == lastReport && lastMode == 0)
                return;
            lastMenu = mk, lastReport = rk, lastMode = 0;
            std::vector<ui::unified::Tab> t = ui::unified::tabs();
            for (ui::unified::Tab &x : t)
            {
                if (x.id == "settings")
                    x.key = mk > 0 ? platform::keyName(mk) : "";
                if (x.id == "tools") // the tab shows the report page's key only when the player bound one
                    x.key = toolkeys::toolKeyLabel(toolkeys::Tool::Report);
            }
            ui::unified::setTabs(std::move(t));
        }

        Row sub(const char *label, Lv id, int arg = 0)
        {
            Row r;
            r.kind = Row::Sub;
            r.label = label;
            r.enter = [id, arg] { push(id, arg); };
            return r;
        }
        Row toggle(const char *label, bool on, std::function<void()> flip)
        {
            Row r;
            r.kind = Row::Toggle;
            r.label = label;
            r.on = on;
            r.enter = r.left = r.right = std::move(flip);
            return r;
        }
        Row action(const std::string &label, std::function<void()> f, std::string value = "")
        {
            Row r;
            r.label = label;
            r.value = std::move(value);
            r.enter = std::move(f);
            return r;
        }
        Row info(const char *label, std::string value)
        {
            Row r;
            r.kind = Row::Info;
            r.label = label;
            r.value = std::move(value);
            return r;
        }
        // a number: Left / Right change it, Enter (when `apply` is set) applies it
        Row number(const char *label, int &v, int step, int lo, int hi, std::function<void()> apply = nullptr)
        {
            Row r;
            r.kind = Row::Adjust;
            r.label = label;
            r.value = std::to_string(v);
            int *p = &v;
            r.left = [=] { adjust(*p, step, lo, hi, -1); };
            r.right = [=] { adjust(*p, step, lo, hi, +1); };
            r.enter = std::move(apply);
            return r;
        }

        // [sa] rows of the world tools module turned into panel rows; a Sub row opens one of its pages (Lv::Ext)
        void addWorldRows(std::vector<Row> &rows, std::vector<world::Row> &&wr, Lv subLv = Lv::Ext)
        {
            for (world::Row &w : wr)
            {
                Row r;
                r.kind = static_cast<Row::Kind>(w.kind);
                r.label = std::move(w.label);
                r.value = std::move(w.value);
                r.on = w.on;
                if (w.kind == world::Row::Sub && w.page >= 0)
                {
                    const int a = w.page | (w.arg << 8);
                    const int pg = w.page;
                    r.enter = [a, subLv, pg, f = std::move(w.enter)] {
                        if (f) // [sa] a row that notes which mod / thing the page is about before it opens
                            f();
                        push(subLv, subLv == Lv::Ext || subLv == Lv::Mods ? a : pg);
                    };
                }
                else if (w.kind == world::Row::Toggle && w.page >= 0 && subLv == Lv::Mods)
                {
                    // [sa] a mod in F5 > Mods: the switch flips (`enter`), the row / the chevron / Enter open its page (`open`)
                    const int a = w.page | (w.arg << 8);
                    r.enter = std::move(w.enter);
                    r.open = [a, f = std::move(w.open)] {
                        if (f)
                            f();
                        push(Lv::Mods, a);
                    };
                }
                else if (w.back)
                    r.enter = [f = std::move(w.enter)] {
                        if (f)
                            f();
                        if (g_stack.size() > 1)
                            g_stack.pop_back();
                    };
                else
                    r.enter = std::move(w.enter);
                r.left = std::move(w.left);
                r.right = std::move(w.right);
                r.help = std::move(w.help);
                r.sub = std::move(w.sub);
                r.marks = std::move(w.marks);
                r.stripe = w.stripe;
                if (!r.open)
                    r.open = std::move(w.open);
                r.longName = w.longName;
                r.wholeSub = w.wholeSub;
                r.indent = w.indent;
                rows.push_back(std::move(r));
            }
        }
        std::vector<world::Row> worldRowsOf(void (*fn)(std::vector<world::Row> &))
        {
            std::vector<world::Row> v;
            fn(v);
            return v;
        }

        // Fills `rows` for the level. List rows carry only `item`; the level decides what Enter does with it (listEnter).
        void buildRows(const Level &lv, std::vector<Row> &rows, const Status &s)
        {
            rows.clear();
            auto itemRows = [&](const std::vector<lists::Item> &items, bool cat) {
                for (const lists::Item &it : items)
                {
                    Row r;
                    r.label = it.name;
                    if (cat && it.cat && it.cat[0])
                        r.value = it.cat;
                    r.item = it.id;
                    rows.push_back(std::move(r));
                }
            };
            auto chipRows = [&](int k) {
                const int chip = currentChip(k);
                for (int i : pkRows(k, chip))
                {
                    const lists::Item &it = pkItems(k)[static_cast<size_t>(i)];
                    Row r;
                    r.label = it.name;
                    r.value = pkValue(k, it, chip);
                    r.item = it.id;
                    rows.push_back(std::move(r));
                }
            };
            switch (lv.id)
            {
            case Lv::Root: // the Tools tab's page (sa_menu_tools.cpp); the report page itself lives in sa_diag.cpp
            {
                std::vector<world::Row> tr;
                menu::toolsRows(tr);
                addWorldRows(rows, std::move(tr), Lv::Mods);
                break;
            }
            case Lv::Player:
                rows.push_back(toggle("God mode", g_p.god.load(), [] {
                    g_p.god = !g_p.god.load();
                    toast(g_p.god.load() ? "God mode on" : "God mode off");
                }));
                plRowsTop(rows, s); // infinite armour, regeneration (sa_trainer_player.inc)
                rows.push_back(toggle("No-clip", g_p.noclip.load(), [] { setNoclip(!g_p.noclip.load()); }));
                if (skinEnabled())
                    rows.push_back(sub("Skin (player model)", Lv::Skin)), rows.back().help = "Play as another pedestrian (any ped model, mod peds too) and back to CJ. Not in a vehicle."; // [sa] sa_trainer.cpp changeSkin
                rows.push_back(action("Refill health and armour", [] {
                    setHealth(100.0f);
                    setArmour(100.0f);
                }));
                rows.push_back(number("Health", g_mv.health, 10, 0, 1000, [] { setHealth(static_cast<float>(g_mv.health)); }));
                rows.push_back(number("Armour", g_mv.armour, 10, 0, 100, [] { setArmour(static_cast<float>(g_mv.armour)); }));
                rows.push_back(number("Money amount", g_mv.money, 1000, 0, 99999999));
                rows.push_back(action("Give money", [] { setMoney(g_mv.money, true); }));
                rows.push_back(action("Take money", [] { setMoney(-g_mv.money, true); }));
                rows.push_back(action("Set money to the amount", [] { setMoney(g_mv.money, false); }, std::to_string(s.money)));
                plRowsBottom(rows, s); // wanted level, never wanted, unstick, eject, speed, nearest vehicle
                break;
            case Lv::Vehicle:
                rows.push_back(sub("Spawn a vehicle", Lv::VehicleList));
                rows.push_back(toggle("Sit in the driver's seat", g_driveIn, [] { setDriveIn(!g_driveIn); }));
                rows.push_back(number("Model id", g_mv.rawVeh, 1, 400, 611, [] { spawnVehicle(g_mv.rawVeh, nullptr, g_driveIn); }));
                rows.push_back(sub("Tuning garage", Lv::Tuning, vehicle::PageTuning)); // [sa] sa_trainer_vehicle.h
                rows.push_back(sub("Vehicle tools", Lv::Tuning, vehicle::PageTools));
                break;
            case Lv::Tuning:
            {
                std::vector<vehicle::Row> vr;
                vehicle::rows(lv.arg, vr, chipKindOf(lv) == PK_Tune ? chipName(PK_Tune, currentChip(PK_Tune)) : std::string());
                for (vehicle::Row &x : vr)
                {
                    Row r;
                    r.kind = static_cast<Row::Kind>(x.kind);
                    r.label = std::move(x.label);
                    r.value = std::move(x.value);
                    r.on = x.on;
                    r.left = std::move(x.left);
                    r.right = std::move(x.right);
                    r.enter = x.sub >= 0 ? std::function<void()>([p = x.sub] { push(Lv::Tuning, p); }) : std::move(x.enter);
                    rows.push_back(std::move(r));
                }
                break;
            }
            case Lv::VehicleList:
                chipRows(PK_Veh);
                break;
            case Lv::Peds:
                rows.push_back(number("Model id", g_mv.rawPed, 1, 0, 311, [] { spawnPed(g_mv.rawPed); }));
                chipRows(PK_Ped);
                break;
            case Lv::Skin:
            {
                // rows 0-2 are the header (firstItemRow); the list follows: the stock peds with the category chips, or the mod peds
                rows.push_back(action("Reset to CJ", [] { changeSkin(0); }, playerSkinNow() == 0 ? "now" : ""));
                rows.back().help = "Turns you back into CJ and rebuilds him from his clothes.";
                const int now = playerSkinNow();
                rows.push_back(number("Model id", g_mv.rawSkin, 1, 0, 311, [] { changeSkin(g_mv.rawSkin); }));
                rows.back().value += fmt<256>("  (now %d)", now);
                rows.back().help = "A ped model by its number (0 is CJ). Left / Right change it, Enter makes you that ped. Not in a vehicle.";
                if (lv.arg == 0)
                    rows.push_back(sub("Mod peds (new ids)", Lv::Skin, 1)), rows.back().help = "The new peds mods add: Enter on one makes you that ped.";
                else
                    rows.push_back(sub("Stock peds", Lv::Skin, 0)), rows.back().help = "Back to the game's own pedestrians, by category.";
                if (lv.arg == 0)
                    chipRows(PK_Ped);
                else
                    for (const gtasa::newids::NewModel &m : gtasa::newids::models())
                        if (m.kind == "ped" && (m.ideId >= 0 || m.virtualId >= 0))
                        {
                            Row r;
                            r.label = m.name;
                            r.value = m.pc ? "PC model" : "";
                            r.item = m.ideId >= 0 ? m.ideId : m.virtualId;
                            rows.push_back(std::move(r));
                        }
                break;
            }
            case Lv::Weapons:
                rows.push_back(number("Ammo", g_mv.ammo, 50, 1, 9999));
                if (world::enabled())
                    rows.push_back(sub("Ammo set (your weapons)", Lv::Ext, world::kAmmoSet));
                chipRows(PK_Wep);
                break;
            case Lv::Teleport:
            {
                // Top to bottom: where you are, save it, the saved places, the recent ones, the map marker, the regions, then More.
                rows.push_back(info("You are at", fmt<256>("%.0f  %.0f  %.0f%s", s.pos[0], s.pos[1], s.pos[2], rdu(addr::kCurrArea) & 0xFFu ? "  (inside)" : "")));
                rows.back().help = "Your position on the map (x, y, height). Save this position keeps it.";
                addWorldRows(rows, worldRowsOf(world::teleportTopRows)); // [sa] Save this position, the saved places, Edit saved places
                for (const RecentPlace &rp : g_recent)
                {
                    Row r = action(rp.name, [rp] { teleport(rp.x, rp.y, rp.z, nullptr, rp.name.c_str(), rp.interior); });
                    r.value = "recent";
                    r.help = "A place you went to lately. Enter moves you there again.";
                    rows.push_back(std::move(r));
                }
                rows.push_back(action("Teleport to the map marker", [] { plTeleportMarker(); })); // [sa] the marker set on the pause menu map
                rows.back().help = "Moves you to the marker you set on the pause menu map. Does nothing without one.";
                const std::vector<std::string> regions = regionNames();
                auto rank = [](const std::string &n) {
                    static const char *const kOrder[] = {"Los Santos", "San Fierro", "Las Venturas", "Countryside / desert", "Airports", "Safehouses", "Interiors", "Two-player markers"};
                    for (size_t k = 0; k < std::size(kOrder); ++k)
                        if (n == kOrder[k])
                            return static_cast<int>(k);
                    return 100;
                };
                std::vector<size_t> ord(regions.size());
                for (size_t i = 0; i < ord.size(); ++i)
                    ord[i] = i;
                std::stable_sort(ord.begin(), ord.end(), [&](size_t x, size_t y) { return rank(regions[x]) < rank(regions[y]); });
                for (const size_t i : ord)
                {
                    int n = 0;
                    for (const places::Place &p : places::all())
                        n += regions[i] == p.region;
                    Row r = sub("", Lv::TeleportList, static_cast<int>(i));
                    r.label = regions[i];
                    r.value = fmt<64>("%d places", n);
                    r.help = regions[i] == "Interiors"      ? "Shops, gyms and houses you can step into. The place's interior loads when you arrive."
                             : regions[i] == "Airports"     ? "The airports of all three cities and the desert."
                             : regions[i] == "Safehouses"   ? "Your safehouses. Enter on one moves you to its door."
                             : regions[i] == "Two-player markers" ? "Meeting spots for testing two players."
                                                            : "The places in " + regions[i] + ". Pick one and Enter moves you there.";
                    rows.push_back(std::move(r));
                }
                {
                    Row r = sub("All places", Lv::TeleportList, -1);
                    r.value = fmt<64>("%zu, A to Z", places::all().size());
                    r.help = "Every place of every region in one list, sorted by name.";
                    rows.push_back(std::move(r));
                }
                addWorldRows(rows, worldRowsOf(world::teleportMoreRows)); // [sa] Mod places
                rows.push_back(action("Mark this spot", [s] {
                    std::memcpy(g_ui.saved, s.pos, sizeof g_ui.saved);
                    g_ui.savedInterior = static_cast<int>(rdu(addr::kCurrArea) & 0xFFu); // [sa] going back selects that interior again
                    g_ui.haveSaved = true;
                    toast("Spot marked");
                }));
                rows.back().help = "A quick spot to return to. Gone when the game closes.";
                Row back = action("Return to the marked spot", [] {
                    if (g_ui.haveSaved)
                        teleport(g_ui.saved[0], g_ui.saved[1], g_ui.saved[2], nullptr, "marked spot", g_ui.savedInterior);
                    else
                        toast("No spot marked yet");
                });
                back.value = g_ui.haveSaved ? "set" : "none";
                back.help = "Moves you back to the spot you marked with Mark this spot.";
                rows.push_back(std::move(back));
                break;
            }
            case Lv::TeleportList:
            {
                const std::vector<std::string> regions = regionNames();
                const auto &all = places::all();
                std::vector<size_t> order(all.size()); // alphabetical
                for (size_t i = 0; i < order.size(); ++i)
                    order[i] = i;
                std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return lower(all[a].name) < lower(all[b].name); });
                for (const size_t i : order)
                {
                    if (lv.arg >= 0 && (lv.arg >= static_cast<int>(regions.size()) || regions[lv.arg] != all[i].region))
                        continue;
                    Row r;
                    r.label = all[i].name;
                    r.value = lv.arg < 0 ? all[i].region : (all[i].approx ? "approx." : "");
                    r.item = static_cast<int>(i);
                    rows.push_back(std::move(r));
                }
                break;
            }
            case Lv::World:
                // the World tab: weather, pedestrians and the camera / debug page
                {
                    rows.push_back(sub("Weather", Lv::Weather));
                    rows.push_back(sub("Pedestrians", Lv::Peds));
                    if (world::enabled())
                        rows.push_back(sub("People (nearest / aimed)", Lv::Ext, world::kPeople));
                    rows.push_back(sub("Camera, cheats and debug", Lv::Misc));
                }
                rows.push_back(info("Clock now", fmt<256>("%02d:%02d", s.hh, s.mm)));
                rows.push_back(number("Hour", g_mv.hour, 1, 0, 23));
                rows.push_back(number("Minute", g_mv.minute, 5, 0, 59));
                rows.push_back(toggle("Freeze the clock", g_mv.freeze, [] { g_mv.freeze = !g_mv.freeze; }));
                rows.push_back(action("Apply the time", [] { setTime(g_mv.hour, g_mv.minute, g_mv.freeze); }));
                rows.push_back(action("Let the clock run again", [] {
                    g_mv.freeze = false;
                    g_p.freezeClock = false;
                    world::onClockSet(0, 0, false);
                    toast("Clock running");
                }));
                addWorldRows(rows, worldRowsOf(world::worldRows)); // [sa] Clear the area
                break;
            case Lv::Weather:
                rows.push_back(action("Normal weather cycle", [] {
                    setWeather(-1);
                    world::onWeatherPicked(-1);
                }));
                addWorldRows(rows, worldRowsOf(world::weatherRows)); // [sa] Lock the weather
                itemRows(lists::weather(), false);
                break;
            case Lv::Misc:
            {
                Row fc = toggle("Free camera", g_p.freecam.load(), [] { setFreecam(!g_p.freecam.load()); });
                if (!g_origCam)
                    fc.kind = Row::Info, fc.value = "unavailable";
                rows.push_back(std::move(fc));
                rows.push_back(sub("Original cheats", Lv::Cheats));
                rows.push_back(sub("Status", Lv::Status));
                addWorldRows(rows, worldRowsOf(world::miscRows)); // [sa] Disable screen fading
                break;
            }
            case Lv::Cheats:
                itemRows(lists::cheats(), true);
                break;
            case Lv::Status:
                rows.push_back(info("Position", fmt<256>("%.0f  %.0f  %.0f", s.pos[0], s.pos[1], s.pos[2])));
                rows.push_back(info("Heading", fmt<256>("%.0f deg", s.heading * 57.29578f)));
                rows.push_back(info("Health / armour", fmt<256>("%.0f / %.0f", s.health, s.armour)));
                rows.push_back(info("Money", std::to_string(s.money)));
                rows.push_back(info("Wanted", std::to_string(s.wanted)));
                rows.push_back(info("Vehicle model", s.veh ? std::to_string(s.vehModel) : "none"));
                rows.push_back(info("Speed", fmt<256>("%.0f km/h", s.speedKmh)));
                rows.push_back(info("Clock", fmt<256>("%02d:%02d", s.hh, s.mm)));
                rows.push_back(info("Two players", coop::modeShort() + (coop::playerTwoActive() ? ", P2 on" : ""))); // [sa]
                break;
            case Lv::Coop: // [sa] two-player mode: start / end without the red marker, the controller mode (sa_coop.h)
            {
                rows.push_back(info("Pads", coop::padsText()));
                rows.push_back(info("Player 2", coop::playerTwoActive() ? "playing" : "none"));
                rows.push_back(action("Start co-op now (player 2 beside CJ)", [] { coop::startNow([](const std::string &t) { toast(t, true, 5.0f); }); }));
                rows.push_back(action("End co-op", [] { coop::endNow([](const std::string &t) { toast(t, true, 5.0f); }); }));
                Row m = info("Controller mode", "");
                m.kind = Row::Adjust;
                static const int kModes[] = {3, 0, 1, 2};
                static const char *kNames[] = {"Auto", "Shared", "Two players", "Swapped"};
                int at = 0;
                for (int i = 0; i < 4; ++i)
                    if (kModes[i] == settings::value("controls.pad_roles"))
                        at = i;
                m.value = at == 0 ? coop::modeShort() : kNames[at];
                m.left = [at] { settings::set("controls.pad_roles", kModes[(at + 3) % 4]); };
                m.right = [at] { settings::set("controls.pad_roles", kModes[(at + 1) % 4]); };
                m.enter = m.right;
                m.tapApply = false; // Enter steps it; a tap on its label does not
                rows.push_back(std::move(m));
                {
                    const std::vector<std::string> regions = regionNames();
                    const auto it = std::find(regions.begin(), regions.end(), std::string("Two-player markers"));
                    if (it != regions.end())
                        rows.push_back(sub("Go to a two-player marker", Lv::TeleportList, static_cast<int>(it - regions.begin())));
                }
                break;
            }
            case Lv::Experimental:
            {
                std::vector<world::Row> qr;
                quest::buildPage(lv.arg, qr);
                addWorldRows(rows, std::move(qr), Lv::Experimental);
                break;
            }
            case Lv::Ext:
            {
                std::vector<world::Row> wr;
                world::buildPage(lv.arg & 0xFF, lv.arg >> 8, wr);
                addWorldRows(rows, std::move(wr));
                break;
            }
            case Lv::Mods:
            {
                std::vector<world::Row> mr;
                menu::modsRows(lv.arg, mr);
                addWorldRows(rows, std::move(mr), Lv::Mods);
                break;
            }
            case Lv::Cleo:
            {
                std::vector<world::Row> cr;
                menu::cleoRows(cr);
                addWorldRows(rows, std::move(cr), Lv::Cleo);
                break;
            }
            case Lv::Settings:
            {
                rows.push_back(action("All settings (F2)", [] {
                    closeMenu();
                    ui::openSettingsMenu("");
                }));
                if (keymap::controlsPageOn()) // [sa] CONTROLS PAGE: keys, mouse and pad remap on one page (docs/UX_MENUS.md "Controls page")
                    rows.push_back(action("Controls (keys, mouse, pad)", [] {
                        closeMenu();
                        keymap::view::openFromTrainer("settings");
                    }));
                rows.push_back(toggle("Toast messages", g_toastsOn.load(), [] { g_toastsOn = !g_toastsOn.load(); }));
                rows.push_back(toggle("Trainer beep", beepEnabled(), [] { settings::set("audio.trainer_beep", beepEnabled() ? 0 : 1); }));
                static int opacity = 86;
                Row o = number("Panel opacity", opacity, 5, 40, 100);
                o.value += " %";
                auto oL = o.left, oR = o.right;
                o.left = [oL] { oL(); g_panelAlpha = static_cast<float>(opacity) / 100.0f; };
                o.right = [oR] { oR(); g_panelAlpha = static_cast<float>(opacity) / 100.0f; };
                rows.push_back(std::move(o));
                Row z; // the one size of every menu (ui.scale)
                z.kind = Row::Adjust;
                z.label = "Menu size";
                z.value = std::to_string(settings::value("ui.scale")) + " %";
                z.left = [] { ui::touchmenu::stepMenuSize(-1); };
                z.right = [] { ui::touchmenu::stepMenuSize(1); };
                z.enter = z.right;
                rows.insert(rows.begin() + 1, std::move(z));
                rows.push_back(action("Close the menu", [] { closeMenu(); }));
                break;
            }
            }
        }

        // what Enter does on a list row
        void listEnter(const Level &lv, const Row &r)
        {
            switch (lv.id)
            {
            case Lv::VehicleList: spawnVehicle(r.item, nullptr, g_driveIn); break;
            case Lv::Peds: spawnPed(r.item); break;
            case Lv::Skin: changeSkin(r.item); break;
            case Lv::Weapons: giveWeapon(r.item, g_mv.ammo); break;
            case Lv::Weather:
                setWeather(r.item);
                world::onWeatherPicked(r.item);
                break;
            case Lv::Cheats: applyCheat(r.item); break;
            case Lv::TeleportList:
            {
                const places::Place &pl = places::all()[static_cast<size_t>(r.item)];
                noteRecent(pl);
                teleportPlace(pl);
                break;
            }
            default: break;
            }
        }

#include "game/sa_trainer_help.inc" // [uipolish2] rowHelp(): the help line and the help panel

        // [sa] the text for a row: its own (mods, scripts), else the unified registry's entry, else uipolish2's table / generic sentence
        std::string helpText(const Level &lv, const Row &r)
        {
            if (!r.help.empty())
                return r.help;
            if (const ui::unified::Entry *e = ui::unified::findEntry(g_nav.tab(), r.label); e && !e->help.empty())
                return e->help;
            return rowHelp(lv, r);
        }
        // the unified menu's description panel replaces the help card beside the page; the in-page help line stays where the panel is not shown
        bool descriptionPanelShown()
        {
            return ui::unified::plan(ui::theme::bodySize(1.0f), ui::touchmenu::touchMode(), g_nav.railFocus()).showHelp;
        }

        // ---- drawing (own style: slate panel, amber accent, pill switches) ----
                using ui::theme::rgba; // r, g, b and a clamped to 0..1 as an ImU32 (ui/theme.h; was a file-local rgba())

        // [sa] the panel's geometry, shared by the drawing and the pointer (touch: rows a touch target high, as many as fit)
        struct PanelGeo
        {
            float fs, rowH, pad, w, headH, footH, x0, y0, chipH, bodyH, h, by, helpH;
            float subH = 0.0f; // [sa] what a two-line row (r.sub) adds to rowH
            int fit, shown;
        };
        PanelGeo panelGeo(const Level &lv, int nRows)
        {
            namespace tm = ui::touchmenu;
            const ImGuiViewport *vp = ImGui::GetMainViewport();
            const bool touch = tm::touchMode();
            PanelGeo g;
            // [uipolish] the shared text size (ui/theme.h: the screen's size, ui.scale), in the safe area
            const ui::theme::Metrics &m = ui::theme::metrics();
            const float availW = m.x1 - m.x0, availH = m.y1 - m.y0;
            g.fs = ui::theme::metrics().body;
            // [sa] docs/UX_MENUS.md: row height, padding, help lines and width from ui.menu_fit (compact or roomy rows)
            const ui::menufit::Style fst = ui::menufit::style();
            const ui::menufit::Sizes fz = ui::menufit::sizes(fst);
            g.rowH = tm::rowHeight(std::round(g.fs * fz.row));
            g.subH = std::round(ui::theme::snap(g.fs * 0.78f) * 1.35f);
            g.pad = std::round(g.fs * fz.pad);
            g.w = ui::menufit::pageWidth(ui::menufit::trainerNeed().value(), ui::menufit::widthUnit(g.fs), touch, availW);
            g.headH = std::round(g.fs * fz.head);
            if (touch)
                g.headH = std::max(g.headH, std::round(tm::targetSize() + 8.0f));
            g.footH = std::round(g.fs * fz.foot);
            // [uipolish2] a help line (two or three lines of text) under the list, as in the settings menu
            g.helpH = descriptionPanelShown() ? 0.0f : std::round(ui::theme::snap(g.fs * 0.84f) * 1.25f * static_cast<float>(fz.helpLines) + g.fs * 0.9f);
            g.x0 = m.x0 + availW * 0.025f;
            { // [sa] the page sits between the rail and the description panel
                const ui::unified::Plan pl = ui::unified::plan(g.fs, touch, g_nav.railFocus());
                g.x0 = pl.pageX0;
                g.w = pl.pageW;
            }
            g.y0 = std::max(m.y0 + availH * (touch ? 0.035f : 0.07f), vp->Pos.y + tm::topInset()); // below the touch top row
            const ui::menufit::Box sheet = ui::menufit::placeNow(g.fs); // [sa] an upright phone: a bottom sheet under the picture
            const bool bottom = sheet.place == ui::menufit::Place::Bottom;
            if (bottom)
                g.y0 = sheet.y0;
            g.chipH = chipKindOf(lv) >= 0 ? (touch ? std::round(tm::targetSize() + 6.0f) : std::round(g.fs * 2.0f)) : 0.0f;
            const float room = (bottom ? sheet.y1 : m.y1 - availH * 0.035f) - g.y0 - g.headH - g.chipH - g.footH - g.helpH - g.pad * 0.5f;
            g.fit = std::min(visRows(lv), std::max(1, static_cast<int>(room / g.rowH)));
            g.shown = bottom ? g.fit : std::min(g.fit, std::max(8, nRows)); // the sheet keeps its height
            g.bodyH = g.rowH * static_cast<float>(g.shown) + g.pad * 0.5f;
            g.h = g.headH + g.chipH + g.bodyH + g.helpH + g.footH;
            g.by = g.y0 + g.headH + g.chipH + g.pad * 0.25f;
            return g;
        }

        // [sa] phone layout (SA_MENU_ROWS_FIRST, ui/help_card.h): the help well of the highlighted row. A help too long for it shows
        // the whole sentences that fit and "more"; a tap / click on the well (Tab or Triangle where the page does not use them for
        // its categories) opens the card with the whole text over the rows. Not with the help panel beside (it has the whole text).
        ui::helpcard::Block helpBlockOf(const PanelGeo &g, const std::string &help, bool tabKey)
        {
            const float hy = g.y0 + g.headH + g.chipH + g.bodyH;
            const ui::touchmenu::Rect well{g.x0 + g.pad * 0.35f, hy + g.pad * 0.15f, g.x0 + g.w - g.pad * 0.35f, hy + g.helpH - g.pad * 0.15f};
            const ui::touchmenu::Rect text{g.x0 + g.pad, hy + g.fs * 0.45f, g.x0 + g.w - g.pad, hy + g.helpH - g.fs * 0.35f};
            return ui::helpcard::fitBlock(help, ui::theme::snap(g.fs * 0.84f), g.fs, well, text, g.helpH > 0.0f && ui::menufit::rowsFirstOn(), tabKey);
        }
        // the help well of the level's highlighted row (none while the rail has the keys: sel -1)
        ui::helpcard::Block selHelpBlock(const Level &lv, const std::vector<Row> &rows, const PanelGeo &g)
        {
            const bool has = lv.sel >= 0 && lv.sel < static_cast<int>(rows.size());
            return helpBlockOf(g, has ? helpText(lv, rows[static_cast<size_t>(lv.sel)]) : std::string(), chipKindOf(lv) < 0);
        }
        ui::helpcard::Card helpCardOf(const PanelGeo &g, const std::string &help)
        {
            const float hy = g.y0 + g.headH + g.chipH + g.bodyH;
            return ui::helpcard::cardIn({g.x0 + g.pad * 0.35f, g.by, g.x0 + g.w - g.pad * 0.35f, hy + g.helpH - g.pad * 0.15f}, ui::theme::snap(g.fs * 0.84f), g.pad, help);
        }

        // [sa] a row as the touch rules see it (ui/menu_touch.h)
        ui::touchmenu::Kind rowKind(const Row &r)
        {
            using K = ui::touchmenu::Kind;
            switch (r.kind)
            {
            case Row::Sub: return K::Sub;
            case Row::Toggle: return r.open ? K::ToggleGo : K::Toggle;
            case Row::Adjust: return r.enter && r.tapApply ? K::ValueAction : K::Value;
            case Row::Info: return K::Info;
            case Row::Item: return r.item >= 0 || r.enter ? K::Action : K::Info;
            }
            return K::Info;
        }
        // the list's window on the screen and its rows' layout (ui/list_scroll.h, the same helper as the settings menu and the rail)
        ui::touchmenu::Rect bodyRect(const PanelGeo &g) { return {g.x0, g.by, g.x0 + g.w, g.by + g.rowH * static_cast<float>(g.shown)}; }
        ui::touchmenu::RowRects rowRectsIn(const Row &r, float ry, float h, const PanelGeo &g, bool sel);
        float labelX(const Row &r, const PanelGeo &g) { return g.x0 + g.pad + 2.0f + static_cast<float>(r.indent) * g.fs * 1.1f; }
        // [sa] a name from the player's files (a mod, a script, a place) is shown whole: it wraps where the controls begin (as
        // laid out for the selected row, so selecting changes no height) and the row grows
        float labelWidth(const Row &r, const PanelGeo &g)
        {
            return std::max(g.fs * 4.0f, rowRectsIn(r, 0.0f, g.rowH, g, true).labelRight - g.fs * 0.3f - labelX(r, g));
        }
        float wrapExtra(const std::string &s, float size, float width) // what the wrapped lines after the first add
        {
            return std::max(0.0f, std::round(ImGui::GetFont()->CalcTextSizeA(size, 1e9f, width, s.c_str()).y - size));
        }
        float nameExtra(const Row &r, const PanelGeo &g) { return r.longName ? wrapExtra(r.label, g.fs, labelWidth(r, g)) : 0.0f; }
        float subExtra(const Row &r, const PanelGeo &g)
        {
            return r.wholeSub && !r.sub.empty() ? wrapExtra(r.sub, ui::theme::snap(g.fs * 0.82f), labelWidth(r, g)) : 0.0f;
        }
        float rowHt(const Row &r, const PanelGeo &g) { return g.rowH + (r.sub.empty() ? 0.0f : g.subH) + nameExtra(r, g) + subExtra(r, g); }
        const ui::list::Layout &rowLayout(const PanelGeo &g, const std::vector<Row> &rows)
        {
            static ui::list::Layout l;
            bool tall = false;
            for (const Row &r : rows)
                tall = tall || rowHt(r, g) != g.rowH;
            if (!tall)
            {
                l.uniform(static_cast<int>(rows.size()), g.rowH);
                return l;
            }
            l.clear();
            for (const Row &r : rows)
                l.add(rowHt(r, g));
            return l;
        }
        ui::touchmenu::RowRects rowRectsIn(const Row &r, float ry, float h, const PanelGeo &g, bool sel)
        {
            namespace tm = ui::touchmenu;
            const bool touch = tm::touchMode();
            const tm::Kind k = rowKind(r);
            ImFont *font = ImGui::GetFont();
            float vw = 0.0f;
            if (!r.value.empty())
                vw = font->CalcTextSizeA(ui::theme::snap(k == tm::Kind::Value || k == tm::Kind::ValueAction ? g.fs : g.fs * 0.84f), 1e9f, 0.0f, r.value.c_str()).x;
            if (k == tm::Kind::Value || k == tm::Kind::ValueAction)
                vw = std::max(vw, g.fs * 3.0f); // the arrows stay put while the number grows
            return tm::layoutRow(k, g.x0 + g.pad * 0.35f, ry, g.x0 + g.w - g.pad * 1.0f, ry + h - 2.0f, g.fs, tm::targetSize(), vw, touch || sel,
                                 touch && sel && (k == tm::Kind::Action || k == tm::Kind::ValueAction));
        }
        ui::touchmenu::RowRects rowRects(const Row &r, float ry, const PanelGeo &g, bool sel) { return rowRectsIn(r, ry, rowHt(r, g), g, sel); }

        // [sa] docs/UX_MENUS.md: the page's content width for the fitted panel (ui.menu_fit): the widest row with its controls at the
        // size it is drawn, and the header's title with its buttons; kept per page (ui::menufit::Need)
        void noteNeed(const std::vector<Row> &rows, const Level &lv)
        {
            ui::menufit::Need &need = ui::menufit::trainerNeed();
            need.begin(g_nav.tab() + fmt<64>("/%d/%d/%d", static_cast<int>(g_stack.size()), static_cast<int>(lv.id), lv.arg));
            PanelGeo g = panelGeo(lv, static_cast<int>(rows.size()));
            g.x0 = 0.0f;
            g.w = 100000.0f; // the controls sit at the right: their room is what is left of the label
            ImFont *font = ImGui::GetFont();
            for (const Row &r : rows)
            {
                const ui::touchmenu::RowRects rr = rowRects(r, 0.0f, g, true);
                const float controls = g.w - (rr.labelRight - g.fs * 0.3f);
                need.add(g.pad + 2.0f + font->CalcTextSizeA(g.fs, 1e9f, 0.0f, r.label.c_str()).x + controls + g.fs * 0.3f);
            }
            if (chipKindOf(lv) == PK_Tune) // [sa] the garage's few chips fit in the page (the long lists' chips scroll sideways)
            {
                const float cfs = ui::theme::snap(g.fs * 0.84f);
                float cw = g.pad * 2.0f;
                for (int c = 0; c < chipCount(PK_Tune); ++c)
                    cw += std::max(font->CalcTextSizeA(cfs, 1e9f, 0.0f, chipName(PK_Tune, c).c_str()).x + g.fs * 0.9f,
                                    ui::touchmenu::touchMode() ? ui::touchmenu::targetSize() : 0.0f) + g.fs * 0.35f;
                need.add(cw);
            }
            if (ui::menufit::fitFullOn()) // [sa] ui_audit 2026-11-29: the footer's hints on one line beside the counter (desktop garage lost "Backspace back")
            {
                const int kind = chipKindOf(lv);
                const float sm = ui::theme::snap(g.fs * 0.84f);
                const float hints = ui::prompts::rowWidth(ui::prompts::items(kind == PK_Mod ? ui::prompts::modsTabFooter() : ui::prompts::trainerFooter(kind >= 0)), sm);
                const std::string cnt = std::to_string(rows.size()) + " / " + std::to_string(rows.size());
                if (hints > 0.0f)
                    need.add(g.pad * 2.0f + hints + g.fs + font->CalcTextSizeA(sm, 1e9f, 0.0f, cnt.c_str()).x + sm * 0.5f);
            }
            const int ti = ui::unified::tabIndex(g_nav.tab());
            std::string title = ti >= 0 ? ui::unified::tabs()[static_cast<size_t>(ti)].title : "TRAINER";
            for (char &c : title)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            need.add(font->CalcTextSizeA(ui::theme::snap(g.fs * 1.3f), 1e9f, 0.0f, title.c_str()).x + g.headH * 4.0f + g.fs * 1.4f);
        }

        void drawPanel(const std::vector<Row> &rows, const Level &lv, int total, bool pageOnly)
        {
            namespace tm = ui::touchmenu;
            (void)pageOnly;
            ImDrawList *dl = ImGui::GetForegroundDrawList();
            ImFont *font = ImGui::GetFont();
            const PanelGeo g = panelGeo(lv, static_cast<int>(rows.size()));
            const float fs = g.fs, rowH = g.rowH, pad = g.pad, w = g.w, headH = g.headH, x0 = g.x0, y0 = g.y0;
            const int shown = g.shown;
            const float bodyH = g.bodyH;
            // category chips (vehicle / ped / weapon lists)
            const int kind = chipKindOf(lv);
            const int chip = kind >= 0 ? currentChip(kind) : 0;
            const float chipH = g.chipH;
            const float extraH = chipH;
            const float h = g.h;
            const float a = g_panelAlpha;
            // [uipolish] the shared look (ui/theme.h): the same panel, header, rows and help as the settings menu
            const ui::theme::Palette &P = ui::theme::palette();
            const ImU32 amber = P.accent, ink = P.onAccent, text = P.text, dim = P.dim;
            const float sm = ui::theme::snap(fs * 0.84f), tfs = ui::theme::snap(fs * 1.3f);
            auto tyOf = [&](float cy, float size) { return cy - (font->GetFontBaked(size)->Ascent - size * 0.36f); };

            ui::theme::panel(dl, x0, y0, x0 + w, y0 + h, headH, std::max(0.4f, a + 0.06f));
            // header: back / close buttons, title, breadcrumb below
            tm::Rect backR, closeR;
            tm::headerButtons(x0, y0, x0 + w, headH - 3.0f, g_stack.size() > 1 || narrowToRail(), amber, backR, closeR);
            const float hx = backR.empty() ? x0 + pad : backR.x1 + fs * 0.45f, hr = tm::headerTextRight(closeR) - fs * 0.35f;
            const float titleCy = y0 + headH * 0.36f, crumbCy = y0 + headH * 0.72f;
            std::string headTitle = "TRAINER";
            {
                const int ti = ui::unified::tabIndex(g_nav.tab());
                if (ti >= 0)
                    headTitle = ui::unified::tabs()[static_cast<size_t>(ti)].title;
                for (char &c : headTitle)
                    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            ui::theme::bold(dl, tfs, hx, tyOf(titleCy, tfs), amber, headTitle.c_str());
            std::string crumb;
            if (g_stack.size() == 1)
            {
                const int ti = ui::unified::tabIndex(g_nav.tab());
                crumb = ti >= 0 ? ui::unified::tabs()[static_cast<size_t>(ti)].group : "";
            }
            for (size_t i = 1; i < g_stack.size(); ++i)
            {
                if (i > 1u)
                    crumb += "  \xE2\x80\xBA  "; // U+203A
                crumb += levelTitle(g_stack[i]);
                if (g_stack[i].id == Lv::TeleportList && g_stack[i].arg >= 0)
                {
                    const std::vector<std::string> rg = regionNames();
                    if (g_stack[i].arg < static_cast<int>(rg.size()))
                        crumb = crumb.substr(0, crumb.size() - std::strlen(levelTitle(g_stack[i]))) + rg[static_cast<size_t>(g_stack[i].arg)];
                }
            }
            {
                // the end of a long breadcrumb (the page you are on) stays in view
                const float cw = font->CalcTextSizeA(sm, 1e9f, 0.0f, crumb.c_str()).x;
                dl->PushClipRect(ImVec2(hx, y0), ImVec2(hr, y0 + headH), true);
                dl->AddText(font, sm, ImVec2(std::min(hx, hr - cw), tyOf(crumbCy, sm)), text, crumb.c_str());
                dl->PopClipRect();
            }

            g_chipHits.clear();
            g_chipRegion = {};
            if (kind >= 0)
            {
                // chips: All, then the categories; scrolled so the chosen one is visible
                float &scrollX = g_chipOff;
                const float cfs = sm, chH = std::max(fs * 1.5f, chipH - fs * 0.5f), cgap = fs * 0.35f, innerW = w - pad * 2.0f;
                const int nChips = chipCount(kind);
                std::vector<float> cx(static_cast<size_t>(nChips) + 1, 0.0f), cw(static_cast<size_t>(nChips), 0.0f);
                float run = 0.0f;
                for (int c = 0; c < nChips; ++c)
                {
                    cw[static_cast<size_t>(c)] = std::max(font->CalcTextSizeA(cfs, 1e9f, 0.0f, chipName(kind, c).c_str()).x + fs * 0.9f,
                                                          tm::touchMode() ? tm::targetSize() : 0.0f);
                    cx[static_cast<size_t>(c)] = run;
                    run += cw[static_cast<size_t>(c)] + cgap;
                }
                const float total = run - cgap;
                const float selL = cx[static_cast<size_t>(chip)], selR = selL + cw[static_cast<size_t>(chip)];
                g_chipContentW = total;
                g_chipViewW = innerW;
                g_chipRegion = {x0, y0 + headH, x0 + w, y0 + headH + chipH}; // a drag that begins here scrolls the chips sideways
                if (chip != g_chipLast) // the chosen chip comes into view when it changes; a drag scrolls freely
                {
                    g_chipLast = chip;
                    ui::list::ensureVisibleX(selL, selR, total, innerW, scrollX);
                }
                scrollX = std::clamp(scrollX, 0.0f, std::max(0.0f, total - innerW));
                const float cy = y0 + headH + (chipH - chH) * 0.5f + 1.0f;
                dl->PushClipRect(ImVec2(x0 + pad, y0 + headH), ImVec2(x0 + w - pad, y0 + headH + chipH), true);
                for (int c = 0; c < nChips; ++c)
                {
                    const float l = x0 + pad + cx[static_cast<size_t>(c)] - scrollX, r2 = l + cw[static_cast<size_t>(c)];
                    if (r2 < x0 + pad || l > x0 + w - pad)
                        continue;
                    g_chipHits.push_back({tm::Rect{std::max(l, x0 + pad), y0 + headH, std::min(r2, x0 + w - pad), y0 + headH + chipH}, c});
                    const bool on = c == chip;
                    if (on)
                        dl->AddRectFilled(ImVec2(l, cy), ImVec2(r2, cy + chH), amber, chH * 0.5f);
                    else
                    {
                        dl->AddRectFilled(ImVec2(l, cy), ImVec2(r2, cy + chH), P.control, chH * 0.5f);
                    }
                    const float tw = font->CalcTextSizeA(cfs, 1e9f, 0.0f, chipName(kind, c).c_str()).x;
                    dl->AddText(font, cfs, ImVec2(l + (r2 - l - tw) * 0.5f, tyOf(cy + chH * 0.5f, cfs)), on ? ink : text,
                                chipName(kind, c).c_str());
                }
                dl->PopClipRect();
                if (scrollX > 0.5f) // more chips off the left / right edge
                    dl->AddText(font, fs, ImVec2(x0 + 3.0f, cy + (chH - fs) * 0.5f), amber, "<");
                if (scrollX < total - innerW - 0.5f)
                    dl->AddText(font, fs, ImVec2(x0 + w - fs * 0.7f, cy + (chH - fs) * 0.5f), amber, ">");
            }

            // rows
            const float by = g.by;
            float scrollPx = lv.scroll;
            const ui::list::ListView lview(bodyRect(g), rowLayout(g, rows), scrollPx);
            int vFirst = 0, vLast = -1;
            lview.visible(vFirst, vLast);
            const int top = lview.firstIndex();
            dl->PushClipRect(ImVec2(x0, by), ImVec2(x0 + w, by + rowH * static_cast<float>(shown)), true); // rows slide under the edges
            for (int idx = vFirst; idx <= vLast && idx >= 0; ++idx)
            {
                const Row &r = rows[static_cast<size_t>(idx)];
                const float ry = lview.itemTop(idx);
                const bool sel = idx == lv.sel;
                const float rx1 = x0 + w - pad * 0.6f;
                const float rh = rowHt(r, g); // [sa] a two-line row (the Mods tab) is taller
                if (sel)
                    ui::theme::selected(dl, x0 + pad * 0.35f, ry, rx1, ry + rh - 2.0f);
                else if (idx + 1 < static_cast<int>(rows.size()) && idx + 1 != lv.sel)
                    ui::theme::separator(dl, x0 + pad, rx1 - pad * 0.3f, ry + rh - 1.0f);
                const float ty = tyOf(ry + (rowH - 2.0f) * 0.5f, fs);
                if (r.stripe >= 0) // the state colour on the row's left edge
                {
                    const ImU32 sc = r.stripe == 1 ? P.accent : r.stripe == 2 ? P.green : r.stripe == 3 ? P.gold : r.stripe == 4 ? P.red : r.stripe == 5 ? rgba(110, 160, 235) : r.stripe == 6 ? rgba(170, 140, 230) : P.faint;
                    const float sx = x0 + pad * 0.35f + 1.0f;
                    dl->AddRectFilled(ImVec2(sx, ry + 3.0f), ImVec2(sx + std::max(3.0f, fs * 0.2f), ry + rh - 5.0f), sc);
                }
                // right side: switch / arrows and value / chevron / Go (ui/menu_touch.h, shared with the settings menu)
                const tm::RowRects rr = rowRects(r, ry, g, sel);
                tm::drawControls(rr, rowKind(r), r.value.c_str(), r.on, sel, false, amber, text, fs);
                const float right = rr.labelRight - fs * 0.3f;
                const float lx = x0 + pad + 2.0f + static_cast<float>(r.indent) * fs * 1.1f;
                // the label: a name from the player's files wraps, a menu word ends where the controls begin
                const ImU32 labelCol = r.kind == Row::Info ? dim : (sel ? P.textSel : text);
                const float extra = nameExtra(r, g);
                if (r.longName)
                    dl->AddText(font, fs, ImVec2(lx, ty), labelCol, r.label.c_str(), nullptr, labelWidth(r, g));
                else
                    ui::theme::text(dl, fs, lx, ty, std::max(x0 + pad + 20.0f, right), labelCol, r.label);
                if (!r.sub.empty())
                {
                    // the second line: status marks at its end (pills), the category / description line cut with "..." before them
                    const float sfs = ui::theme::snap(fs * 0.82f), sty = tyOf(ry + extra + rowH - 2.0f + g.subH * 0.5f - fs * 0.05f, sfs);
                    float mx = std::min(rx1 - pad * 0.9f, rr.labelRight); // left of the switch / value
                    for (size_t mi = r.marks.size(); mi-- > 0;)
                    {
                        const world::Row::Mark &mk = r.marks[mi];
                        const ImU32 mc = mk.tone == 1 ? P.accent : mk.tone == 2 ? P.green : mk.tone == 3 ? P.gold : mk.tone == 4 ? P.red : mk.tone == 5 ? rgba(110, 160, 235) : mk.tone == 6 ? rgba(170, 140, 230) : P.faint;
                        const float mfs = ui::theme::snap(fs * 0.66f);
                        const std::string mt = mk.text.size() > 18 ? mk.text.substr(0, 17) + "." : mk.text;
                        const float tw = font->CalcTextSizeA(mfs, 1e9f, 0.0f, mt.c_str()).x, bw = tw + mfs * 0.9f, bh = mfs * 1.35f;
                        if (mx - bw < lx + fs * 6.0f)
                            break; // no room: the rest of the marks are in the description panel
                        const float bcy = ry + extra + rowH - 2.0f + g.subH * 0.5f - fs * 0.05f;
                        dl->AddRectFilled(ImVec2(mx - bw, bcy - bh * 0.5f), ImVec2(mx, bcy + bh * 0.5f), ui::theme::withAlpha(mc, 0.22f), bh * 0.5f);
                        dl->AddText(font, mfs, ImVec2(mx - bw + mfs * 0.45f, tyOf(bcy, mfs)), mc, mt.c_str());
                        mx -= bw + mfs * 0.4f;
                    }
                    // a description is cut with "..." on purpose (the whole text is in the description panel); names are not
                    if (r.wholeSub)
                        dl->AddText(font, sfs, ImVec2(lx, sty), dim, r.sub.c_str(), nullptr, labelWidth(r, g));
                    else
                    {
                        const std::string subCut = ui::theme::ellipsize(r.sub, sfs, std::max(20.0f, mx - fs * 0.3f - lx));
                        dl->AddText(font, sfs, ImVec2(lx, sty), dim, subCut.c_str());
                    }
                }
            }
            dl->PopClipRect();
            if (rows.empty())
                dl->AddText(font, fs, ImVec2(x0 + pad, by + rowH * 0.2f), dim, "nothing here");
            {
                const ImGuiViewport *vp = ImGui::GetMainViewport();
                const float W = std::max(1.0f, vp->Size.x), H = std::max(1.0f, vp->Size.y);
                g_panelInfo = fmt<256>(" sel=%d", lv.sel) + fmt<256>(" touch=%d n=%d shown=%d top=%d x0=%.4f w=%.4f by=%.4f rowh=%.4f head=%.4f,%.4f", tm::touchMode() ? 1 : 0,
                                  static_cast<int>(rows.size()), shown, top, (x0 - vp->Pos.x) / W, w / W, (by - vp->Pos.y) / H, rowH / H,
                                  (y0 - vp->Pos.y) / H, headH / H);
                {
                    const ui::menufit::Box pb = ui::menufit::placeNow(fs); // [sa] docs/UX_MENUS.md: where the page went (tools/menu_ux_live.py)
                    const ui::menufit::Screen ps = ui::menufit::screenNow();
                    g_panelInfo += fmt<256>(" place=%s fs=%.1f y0=%.4f pic1=%.4f fit=%d", ui::menufit::placeName(pb.place), fs, (y0 - vp->Pos.y) / H,
                                            (ps.picY1 - vp->Pos.y) / H, static_cast<int>(ui::menufit::style()));
                    if (lv.id == Lv::Tuning) // the orbit camera puts the car in the middle of what the panel leaves free
                        tuning::setFrameShift(ui::menufit::freeCentreNdc(pb, x0 + w, ps.picX0, ps.picX1));
                }
                if (lv.sel >= vFirst && lv.sel <= vLast && lv.sel < static_cast<int>(rows.size()))
                {
                    const Row &r = rows[static_cast<size_t>(lv.sel)];
                    const tm::RowRects rr = rowRects(r, lview.itemTop(lv.sel), g, true);
                    auto cx = [&](const tm::Rect &q) { return q.empty() ? -1.0f : (q.cx() - vp->Pos.x) / W; };
                    g_panelInfo += fmt<256>(" sel_y=%.4f left=%.4f right=%.4f switch=%.4f go=%.4f label=%.4f on=%d value=%s row=%s|",
                                       (rr.row.cy() - vp->Pos.y) / H, cx(rr.left), cx(rr.right), cx(rr.sw), cx(rr.go), (x0 + pad * 2.0f - vp->Pos.x) / W,
                                       r.on ? 1 : 0, r.value.empty() ? "-" : r.value.c_str(), r.label.c_str());
                }
                {
                    // [sa] the help well (ui/help_card.h): cut or whole, the card open, its place (tests tap it)
                    const ui::helpcard::Block hb = selHelpBlock(lv, rows, g);
                    g_panelInfo += fmt<256>(" helpcut=%d helpcard=%d helpwell=%.4f,%.4f,%.4f,%.4f", hb.cut ? 1 : 0, g_helpCard.open && hb.cut ? 1 : 0,
                                            (hb.well.x0 - vp->Pos.x) / W, (hb.well.y0 - vp->Pos.y) / H, (hb.well.x1 - vp->Pos.x) / W, (hb.well.y1 - vp->Pos.y) / H);
                }
                std::string vis = " |rows|"; // the visible rows' labels, last (they hold spaces)
                for (int i = std::max(0, vFirst); i <= vLast && i < static_cast<int>(rows.size()); ++i)
                    vis += rows[static_cast<size_t>(i)].label + "|";
                g_panelInfo += vis;
            }
            // scroll thumb
            {
                float tf = 0.0f, ts = 0.0f, tt = 0.0f;
                lview.thumb(tf, ts, tt);
                ui::theme::scrollbar(dl, x0 + w - pad * 0.25f, by + pad * 0.1f, by + bodyH - pad * 0.6f, tf, ts, tt);
            }
            // [uipolish2] the help line for the highlighted row, in a well of its own (as in the settings menu)
            const float hy = y0 + headH + extraH + bodyH;
            std::string helpLine, helpTitle;
            if (lv.sel >= 0 && lv.sel < static_cast<int>(rows.size()))
            {
                const Row &hr2 = rows[static_cast<size_t>(lv.sel)];
                helpLine = helpText(lv, hr2);
                helpTitle = hr2.label;
            }
            const ui::helpcard::Block hblk = helpBlockOf(g, helpLine, kind < 0); // [sa] cut: "more" and the card (ui/help_card.h)
            if (g.helpH > 0.0f)
            {
                dl->AddRectFilled(ImVec2(x0 + pad * 0.35f, hy + pad * 0.15f), ImVec2(x0 + w - pad * 0.35f, hy + g.helpH - pad * 0.15f),
                                  ui::theme::withAlpha(P.surface, 0.9f), fs * 0.3f);
                ui::helpcard::drawBlock(dl, hblk, sm, P.help);
            }
            if (g_helpCard.open && hblk.cut && g_helpCard.of == helpLine) // [sa] the card over the rows: the row's name, the whole help
                ui::helpcard::drawCard(dl, helpCardOf(g, helpLine), g_helpCard, sm, pad, fs, helpTitle, helpLine);
            g_panelHelp = helpLine;
            if (g_audit.load())
            {
                std::string d;
                for (const Row &q : rows)
                {
                    const char kc = q.kind == Row::Sub || q.open ? 'S' : q.kind == Row::Toggle ? 'T' : q.kind == Row::Adjust ? 'A' : q.kind == Row::Info ? 'N' : 'I';
                    d += std::string(1, kc) + "\t" + q.label + "\t" + q.value + "\t" + std::to_string(rowHelp(lv, q).size()) + "\x1e";
                }
                g_auditDump = std::move(d);
            }
            // and the longer card beside (below) the panel: the row's whole name, the text, the page it is on
            // footer: key hints and the page counter
            const float fy = y0 + headH + extraH + bodyH + g.helpH;
            if (lv.id == Lv::Tuning) // [sa] the paint page's colour grid, under the panel
                vehicle::drawBelow(lv.arg, x0, y0 + h + fs * 0.5f, w, fs, a);
            ui::theme::separator(dl, x0 + pad, x0 + w - pad, fy);
            // [sa] the button prompts of the device in use (ui/prompts.h): circled symbols on a pad, key caps, tap wording on touch
            const std::vector<ui::prompts::Item> hintItems = ui::prompts::items(kind == PK_Mod ? ui::prompts::modsTabFooter() : ui::prompts::trainerFooter(kind >= 0));
            char cnt[32];
            const int off = total > 0 ? firstItemRow(lv.id) : 0; // the Model id / Ammo (and Ammo set) rows are not list entries
            std::snprintf(cnt, sizeof cnt, "%d / %d", total - off > 0 ? std::max(0, lv.sel + 1 - off) : 0, total - off);
            const float fcy = fy + g.footH * 0.5f;
            const ImVec2 cs = font->CalcTextSizeA(sm, 1e9f, 0.0f, cnt);
            // [sa] ui_audit 2026-11-29: too long for one line: down to 80 % before the last hint is left out
            const float hsz = ui::menufit::fitFullOn() ? ui::prompts::fitSize(hintItems, sm, w - pad * 2.0f - cs.x - fs) : sm;
            ui::prompts::draw(dl, x0 + pad, fcy, x0 + w - pad - cs.x - fs, hsz, hintItems, dim, 1);
            dl->AddText(font, sm, ImVec2(x0 + w - pad - cs.x, tyOf(fcy, sm)), P.accentHi, cnt);
        }

        // ---- [sa] the unified menu's shell: rail, description panel ----
        ui::unified::Widget widgetOf(const Row &r)
        {
            using W = ui::unified::Widget;
            switch (r.kind)
            {
            case Row::Sub: return W::Page;
            case Row::Toggle: return W::Toggle;
            case Row::Adjust: return W::Value;
            case Row::Info: return W::Info;
            case Row::Item: return r.item >= 0 ? W::List : W::Action;
            }
            return W::Action;
        }
        std::vector<ui::prompts::Item> keyHints() { return ui::prompts::items(ui::prompts::trainerKeys(platform::keyName(settings::value("controls.trainer_key")))); }
        struct Shell
        {
            ui::unified::Plan plan;
            ui::unified::RailGeo rail;
            PanelGeo page;
            std::string info;
        };
        Shell shellGeo(const Level &lv, int n)
        {
            Shell s;
            s.page = panelGeo(lv, n);
            s.plan = ui::unified::plan(s.page.fs, ui::touchmenu::touchMode(), g_nav.railFocus());
            const std::vector<int> vis = ui::unified::visibleTabs();
            int selVis = 0;
            for (size_t i = 0; i < vis.size(); ++i)
                if (ui::unified::tabs()[static_cast<size_t>(vis[i])].id == g_nav.tab())
                    selVis = static_cast<int>(i);
            s.rail = ui::unified::railGeo(s.plan, s.page.y0, s.page.h, s.page.fs, g_railOff);
            if (g_nav.tab() != g_railTab || s.page.fs != g_railFs) // another tab, or a new Menu size: the tab comes into view
            {
                g_railTab = g_nav.tab();
                g_railFs = s.page.fs;
                ui::unified::railFollow(s.rail, selVis);
            }
            g_railOff = s.rail.off; // clamped (and followed)
            return s;
        }
        // the three panels: rail (left), page (drawPanel, middle), description (right). `shown`: the level drawn (its selection hidden
        // while the rail has the keys).
        void drawShell(const std::vector<Row> &rows, const Level &lv, int total)
        {
            noteNeed(rows, lv); // [sa] the fitted width, before the plan uses it
            const Shell sh = shellGeo(lv, total);
            const bool railFocus = g_nav.railFocus();
            if (sh.plan.showRail)
                ui::unified::drawRail(sh.rail, g_nav, railFocus, sh.page.fs, g_panelAlpha);
            if (sh.plan.showPage)
            {
                Level shown = lv;
                if (railFocus)
                    shown.sel = -1;
                drawPanel(rows, shown, total, false);
            }
            g_shellInfo = ui::unified::describePlan(sh.plan, sh.rail);
            if (sh.plan.showHelp)
            {
                std::string title, value, body;
                const int ti = ui::unified::tabIndex(g_nav.tab());
                if (railFocus || lv.sel < 0 || lv.sel >= static_cast<int>(rows.size()))
                {
                    title = ti >= 0 ? ui::unified::tabs()[static_cast<size_t>(ti)].title : "";
                    body = ti >= 0 ? ui::unified::tabs()[static_cast<size_t>(ti)].help : "";
                }
                else
                {
                    const Row &r = rows[static_cast<size_t>(lv.sel)];
                    title = r.label;
                    value = r.value;
                    body = helpText(lv, r);
                }
                ui::unified::drawHelp(sh.plan, sh.page.y0, sh.page.h, sh.page.fs, title, value, body, keyHints(), g_panelAlpha);
                g_shellInfo += " help=" + title + "|" + body.substr(0, 60);
            }
        }
        // A tap on the rail (or a tap on the page while the rail has the focus). true: the tap was used.
        bool railPointer(Level *lv, int n)
        {
            if (!g_gesture.tapped())
                return false;
            const Shell sh = shellGeo(*lv, n);
            const float tx = g_gesture.downX(), ty = g_gesture.downY();
            if (sh.plan.showRail)
            {
                bool closeHit = false;
                const int ti = ui::unified::railHit(sh.rail, tx, ty, &closeHit);
                if (closeHit)
                {
                    closeMenu();
                    return true;
                }
                if (ti >= 0)
                {
                    const ui::unified::Tab &t = ui::unified::tabs()[static_cast<size_t>(ti)];
                    g_nav.select(t.id);
                    if (t.kind == ui::unified::TabKind::Link)
                        activateTab(t.id);
                    else
                        g_nav.focusContent();
                    g_gesture.stopFling();
                    return true;
                }
            }
            if (g_nav.railFocus() && sh.plan.showPage && tx >= sh.page.x0 && tx < sh.page.x0 + sh.page.w && ty >= sh.page.y0 && ty < sh.page.y0 + sh.page.h)
                g_nav.focusContent(); // the tap goes on to the page
            return false;
        }
        // The rail has the keys: Up / Down change the tab, Enter / Right / Cross enter it, Backspace / Circle close the menu.
        void railKeys()
        {
            if (g_keys.repeat2(platform::KEY_DOWN, kPadDown))
                g_nav.step(+1);
            if (g_keys.repeat2(platform::KEY_UP, kPadUp))
                g_nav.step(-1);
            if (g_keys.edge(platform::KEY_PAGE_DOWN) || g_keys.edge(platform::KEY_WHEEL_DOWN))
                g_nav.step(+1);
            if (g_keys.edge(platform::KEY_PAGE_UP) || g_keys.edge(platform::KEY_WHEEL_UP))
                g_nav.step(-1);
            if (g_keys.edge2(platform::KEY_ENTER, kPadSouth) || g_keys.edge(platform::KEY_KP_ENTER) || g_keys.edge2(platform::KEY_RIGHT, kPadRight))
            {
                const int ti = ui::unified::tabIndex(g_nav.tab());
                if (ti >= 0 && ui::unified::tabs()[static_cast<size_t>(ti)].kind == ui::unified::TabKind::Link)
                    activateTab(g_nav.tab());
                else
                    g_nav.focusContent();
            }
            if (g_keys.edge2(platform::KEY_BACKSPACE, kPadEast) || g_keys.edge(platform::KEY_ESCAPE) || ui::overlay::keys().back || ui::overlay::keys().esc)
                closeMenu(); // [sa] back from the tab list = out of the menu
        }

        // [sa] A finger or the mouse on the panel (ui/menu_touch.h): a drag scrolls, a tap selects; only a row's arrows / switch
        // change it; an action row runs on a second tap or its Go button, a page opens with one tap. The header has back and
        // close buttons, the chips change the category. The mouse only while it is free (not captured for aiming).
        void pointerFrame(Level *&lv, std::vector<Row> &rows, int &n, const Status &s)
        {
            namespace tm = ui::touchmenu;
            tm::Pointer p = tm::pointer();
            if (!p.touch && platform::mouseCaptured())
                p = tm::Pointer{false, false, false, 0.0f, 0.0f, 0.0f, p.t};
            tm::feed(g_gesture, p);
            // [sa] the page as the finger saw it: a tap on the page while the rail has the focus gives the page the focus (railPointer),
            // and the layout then changes (the rail goes, the page moves left). The tap is judged on the old layout, else a first tap on
            // the page's X or a row lands on nothing.
            const PanelGeo g = panelGeo(*lv, n);
            const bool backShown = g_stack.size() > 1 || narrowToRail();
            if (railPointer(lv, n)) // [sa] a tap on the rail changes the tab
                return;
            auto inPanel = [&](float x, float y) { return x >= g.x0 && x < g.x0 + g.w && y >= g.y0 && y < g.y0 + g.h; };
            auto rowAt = [&](float x, float y) {
                if (!inPanel(x, y) || y < g.by || y >= g.by + g.rowH * static_cast<float>(g.shown))
                    return -1;
                const int i = ui::list::ListView(bodyRect(g), rowLayout(g, rows), lv->scroll).itemAt(x, y);
                return i < n ? i : -1;
            };
            {
                // every scrollable area follows a drag that began on it, by pixels: the rail, the category chips, the list
                {
                    const Shell sh = shellGeo(*lv, n);
                    if (sh.plan.showRail)
                        ui::unified::railView(sh.rail, g_railOff).drag(g_gesture, sh.rail.list);
                }
                ui::list::dragX(g_gesture, g_chipRegion, g_chipContentW, g_chipViewW, g_chipOff);
                ui::list::ListView lview(bodyRect(g), rowLayout(g, rows), lv->scroll);
                if (g_helpCard.open) // [sa] the help card: a drag / the wheel scrolls its text, the rows under it stay
                {
                    const bool has = lv->sel >= 0 && lv->sel < n;
                    ui::helpcard::scrollCard(helpCardOf(g, has ? helpText(*lv, rows[static_cast<size_t>(lv->sel)]) : std::string()), g_helpCard, g_gesture,
                                             inPanel(p.x, p.y) ? p.wheel : 0.0f, ui::theme::snap(g.fs * 0.84f));
                }
                else if (lview.drag(g_gesture, tm::Rect{g.x0, g.by, g.x0 + g.w, g.y0 + g.h}))
                    g_follow = false;
                g_gesture.discardScroll();
                lv->top = lview.firstIndex();
            }
            if (!p.touch && p.moved && !g_gesture.dragging() && !g_helpCard.open) // the mouse's hover selects
                if (const int h = rowAt(p.x, p.y); h >= 0)
                    lv->sel = h;
            if (!g_gesture.tapped())
                return;
            const float tx = g_gesture.downX(), ty = g_gesture.downY();
            if (!inPanel(tx, ty))
                return;
            if (ty < g.y0 + g.headH)
            {
                tm::Rect backR, closeR;
                tm::headerRects(g.x0, g.y0, g.x0 + g.w, g.headH - 3.0f, backShown, backR, closeR);
                if (closeR.contains(tx, ty))
                    closeMenu();
                else if (backR.contains(tx, ty) && g_stack.size() > 1)
                    g_stack.pop_back();
                else if (backR.contains(tx, ty) && narrowToRail())
                    g_nav.focusRail();
                return;
            }
            if (ty < g.y0 + g.headH + g.chipH)
            {
                const int ck = chipKindOf(*lv);
                for (const auto &c : g_chipHits)
                    if (ck >= 0 && c.first.contains(tx, ty))
                    {
                        setChip(ck, c.second);
                        lv->top = 0;
                        lv->scroll = 0.0f;
                        g_follow = true;
                        buildRows(*lv, rows, s);
                        n = static_cast<int>(rows.size());
                        lv->sel = firstRowAfterChip(*lv, rows);
                    }
                return;
            }
            if (ui::helpcard::onTap(g_helpCard, selHelpBlock(*lv, rows, g), tx, ty)) // [sa] closes the card / opens it on a cut help
                return;
            const int h = rowAt(tx, ty);
            if (h < 0)
                return;
            const Row r = rows[static_cast<size_t>(h)]; // a copy: running it may rebuild the rows
            const bool wasSel = h == lv->sel;
            const tm::Kind kind = rowKind(r);
            const tm::Do d = tm::decide(kind, tm::hit(rowRects(r, ui::list::ListView(bodyRect(g), rowLayout(g, rows), lv->scroll).itemTop(h), g, wasSel), kind, tx, ty), wasSel);
            lv->sel = h;
            const Level before = *lv;
            switch (d)
            {
            case tm::Do::Left:
                if (r.left)
                    r.left();
                break;
            case tm::Do::Right:
                if (r.right)
                    r.right();
                break;
            case tm::Do::Toggle:
                if (r.enter)
                    r.enter();
                else if (r.right)
                    r.right();
                break;
            case tm::Do::Activate:
                if (r.item >= 0)
                    listEnter(before, r);
                else if (r.open)
                    r.open();
                else if (r.enter)
                    r.enter();
                g_follow = true;
                break;
            default: break;
            }
            g_gesture.stopFling();
            lv = &g_stack.back(); // a page may have been opened
        }

        // Once per host frame while the trainer is installed (draw()). `toggle`: F5 / Insert went down this frame.
        void menuFrame(bool toggleKey)
        {
            g_keys.begin();
            const bool yield = ui::settingsMenuOpen() || gtasa::controls::context() == gtasa::controls::Context::Menu;
            {
                // [sa] one menu: F5 / Insert open it at the last page (a second press closes)
                ensureTabs();
                refreshTabKeys();
                {
                    std::string t, f;
                    {
                        std::lock_guard<std::mutex> lock(g_cmdMutex);
                        t.swap(g_cmdTab);
                        f.swap(g_cmdFocus);
                    }
                    if (!t.empty())
                    {
                        if (t == "-" || ui::unified::tabIndex(t) < 0)
                            t = g_nav.lastPageTab();
                        g_nav.openAt(t);
                        g_open = true;
                    }
                    if (f == "rail")
                        g_nav.focusRail();
                    else if (f == "content")
                        g_nav.focusContent();
                    else if (f == "next" || f == "prev")
                        g_nav.step(f == "next" ? 1 : -1);
                }
                if (g_open != g_nav.open()) // something else opened / closed it (the `trainer open` command)
                    g_open ? g_nav.openAt(g_nav.lastPageTab(), true) : g_nav.close();
                if (!ui::settingsMenuOpen())
                {
                    if (modmgr::isOpen()) // the card page opened by Card view has its own keys (Esc, B, X)
                        toggleKey = false;
                    if (toggleKey)
                        g_nav.toggle();
                }
                g_open = g_nav.open();
            }
            if (g_open && !g_menuWasOpen)
            {
                ui::overlay::swallow(); // [exit] the press that opened it is not its close
                g_stack.clear();
                resetStack();
                g_gesture.reset();
                g_follow = true;
                g_railTab.clear(); // the rail shows the tab again
            }
            if (g_open && g_navGen != g_nav.generation()) // another tab: its first page
            {
                resetStack();
                g_gesture.reset();
                g_follow = true;
            }
            g_menuWasOpen = g_open;
            {
                // [sa] tuning garage: a garage page on the stack runs the session (orbit camera, car frozen); its highlighted row aims the camera
                bool garage = false;
                for (const Level &l : g_stack)
                    garage = garage || (l.id == Lv::Tuning && vehicle::isGaragePage(l.arg));
                const bool top = !g_stack.empty() && g_stack.back().id == Lv::Tuning;
                vehicle::frame(g_open && garage, top ? g_stack.back().arg : -1, top ? g_stack.back().sel : -1);
            }
            if (!g_open || yield)
            {
                g_takeKeys = false;
                if (std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() < g_takeUntil)
                    g_takeKeys = true;
                return;
            }
            g_takeKeys = true;
            g_takeUntil = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() + 0.35;
            if (g_stack.empty())
                resetStack();

            const Status s = readStatus();
            std::vector<Row> rows;
            Level *lv = &g_stack.back();
            buildRows(*lv, rows, s);
            // [uipolish2] `trainer goto A/B/C` (tests): from the main page, open the pages by their names
            {
                std::string path;
                {
                    std::lock_guard<std::mutex> lk(g_gotoMx);
                    path.swap(g_gotoPath);
                }
                if (!path.empty())
                {
                    g_stack.resize(1);
                    g_stack[0].sel = 0;
                    lv = &g_stack.back();
                    buildRows(*lv, rows, s);
                    size_t pos = 0;
                    while (pos < path.size() && path != "/")
                    {
                        size_t e = path.find('/', pos);
                        if (e == std::string::npos)
                            e = path.size();
                        const std::string want = lower(path.substr(pos, e - pos));
                        pos = e + 1;
                        bool found = false;
                        for (size_t i = 0; i < rows.size(); ++i)
                            if (((rows[i].kind == Row::Sub && rows[i].enter) || rows[i].open) && lower(rows[i].label).rfind(want, 0) == 0)
                            {
                                lv->sel = static_cast<int>(i);
                                if (rows[i].open) // [sa] a mod's row: its page
                                    rows[i].open();
                                else
                                    rows[i].enter();
                                found = true;
                                break;
                            }
                        // [sa] no such page here: a category chip of that name (`trainer goto tuning/wheels` picks the Wheels chip)
                        if (const int ck = chipKindOf(*lv); !found && ck >= 0)
                            for (int c = 0; c < chipCount(ck); ++c)
                                if (lower(chipName(ck, c)).rfind(want, 0) == 0)
                                {
                                    setChip(ck, c);
                                    lv->top = 0;
                                    lv->scroll = 0.0f;
                                    lv->sel = 0;
                                    break;
                                }
                        lv = &g_stack.back();
                        buildRows(*lv, rows, s);
                    }
                }
            }
            int n = static_cast<int>(rows.size());
            // the list follows the selection unless a drag scrolled it (g_follow); vr: the rows that fit on the screen
            auto clampSel = [&] {
                lv->sel = n ? std::clamp(lv->sel, 0, n - 1) : 0;
                const PanelGeo pg = panelGeo(*lv, n);
                if (pg.fs != g_pageFs) // Menu size changed (live): the pixel position means something else now
                {
                    g_pageFs = pg.fs;
                    g_follow = true;
                }
                ui::list::ListView lview(bodyRect(pg), rowLayout(pg, rows), lv->scroll);
                if (g_follow)
                    lview.ensureVisible(lv->sel);
                lview.clamp();
                lv->top = lview.firstIndex();
            };
            {
                // any navigation key brings the selection back into view
                static const int kNav[] = {platform::KEY_DOWN, platform::KEY_UP, platform::KEY_WHEEL_DOWN, platform::KEY_WHEEL_UP, platform::KEY_PAGE_DOWN,
                                           platform::KEY_PAGE_UP, platform::KEY_LEFT, platform::KEY_RIGHT, platform::KEY_TAB, platform::KEY_ENTER,
                                           platform::KEY_BACKSPACE, kPadUp, kPadDown, kPadLeft, kPadRight, kPadSouth, kPadEast, kPadL1, kPadR1, kPadL2, kPadR2, kPadSelect};
                for (int k : kNav)
                    if (g_keys.now[k])
                        g_follow = true;
            }
            clampSel();
            // [exit] Start (a pad's, or the touch controls' pause button in a menu) closes the whole menu from any page
            if (g_keys.edge(kPadStart) || ui::overlay::keys().start)
            {
                closeMenu();
                ui::overlay::closed();
                return;
            }
            // [sa] pad navigation (ui/pad_nav_core.h): L1 / R1 = the previous / next tab from anywhere (the first row of the new page), Select = the
            // tab list; ui.pad_nav off keeps L1 / R1 for the categories
            if (ui::padnav::navOn())
            {
                const int tabDir = (g_keys.edge(kPadR1) ? 1 : 0) - (g_keys.edge(kPadL1) ? 1 : 0);
                if (tabDir != 0 || (g_keys.edge(kPadSelect) && !g_nav.railFocus()))
                {
                    if (tabDir != 0)
                    {
                        const bool wasRail = g_nav.railFocus();
                        g_nav.step(tabDir);
                        if (!wasRail)
                            g_nav.focusContent();
                    }
                    else
                        g_nav.focusRail();
                    g_helpCard.open = false;
                    resetStack();
                    g_follow = true;
                    lv = &g_stack.back();
                    buildRows(*lv, rows, s);
                    n = static_cast<int>(rows.size());
                    clampSel();
                    drawShell(rows, *lv, n);
                    return;
                }
            }
            if (g_nav.railFocus()) // [sa] the tab list has the keys
            {
                g_helpCard.open = false;
                railKeys();
                pointerFrame(lv, rows, n, s);
                if (!g_open)
                    return;
                if (g_navGen != g_nav.generation()) // another tab: its first page
                {
                    resetStack();
                    g_follow = true;
                }
                lv = &g_stack.back();
                buildRows(*lv, rows, s);
                n = static_cast<int>(rows.size());
                clampSel();
                drawShell(rows, *lv, n);
                return;
            }

            {
                // [sa] the help card (ui/help_card.h): Tab / Triangle, where the page does not use them for its categories
                const int hck = chipKindOf(*lv);
                const bool kHelp = (hck < 0 && g_keys.edge(platform::KEY_TAB)) || (hck != PK_Mod && g_keys.edge(kPadNorth));
                ui::helpcard::onKey(g_helpCard, selHelpBlock(*lv, rows, panelGeo(*lv, n)), kHelp);
            }
            const bool helpWasOpen = g_helpCard.open; // Back closes the card first
            const bool dnKey = g_keys.repeat2(platform::KEY_DOWN, kPadDown), upKey = g_keys.repeat2(platform::KEY_UP, kPadUp);
            if (helpWasOpen)
            {
                // [sa] the open help card scrolls on every input: Up / Down / D-pad, PgUp / PgDn, the right stick (the wheel and a drag: pointerFrame)
                const float step = ui::theme::bodySize(1.0f) * 1.3f;
                g_helpCard.scroll = std::max(0.0f, g_helpCard.scroll + (dnKey ? step : 0.0f) - (upKey ? step : 0.0f));
                if (g_keys.edge(platform::KEY_PAGE_DOWN))
                    g_helpCard.scroll += step * 6.0f;
                if (g_keys.edge(platform::KEY_PAGE_UP))
                    g_helpCard.scroll = std::max(0.0f, g_helpCard.scroll - step * 6.0f);
                if (platform::gamepadConnected())
                    g_helpCard.scroll = std::max(0.0f, g_helpCard.scroll + platform::gamepadAxis(platform::AXIS_RIGHT_Y) * step * 0.4f);
            }
            if (dnKey && n && !helpWasOpen)
                lv->sel = lv->sel + 1 >= n ? 0 : lv->sel + 1;
            if (upKey && n && !helpWasOpen)
                lv->sel = lv->sel <= 0 ? n - 1 : lv->sel - 1;
            if (g_keys.edge(platform::KEY_WHEEL_DOWN) && n && !helpWasOpen) // the mouse wheel scrolls the list (no wrap; the help card: its text)
                lv->sel = std::min(n - 1, lv->sel + 1);
            if (g_keys.edge(platform::KEY_WHEEL_UP) && n && !helpWasOpen)
                lv->sel = std::max(0, lv->sel - 1);
            const int vr = panelGeo(*lv, n).fit;
            const bool padPages = ui::padnav::navOn() && chipKindOf(*lv) < 0; // [sa] L2 / R2 page the list where the page has no category chips
            if ((g_keys.edge(platform::KEY_PAGE_DOWN) || (padPages && g_keys.edge(kPadR2))) && n && !helpWasOpen)
                lv->sel = std::min(n - 1, lv->sel + vr);
            if ((g_keys.edge(platform::KEY_PAGE_UP) || (padPages && g_keys.edge(kPadL2))) && n && !helpWasOpen)
                lv->sel = std::max(0, lv->sel - vr);
            clampSel();
            const int ck = chipKindOf(*lv);
            const bool kLeft = g_keys.repeat2(platform::KEY_LEFT, kPadLeft), kRight = g_keys.repeat2(platform::KEY_RIGHT, kPadRight);
            const bool padNav = ui::padnav::navOn();
            const bool l1 = padNav ? g_keys.edge(kPadL2) : g_keys.edge(kPadL1), r1 = padNav ? g_keys.edge(kPadR2) : g_keys.edge(kPadR1); // [sa] L2 / R2 change the category; L1 / R1 switch the tab
            // lists with chips: Left / Right, Tab / Shift+Tab and L1 / R1 change the category from any row (an empty list too), except
            // that Left / Right adjust the number on the Model id / Ammo row (Tab, L1 and R1 still work there)
            if (ck >= 0)
            {
                const bool onNumber = n && lv->sel < n && (rows[static_cast<size_t>(lv->sel)].left || rows[static_cast<size_t>(lv->sel)].right);
                const bool shift = g_keys.now[platform::KEY_LEFT_SHIFT] || g_keys.now[platform::KEY_RIGHT_SHIFT];
                const bool tab = g_keys.edge(platform::KEY_TAB);
                int chipStep = 0;
                // [sa] the Mods tab: Left / Right still switch the mod under the cursor (or go back to the tab list); the category is
                // Triangle / T (Shift+T: back), as on the Mod Bay card page, and also Tab / Shift+Tab and L1 / R1
                const bool modChips = ck == PK_Mod;
                const bool tKey = modChips && g_keys.edge(platform::KEY_T), tri = modChips && g_keys.edge(kPadNorth);
                if (l1 || (tab && shift) || (tKey && shift) || (!modChips && kLeft && !onNumber))
                    chipStep = -1;
                if (r1 || (tab && !shift) || (tKey && !shift) || tri || (!modChips && kRight && !onNumber))
                    chipStep = 1;
                if (chipStep)
                {
                    setChip(ck, currentChip(ck) + chipStep);
                    lv->top = 0;
                    lv->scroll = 0.0f;
                    buildRows(*lv, rows, s);
                    n = static_cast<int>(rows.size());
                    lv->sel = firstRowAfterChip(*lv, rows);
                    g_follow = true;
                    clampSel();
                }
            }
            if (n && lv->sel < n)
            {
                const Row &r = rows[static_cast<size_t>(lv->sel)];
                if (kLeft && r.left)
                    r.left();
                if (kRight && r.right)
                    r.right();
            }
            if (n && lv->sel < n)
            {
                const Row &r = rows[static_cast<size_t>(lv->sel)];
                if (g_keys.edge2(platform::KEY_ENTER, kPadSouth) || g_keys.edge(platform::KEY_KP_ENTER))
                {
                    const Level before = *lv;
                    if (r.item >= 0)
                        listEnter(before, r);
                    else if (r.open)
                        r.open();
                    else if (r.enter)
                        r.enter();
                }
            }
            pointerFrame(lv, rows, n, s);
            // [sa] Left / D-pad left on a tab's first page with nothing to adjust: back to the tab list (one key, no Backspace needed)
            if (g_open && g_stack.size() == 1 && (ck < 0 || ck == PK_Mod) && kLeft && !(n && lv->sel < n && rows[static_cast<size_t>(lv->sel)].left))
                g_nav.focusRail();
            else if (g_open && (g_keys.edge2(platform::KEY_BACKSPACE, kPadEast) || ui::overlay::keys().back || g_keys.edge(platform::KEY_ESCAPE) || ui::overlay::keys().esc))
            {
                if (helpWasOpen && g_helpCard.open)
                    g_helpCard.open = false; // [sa] the help card first
                else if (g_stack.size() > 1)
                    g_stack.pop_back();
                else
                    g_nav.focusRail(); // [sa] from a tab's first page: the tab list
            }
            if (!g_open)
                return;
            lv = &g_stack.back(); // a submenu may have been pushed / popped
            buildRows(*lv, rows, s);
            n = static_cast<int>(rows.size());
            clampSel();
            drawShell(rows, *lv, n);
        }
