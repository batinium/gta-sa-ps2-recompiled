// [sa] Shared by both trainer UIs (Field Kit panel and the legacy window): the vehicle / ped / weapon lists with category chips
// (All, then the categories) and the small ini that remembers the last category (trainer.ini next to sa.ini, SA_TRAINER_INI
// overrides; keys from older versions are ignored). Included by sa_trainer.cpp inside its anonymous namespace, before the pick list and the menu.

        enum PickKind { PK_Veh = 0, PK_Ped = 1, PK_Wep = 2, PK_Count = 3 };
        const char *const kPickName[PK_Count] = {"vehicles", "peds", "weapons"};
        constexpr int kChipAll = 0, kChipFirstCat = 1; // chips: All, then the categories
        // [sa] the unified menu's Mods tab has category chips too (sa_modmgr_view.h): not a trainer list, so no prefs entry; its chips
        // are the mod categories that exist, asked from sa_menu_tabs.cpp
        constexpr int PK_Mod = PK_Count;
        // [sa] the tuning garage's page has category chips too (sa_trainer_vehicle.h garageChips, ui.tune_chips); the last one is
        // remembered in trainer.ini under [tuning]
        constexpr int PK_Tune = PK_Count + 1;
        const char *const kTuneSection = "tuning";

        const std::vector<lists::Item> &pkItems(int k)
        {
            return k == PK_Veh ? lists::vehicles() : k == PK_Ped ? lists::peds() : lists::weapons();
        }
        const std::vector<lists::Item> &pkCats(int k)
        {
            return k == PK_Veh ? lists::vehicleCategories() : k == PK_Ped ? lists::pedCategories() : lists::weaponCategories();
        }
        int pkKindByName(const std::string &n)
        {
            for (int k = 0; k < PK_Count; ++k)
                if (n == kPickName[k])
                    return k;
            return -1;
        }
        using sa_util::lower; // std::tolower byte by byte (util/str.h)

        // ---- preferences: the last chip of each list ----
        struct Prefs
        {
            std::string chip[PK_Count];
            std::string tune; // PK_Tune
            bool loaded = false;
        } g_pk;

        std::string prefsPath() { return world::iniFolderFile("SA_TRAINER_INI", "trainer.ini"); }
        void prefsLoad()
        {
            if (g_pk.loaded)
                return;
            g_pk.loaded = true;
            std::ifstream in(prefsPath());
            std::string line;
            int k = -1;
            while (std::getline(in, line))
            {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                    line.pop_back();
                if (line.size() > 2 && line.front() == '[' && line.back() == ']')
                {
                    k = pkKindByName(line.substr(1, line.size() - 2));
                    if (line.substr(1, line.size() - 2) == kTuneSection)
                        k = PK_Tune;
                    continue;
                }
                const size_t eq = line.find('=');
                if (k < 0 || eq == std::string::npos)
                    continue;
                const std::string key = line.substr(0, eq), val = line.substr(eq + 1);
                if (key == "category")
                    (k == PK_Tune ? g_pk.tune : g_pk.chip[k]) = val;
            }
        }
        void prefsSave()
        {
            const std::string path = prefsPath(), tmp = path + ".tmp";
            {
                std::ofstream out(tmp, std::ios::trunc);
                if (!out)
                    return;
                out << "; Field Kit (F5): last category of each list. Safe to edit or delete.\n";
                for (int k = 0; k < PK_Count; ++k)
                {
                    out << "[" << kPickName[k] << "]\ncategory=" << g_pk.chip[k] << "\n";
                }
                if (!g_pk.tune.empty())
                    out << "[" << kTuneSection << "]\ncategory=" << g_pk.tune << "\n";
            }
            std::error_code ec;
            std::filesystem::rename(tmp, path, ec);
        }
        // ---- chips ----
        int chipCount(int k)
        {
            if (k == PK_Tune)
                return static_cast<int>(vehicle::garageChips().size());
            return k == PK_Mod ? menu::modChipCount() : kChipFirstCat + static_cast<int>(pkCats(k).size());
        }
        std::string chipName(int k, int chip)
        {
            if (k == PK_Mod)
                return menu::modChipLabel(chip);
            if (k == PK_Tune)
            {
                const std::vector<std::string> c = vehicle::garageChips();
                return chip >= 0 && chip < static_cast<int>(c.size()) ? c[static_cast<size_t>(chip)] : "";
            }
            return chip == kChipAll ? "All" : pkCats(k)[static_cast<size_t>(chip - kChipFirstCat)].name;
        }
        int currentChip(int k)
        {
            if (k == PK_Mod)
                return menu::modChipIndex();
            prefsLoad();
            if (k == PK_Tune) // the category used last; the first time (or a car without it): the first one, Body
            {
                const std::vector<std::string> c = vehicle::garageChips();
                for (size_t i = 0; i < c.size(); ++i)
                    if (c[i] == g_pk.tune)
                        return static_cast<int>(i);
                return 0;
            }
            for (int c = 0; c < chipCount(k); ++c)
                if (chipName(k, c) == g_pk.chip[k])
                    return c;
            return kChipFirstCat; // first time: the first category, not the whole list
        }
        void setChip(int k, int chip)
        {
            if (k == PK_Mod)
            {
                menu::setModChip(chip);
                return;
            }
            prefsLoad();
            const int n = chipCount(k);
            if (n <= 0)
                return;
            (k == PK_Tune ? g_pk.tune : g_pk.chip[k]) = chipName(k, ((chip % n) + n) % n);
            prefsSave();
        }
        // The items (indices into pkItems(k)) shown for a chip, in the list's own (alphabetical) order.
        std::vector<int> pkRows(int k, int chip)
        {
            const auto &items = pkItems(k);
            std::vector<int> rows;
            const std::string cat = chip >= kChipFirstCat ? chipName(k, chip) : "";
            for (int i = 0; i < static_cast<int>(items.size()); ++i)
                if (chip == kChipAll || cat == items[static_cast<size_t>(i)].cat)
                    rows.push_back(i);
            return rows;
        }
        // the text on the right of a list row: the sub-group, or the category on the All chip
        std::string pkValue(int k, const lists::Item &it, int chip)
        {
            const bool mixed = chip < kChipFirstCat;
            if (k == PK_Ped && it.note && it.note[0])
                return mixed ? std::string(it.note) + ", " + it.cat : it.note;
            return mixed && it.cat ? it.cat : "";
        }
