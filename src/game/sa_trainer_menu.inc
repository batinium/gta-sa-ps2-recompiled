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
// The window itself (rail, page, description, keys and pointer) is ui/tab_menu.h, shared with other games; here are the pages.

        using ui::tabmenu::Row;
        using enum ui::tabmenu::PadKey;
        ui::tabmenu::KeyTracker &g_keys = ui::tabmenu::keys();
        std::atomic<unsigned> g_padHeld{0}, g_padInject{0}; // bit (key - kPadUp); physical (from the pad mapping) / `trainer pad` (tests)

        // ---- the menu's levels ----
        enum class Lv
        {
            Root, Player, Vehicle, VehicleList, Peds, Skin, Weapons, Teleport, TeleportList, SchoolPlaces, World, Weather, Misc, Cheats, Status, Settings,
            Ext,    // [sa] a page of the world tools (sa_trainer_world.h): arg = page | (page argument << 8)
            Tuning, // [sa] Tuning garage / Vehicle tools pages (sa_trainer_vehicle.h); arg = the page
            Coop,   // [sa] two-player mode (sa_coop.h)
            Experimental, // [sa] Experimental page (sa_trainer_quest.inc); arg = quest::Page
            Mods,         // [sa] unified menu: the Mods tab (sa_menu_tabs.cpp); arg = menu::ModsPage
            Cleo,         // [sa] unified menu: the CLEO tab
            Link          // [sa] a tab that opens a page of its own (Multiplayer; arg 1: Achievements): one row that does it
        };
        struct Level : ui::tabmenu::Cursor
        {
            Lv id = Lv::Root;
            int arg = 0; // TeleportList: region index, -1 = all places
        };
        std::deque<Level> g_stack; // a deque: rows run `enter` callbacks that push() while the frame still holds a Level* (a vector reallocated under it)
        std::atomic<bool> g_takeKeys{false}; // read by the pad mapping (game thread)
        double g_takeUntil = 0.0; // [sa] steady-clock seconds until which the nav keys stay taken after closing: the key that closed it may still be down (frames are no measure: a hidden run draws 350 a second, and the Escape that closed the menu then paused the game behind it)
        std::mutex g_gotoMx; // [uipolish2] `trainer goto`
        std::string g_gotoPath, g_auditDump;
        std::atomic<bool> g_audit{false}; // `trainer rows` asked: a dump of the drawn rows is kept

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
            case Lv::SchoolPlaces: return "School places";
            case Lv::World: return "World / Time";
            case Lv::Weather: return "Weather";
            case Lv::Misc: return "Misc / Debug";
            case Lv::Cheats: return "Cheats";
            case Lv::Status: return "Status";
            case Lv::Coop: return "Local 2 players";
            case Lv::Settings: return "Settings";
            case Lv::Ext: return world::pageTitle(l.arg & 0xFF, l.arg >> 8);
            case Lv::Tuning: return vehicle::pageTitle(l.arg);
            case Lv::Experimental: return quest::pageTitle(l.arg);
            case Lv::Mods: return menu::modsTitle(l.arg);
            case Lv::Cleo: return "CLEO scripts";
            case Lv::Link: return l.arg == 1 ? "Achievements" : l.arg == 2 ? "Saves" : "Multiplayer";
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
        ui::unified::Nav &g_nav = ui::tabmenu::nav();
        bool g_tabsReady = false;
        // the control channel's `trainer open TAB` / `trainer tab ...` run on another thread: they leave a note the frame picks up
        std::mutex g_cmdMutex;
        std::string g_cmdTab, g_cmdFocus;
        std::atomic<int> g_pendingModsPage{-1}; // [sa] openModsPage: pushed once the Mods tab is up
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
            ui::tabmenu::closed();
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
                   : tab == "multiplayer" || tab == "achievements" || tab == "saves" ? Lv::Link
                                           : Lv::Player;
            l.arg = l.id == Lv::Experimental ? static_cast<int>(quest::kHome) : tab == "achievements" ? 1 : tab == "saves" ? 2 : 0;
            l.sel = firstItemRow(l.id);
            return l;
        }
        void resetStack()
        {
            g_stack.clear();
            g_stack.push_back(tabRootLevel(g_nav.tab()));
        }
        // what a Link tab does (the rail's Enter / a tap on it)
        void activateTab(const std::string &id)
        {
            if (id == "achievements") // [sa] a Link tab: the Achievements page, F5 comes back when it closes
            {
                closeMenu();
                ui::achpage::showAchievementsFromTab("player"); // back to a real page (the Link tab itself has none)
            }
            else if (id == "multiplayer")
            {
                closeMenu();
                ui::mppage::showMultiplayerFromTab("player");
            }
            else if (id == "saves")
            {
                closeMenu();
                ui::savespage::showSavesFromTab("player");
            }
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
            add("coop", "Local 2 players", "Game", "Two players on this screen, the second with a controller: start, end and the controller mode. For friends on other devices: Multiplayer.", "", TabKind::Page, nullptr);
            add("experimental", "Experimental", "Game", "Risky tools: replay a story mission. A backup of your saves is made first.", "", TabKind::Page, [] { return quest::enabled(); });
            add("mods", "Mods", "Add-ons", "The mods folder: switch mods on and off, install, reload, see conflicts and the load order.", "", TabKind::Page,
                [] { return modmgr::available(); });
            add("cleo", "CLEO", "Add-ons", "Script threads of the enabled mods: which run, start and stop them, reload.", "", TabKind::Page,
                [] { return cleo::menuEnabled(); });
            add("saves", "Saves", "More", "Save where you stand, load a quick save or an autosave, and choose when the game saves by itself.", "", TabKind::Link, nullptr);
            add("multiplayer", "Multiplayer", "More", "Play with friends, in the same network or over the internet with a code: start a game or join one. Opens its own page.", "", TabKind::Link, nullptr);
            add("achievements", "Achievements", "More", "Your RetroAchievements: the list, your progress, sign in or out. Opens its own page.", "", TabKind::Link, nullptr);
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
                    x.key = core::toolkeys::toolKeyLabel(core::toolkeys::Tool::Report);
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
            case Lv::Link:
            {
                Row r;
                r.kind = Row::Sub;
                r.label = levelTitle(lv);
                r.enter = [id = std::string(lv.arg == 1 ? "achievements" : lv.arg == 2 ? "saves" : "multiplayer")] { activateTab(id); };
                rows.push_back(std::move(r));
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
                if (world::enabled() && wardrobe::wardrobeEnabled())
                    rows.push_back(sub("Wardrobe (clothes)", Lv::Ext, world::kWardrobe)), rows.back().help = "Change CJ's clothes, haircut and tattoos from anywhere: every piece the shops sell, and outfits you keep."; // [sa] sa_wardrobe.cpp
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
                rows.back().value = gt::tagged("{0}  (now {1})", {rows.back().value, std::to_string(now)});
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
                rows.push_back(info("You are at", fmt<256>("%.0f  %.0f  %.0f", s.pos[0], s.pos[1], s.pos[2]) + (rdu(addr::kCurrArea) & 0xFFu ? "  " + gt::tagged("(inside)", {}) : std::string())));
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
                rows.push_back(sub("School places", Lv::SchoolPlaces));
                rows.back().help = "School destinations. Map-marker entries appear when the game adds those school markers.";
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
                    r.value = gt::tagged("{0} places", {std::to_string(n)});
                    r.help = regions[i] == "Interiors"      ? TR_NOOP("Shops, gyms and houses you can step into. The place's interior loads when you arrive.")
                             : regions[i] == "Airports"     ? TR_NOOP("The airports of all three cities and the desert.")
                             : regions[i] == "Safehouses"   ? TR_NOOP("Your safehouses. Enter on one moves you to its door.")
                             : regions[i] == "Two-player markers" ? TR_NOOP("Meeting spots for testing two players.")
                                                            : gt::tagged("The places in {0}. Pick one and Enter moves you there.", {regions[i]});
                    rows.push_back(std::move(r));
                }
                {
                    Row r = sub("All places", Lv::TeleportList, -1);
                    r.value = gt::tagged("{0}, A to Z", {std::to_string(places::all().size())});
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
            case Lv::SchoolPlaces:
            {
                for (const places::Place &p : places::schoolPlaces())
                {
                    Row r = action(p.name, [p] {
                        noteRecent(p);
                        teleportPlace(p);
                    }, p.approx ? "approx." : "");
                    r.help = "Moves you to this school area. Start the lesson at its in-game marker.";
                    rows.push_back(std::move(r));
                }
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
                    r.value = lv.arg < 0 ? all[i].region : (all[i].approx ? TR_NOOP("approx.") : "");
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
                rows.push_back(info("Two players", coop::modeShort() + (coop::playerTwoActive() ? ", " + gt::tagged("P2 on", {}) : ""))); // [sa]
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
                o.left = [oL] { oL(); ui::tabmenu::setAlpha(static_cast<float>(opacity) / 100.0f); };
                o.right = [oR] { oR(); ui::tabmenu::setAlpha(static_cast<float>(opacity) / 100.0f); };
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
                // [sa] leaving the game with a pad: the chord opens this menu, F2's Session row was three pages away (player report 0.1.2)
                if (sa_env::defaultOn("SA_F5_QUIT"))
                {
                    const bool launcher = platform::exitKind() == platform::ExitKind::Launcher;
                    rows.push_back(action(launcher ? "Exit to launcher" : "Quit the game", [launcher] {
                        closeMenu();
                        ui::askcard::Ask ask;
                        ask.title = launcher ? TR_NOOP("Exit to launcher") : TR_NOOP("Quit the game");
                        ask.text = TR_NOOP("Progress since your last save is lost.");
                        ask.yes = launcher ? TR_NOOP("Exit") : TR_NOOP("Quit"), ask.no = TR_NOOP("No");
                        ask.onYes = [] { platform::exitGame("F5 menu"); };
                        ui::askcard::showCard(std::move(ask));
                    }));
                }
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
            if (const ui::unified::Entry *e = ui::unified::findEntry(g_nav.tab(), gt::plainText(r.label)); e && !e->help.empty())
                return e->help;
            return rowHelp(lv, r);
        }
        // what the shared window (ui/tab_menu.h) shows
        class TrainerPages final : public ui::tabmenu::Model
        {
        public:
            Status status; // this frame's

            bool isOpen() const override { return g_open; }
            void close() override { closeMenu(); }
            void reset() override { resetStack(); }
            size_t depth() const override { return g_stack.size(); }
            ui::tabmenu::Cursor &cursor() override { return g_stack.back(); }
            void pop() override { g_stack.pop_back(); }
            void rows(std::vector<Row> &out) override { buildRows(g_stack.back(), out, status); }
            void pick(const Row &r) override
            {
                const Level before = g_stack.back();
                listEnter(before, r);
            }
            void link(const std::string &tab) override { activateTab(tab); }
            std::string help(const Row &r) override { return helpText(g_stack.back(), r); }
            std::string path() override
            {
                std::string crumb;
                for (size_t i = 1; i < g_stack.size(); ++i)
                {
                    if (i > 1u)
                        crumb += "  \xE2\x80\xBA  "; // U+203A
                    std::string part = gt::trs(levelTitle(g_stack[i]));
                    if (g_stack[i].id == Lv::TeleportList && g_stack[i].arg >= 0)
                    {
                        const std::vector<std::string> rg = regionNames();
                        if (g_stack[i].arg < static_cast<int>(rg.size()))
                            part = gt::tr(rg[static_cast<size_t>(g_stack[i].arg)]);
                    }
                    crumb += part;
                }
                return crumb;
            }
            std::string pageKey() override
            {
                return fmt<64>("/%d/%d/%d", static_cast<int>(g_stack.size()), static_cast<int>(g_stack.back().id), g_stack.back().arg);
            }
            int chipCount() override
            {
                const int k = kind();
                return k < 0 ? 0 : trainer::chipCount(k);
            }
            int chip() override { return currentChip(kind()); }
            std::string chipName(int i) override { return trainer::chipName(kind(), i); }
            void chooseChip(int i) override { setChip(kind(), i); }
            bool chipsLeaveArrows() override { return kind() == PK_Mod; }
            bool chipsFitPage() override { return kind() == PK_Tune; }
            int rowAfterChip(const std::vector<Row> &rows) override { return firstRowAfterChip(g_stack.back(), rows); }
            int firstRow() override { return firstItemRow(g_stack.back().id); }
            void placed(const ui::tabmenu::Placed &p) override
            {
                const Level &lv = g_stack.back();
                if (g_audit.load())
                {
                    std::string d;
                    for (const Row &q : p.rows)
                    {
                        const char kc = q.kind == Row::Sub || q.open ? 'S' : q.kind == Row::Toggle ? 'T' : q.kind == Row::Adjust ? 'A' : q.kind == Row::Info ? 'N' : 'I';
                        d += std::string(1, kc) + "\t" + gt::plainText(q.label) + "\t" + gt::plainText(q.value) + "\t" + std::to_string(gt::plainText(rowHelp(lv, q)).size()) + "\x1e";
                    }
                    g_auditDump = std::move(d);
                }
                if (lv.id != Lv::Tuning)
                    return;
                // the orbit camera puts the car in the middle of what the panel leaves free
                const ui::menufit::Screen ps = ui::menufit::screenNow();
                tuning::setFrameShift(ui::menufit::freeCentreNdc(ui::menufit::placeNow(p.fs), p.x0 + p.w, ps.picX0, ps.picX1));
                vehicle::drawBelow(lv.arg, p.x0, p.y0 + p.h + p.fs * 0.5f, p.w, p.fs, p.alpha); // [sa] the paint page's colour grid, under the panel
            }

        private:
            static int kind() { return chipKindOf(g_stack.back()); }
        } g_pages;

        // [sa] "Choose another key" (sa_modkeymap.h): while it waits, this frame's keys and pad buttons belong to it, and the menu sees none of them (also the
        // frame after, so a key still held does not turn into a press for the menu). A tap on another row, the menu closing or a page change cancels it.
        void captureGlue()
        {
            static bool was = false;
            static size_t depth = 0;
            static int sel = -1;
            const bool cap = modkeymap::capturing();
            if (!cap && !was)
                return;
            if (cap)
            {
                if (!was)
                    depth = g_stack.size(), sel = g_stack.back().sel;
                else if (!g_open || depth != g_stack.size() || sel != g_stack.back().sel)
                    modkeymap::cancelCapture();
            }
            if (modkeymap::capturing())
            {
                std::vector<int> pressed;
                bool held = false;
                for (int k = 1; k < platform::KEY_MOUSE_LEFT && k < kPadUp; ++k) // keys only: a click on a row is not a key
                {
                    if (g_keys.edge(k))
                        pressed.push_back(k);
                    held = held || g_keys.now[k];
                }
                if (ui::overlay::keys().esc || ui::overlay::keys().back)
                    pressed.insert(pressed.begin(), platform::KEY_ESCAPE);
                static const int kPadMap[][2] = {{kPadUp, 0}, {kPadDown, 1}, {kPadLeft, 2}, {kPadRight, 3}, {kPadSouth, 4}, {kPadEast, 5}, {kPadWest, 6},
                                                 {kPadNorth, 7}, {kPadL1, 8}, {kPadR1, 9}, {kPadStart, 10}, {kPadSelect, 11}}; // = modkeymap::padButtonNames() order
                uint32_t pad = 0;
                for (const auto &m : kPadMap)
                    pad |= g_keys.now[m[0]] ? 1u << m[1] : 0u;
                modkeymap::captureFrame(pressed, pad, held);
            }
            for (int k = 0; k < 512; ++k)
            {
                g_keys.prev[k] = g_keys.now[k];
                if (g_keys.now[k])
                    g_keys.nextRepeat[k] = g_keys.t + 0.38;
            }
            was = cap;
        }

        // Once per host frame while the trainer is installed (draw()). `toggle`: F5 / Insert went down this frame.
        void menuFrame(bool toggleKey)
        {
            g_keys.begin(g_padHeld.load() | g_padInject.load() | ui::padnav::menuBits(ui::padnav::injected()));
            captureGlue();
            const bool yield = ui::pagesCovered() || (gtasa::controls::context() == gtasa::controls::Context::Menu && !screen2::menusThere()); // [sa] the pause menu is on the other screen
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
            ui::tabmenu::follow(g_pages);
            if (g_open && g_nav.tab() == "mods" && g_pendingModsPage >= 0) // [sa] openModsPage
            {
                push(Lv::Mods, g_pendingModsPage.exchange(-1));
                g_nav.focusContent();
                ui::tabmenu::followSelection();
            }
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
            g_takeKeys = !ui::overlay::touchOwned(); // [sa] worked by touch on the second screen: the game keeps its input
            g_takeUntil = !g_takeKeys ? 0.0 : std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() + 0.35;
            if (g_stack.empty())
                ui::tabmenu::reset(g_pages);

            g_pages.status = readStatus();
            // [uipolish2] `trainer goto A/B/C` (tests): from the main page, open the pages by their names
            {
                std::string path;
                {
                    std::lock_guard<std::mutex> lk(g_gotoMx);
                    path.swap(g_gotoPath);
                }
                if (!path.empty())
                {
                    const Status &s = g_pages.status;
                    std::vector<Row> rows;
                    g_stack.resize(1);
                    g_stack[0].sel = 0;
                    Level *lv = &g_stack.back();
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
                            if (((rows[i].kind == Row::Sub && rows[i].enter) || rows[i].open) && lower(gt::plainText(rows[i].label)).rfind(want, 0) == 0)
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
                                if (lower(gt::plainText(chipName(ck, c))).rfind(want, 0) == 0)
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
            ui::tabmenu::frame(g_pages);
        }
