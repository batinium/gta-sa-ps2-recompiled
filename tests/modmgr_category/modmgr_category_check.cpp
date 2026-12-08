// Checks the mod categories (src/game/sa_modmgr_meta.h: classifyFile / classifyFiles / classifyFolder): fake mod folders made of
// small files, the primary category, several categories in one mod, the mod.ini `category=` override and that the order of the
// files never matters. No game, no disc, a scratch folder only (argv[1], default: the temp folder).
#include "game/sa_modmgr_meta.h"
#include "../test_files.h"

#include <cstdio>

namespace fs = std::filesystem;
using namespace gtasa::modmgr::meta;

static int g_fail = 0;
#define CHECK(c)                                                     \
    do                                                               \
    {                                                                \
        if (!(c))                                                    \
        {                                                            \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                \
        }                                                            \
    } while (0)

static fs::path mod(const fs::path &root, const std::string &name, const std::vector<std::string> &files)
{
    for (const std::string &f : files)
        sa_test::writeFile(root / name / f, "x");
    return root / name;
}

int main(int argc, char **argv)
{
    const fs::path root = (argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path()) / "category_mods";
    std::error_code ec;
    fs::remove_all(root, ec);

    // one file at a time
    Category c;
    CHECK(classifyFile("data/handling.cfg", c) && c == Category::Vehicles);
    CHECK(classifyFile("Models\\Infernus.DFF", c) && c == Category::Vehicles);
    CHECK(classifyFile("models/ak47.txd", c) && c == Category::Weapons);
    CHECK(classifyFile("data/weapon.dat", c) && c == Category::Weapons);
    CHECK(classifyFile("wmyst.dff", c) && c == Category::Peds);
    CHECK(classifyFile("anim/ped.ifp", c) && c == Category::Peds);
    CHECK(classifyFile("data/maps/area/area.ipl", c) && c == Category::Maps);
    CHECK(classifyFile("models/gta3.img", c) && c == Category::Maps);
    CHECK(classifyFile("audio/sfx/horn.wav", c) && c == Category::Audio);
    CHECK(classifyFile("cleo/speedo.cs", c) && c == Category::Scripts);
    CHECK(classifyFile("cleo/speedo/config.ini", c) && c == Category::Scripts);
    CHECK(classifyFile("models/hud.txd", c) && c == Category::UI);
    CHECK(classifyFile("models/mystery.dff", c) && c == Category::Other);
    CHECK(!classifyFile("Readme.txt", c));
    CHECK(!classifyFile("preview.png", c));
    CHECK(!classifyFile("mod.ini", c));

    {
        // a car pack: cars and their textures, a handling line, a picture and a readme
        const fs::path d = mod(root, "CarPack", {"models/infernus.dff", "models/infernus.txd", "models/banshee.dff", "models/banshee.txd", "data/handling.cfg",
                                                  "readme.txt", "preview.jpg"});
        const CategoryInfo i = classifyFolder(d);
        CHECK(i.primary == Category::Vehicles && !i.overridden && i.total == 5 && i.all().size() == 1);
    }
    {
        // a total conversion: many map files, one script, one sound: several categories, Maps first
        const fs::path d = mod(root, "Island", {"data/maps/isl/a.ipl", "data/maps/isl/b.ipl", "data/maps/isl/c.ipl", "data/maps/isl/a.col", "cleo/island.cs",
                                                 "audio/sfx/wave.wav", "models/gta3.img"});
        const CategoryInfo i = classifyFolder(d);
        CHECK(i.primary == Category::Maps && i.files[static_cast<int>(Category::Maps)] == 5);
        const std::vector<Category> all = i.all();
        CHECK(all.size() == 3 && all[0] == Category::Maps && i.has(Category::Scripts) && i.has(Category::Audio) && !i.has(Category::Vehicles));
    }
    {
        // a skin: peds first, its helper script and an unknown model are the other categories
        const fs::path d = mod(root, "Franklin", {"models/player.dff", "models/player.txd", "models/hands.dff", "cleo/skinswitch.cs"});
        const CategoryInfo i = classifyFolder(d);
        CHECK(i.primary == Category::Peds && i.has(Category::Scripts) && i.has(Category::Other));
    }
    {
        // a script and a doc; an empty folder
        const fs::path d = mod(root, "Speedo", {"cleo/speedo.cs", "cleo/speedo.ini", "doc/manual.txt"});
        CHECK(classifyFolder(d).primary == Category::Scripts);
        fs::create_directories(root / "Empty");
        const CategoryInfo e = classifyFolder(root / "Empty");
        CHECK(e.total == 0 && e.primary == Category::Other && e.all().empty());
    }
    {
        // the override in mod.ini replaces the primary one and joins the set
        const fs::path d = mod(root, "Override", {"models/mystery.dff", "models/mystery.txd"});
        CHECK(classifyFolder(d).primary == Category::Other);
        sa_test::writeFile(d / "mod.ini", "name=Override\ncategory = Weapons\n");
        const CategoryInfo i = classifyFolder(d);
        CHECK(i.primary == Category::Weapons && i.overridden && i.has(Category::Weapons) && i.has(Category::Other) && i.all()[0] == Category::Weapons);
        sa_test::writeFile(d / "mod.ini", "category=Peds / Skins\n");
        CHECK(classifyFolder(d).primary == Category::Peds);
        sa_test::writeFile(d / "mod.ini", "category=nonsense\n"); // an unknown value is ignored
        CHECK(classifyFolder(d).primary == Category::Other && !classifyFolder(d).overridden);
    }
    {
        // the order of the files never matters; a tie goes to the category listed first
        const std::vector<std::string> a = {"models/hud.txd", "models/fonts.txd", "models/banshee.dff"};
        const std::vector<std::string> b = {a[2], a[1], a[0]};
        const CategoryInfo x = classifyFiles(a), y = classifyFiles(b);
        CHECK(x.primary == y.primary && x.primary == Category::UI);
        for (int k = 0; k < kCategoryCount; ++k)
            CHECK(x.files[k] == y.files[k]);
        CHECK(classifyFiles({"a/x.wav", "b/banshee.dff"}).primary == Category::Vehicles);
    }
    for (int k = 0; k < kCategoryCount; ++k)
    {
        Category p;
        CHECK(parseCategory(categoryKey(static_cast<Category>(k)), p) && p == static_cast<Category>(k));
        CHECK(parseCategory(categoryLabel(static_cast<Category>(k)), p) && p == static_cast<Category>(k));
    }
    fs::remove_all(root, ec);
    std::printf(g_fail ? "modmgr_category_check: %d FAILED\n" : "modmgr_category_check: all ok\n", g_fail);
    return g_fail ? 1 : 0;
}
