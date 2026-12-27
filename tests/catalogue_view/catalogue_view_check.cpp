// Plain C++ check of what Mods > Catalogue shows (launcher/model/catalogue_view.h): the search, the filters, the sections, the order.
#include "model/catalogue_view.h"

#include <chrono>
#include <cstdio>

using namespace launcher::catview;

static int g_fail = 0;
#define CHECK(c)                                                       \
    do                                                                 \
    {                                                                  \
        if (!(c))                                                      \
        {                                                              \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);          \
            ++g_fail;                                                  \
        }                                                              \
    } while (0)

static bool found(const char *text, const char *typed) { return fits(plainLetters(text), searchWords(typed)); }

static Entry entry(const char *name, Category c, long mb = -1)
{
    Entry e;
    e.name = e.text = plainLetters(name);
    e.category = c;
    e.sizeMb = mb;
    return e;
}

static void searchRules()
{
    CHECK(plainLetters("J\u00e9ssica NAT\u00c1LIA (Firefly)") == "jessica natalia firefly");
    CHECK(plainLetters("  A--b__c  ") == "a b c");
    CHECK(plainLetters("").empty() && plainLetters("...!?").empty() && searchWords(" .. ").empty());
    // Turkish: dotted and dotless, both ways
    CHECK(plainLetters("I\u015eIK \u0130zmir \u0131l\u0131k \u011f\u00fc\u00e7\u00f6") == "isik izmir ilik guco");
    CHECK(found("I\u015eIK", "\u0131\u015f\u0131k") && found("\u0130zmir", "izmir") && found("izmir", "\u0130ZM\u0130R") && found("\u0131\u015f\u0131k", "ISIK"));
    CHECK(plainLetters("Stra\u00dfe \u00c6ther \u0141\u00f3d\u017a \u0152uvre \u0160\u0219") == "strasse aether lodz oeuvre ss");
    CHECK(plainLetters("e\u0301") == "e"); // the accent as a letter of its own
    CHECK(plainLetters("\u0415\u041b\u041a\u0410 \u0401\u043b\u043a\u0430 \u0419") == "\u0435\u043b\u043a\u0430 \u0435\u043b\u043a\u0430 \u0438"); // Russian capitals, io, short i
    CHECK(found("OG Loc's party", "locs") && found("OG Loc\u2019s party", "loc's") && found("OG Loc's party", "loc"));
    CHECK(found("RoSA Project Evolved J\u00e9ssica", "jessica rosa") && found("RoSA Project Evolved", "evolved   PROJ"));
    CHECK(!found("RoSA Project Evolved", "rosa snow") && found("anything", ""));
    CHECK(plainLetters("caf\xC3").size() >= 3); // cut off in the middle of a letter: no crash
}

static void sections()
{
    CHECK(categoryOf("maps") == Category::Maps && categoryOf("Maps / World") == Category::Maps && categoryOf("whole_game") == Category::WholeGame &&
          categoryOf("missions") == Category::Missions);
    CHECK(categoryOf("") == Category::Other && categoryOf("space ships") == Category::Other);

    std::vector<Entry> e = {entry("Zebra map", Category::Maps, 5), entry("Odd thing", Category::Other), entry("alpha map", Category::Maps),
                            entry("Beta map", Category::Maps, 2), entry("Mission one", Category::Missions, 1)};
    CHECK(grouped(e) && !grouped({entry("x", Category::Other)}) && !grouped({}));
    View v = arrangeEntries(e, {}, 0, Sort::Name);
    CHECK(v.sections.size() == 3 && v.shown == 5 && v.hidden == 0); // no empty section
    CHECK(v.sections[0].category == Category::Maps && v.sections[1].category == Category::Missions && v.sections[2].category == Category::Other);
    CHECK((v.sections[0].rows == std::vector<int>{2, 3, 0}) && v.sections[0].total == 3);
    v = arrangeEntries(e, {}, 0, Sort::Size); // the unknown size last
    CHECK((v.sections[0].rows == std::vector<int>{3, 0, 2}));
    v = arrangeEntries(e, {}, 0, Sort::Listed);
    CHECK((v.sections[0].rows == std::vector<int>{0, 2, 3}));
    v = arrangeEntries(e, searchWords("map ALPHA"), 0, Sort::Name);
    CHECK(v.sections.size() == 1 && v.shown == 1 && v.sections[0].total == 3 && v.hidden == 0);
    v = arrangeEntries(e, searchWords("nothing like it"), 0, Sort::Name);
    CHECK(v.sections.empty() && v.shown == 0 && v.hidden == 0);
}

static void filters()
{
    std::vector<Entry> e = {entry("a", Category::Maps), entry("b", Category::Maps), entry("c", Category::UI)};
    e[0].worksHere = e[1].worksHere = true;
    e[1].installed = e[1].update = true;
    CHECK(arrangeEntries(e, {}, WorksHere, Sort::Name).hidden == 1 && arrangeEntries(e, {}, Installed, Sort::Name).shown == 1);
    CHECK(arrangeEntries(e, {}, WorksHere | NotInstalled, Sort::Name).shown == 1 && arrangeEntries(e, {}, Updates, Sort::Name).hidden == 2);
    CHECK(arrangeEntries(e, searchWords("c"), Installed, Sort::Name).hidden == 1); // of what fits the search only
    CHECK(passing(e, WorksHere) == 2 && passing(e, Installed) == 1 && passing(e, NotInstalled) == 2 && passing(e, Updates) == 1);
    e[2].pinned = true; // an open card stays, and is not counted as something that passes
    CHECK(arrangeEntries(e, {}, Installed, Sort::Name).shown == 2 && passing(e, Installed) == 1);
    CHECK(flipped(0, Installed) == Installed && flipped(Installed, NotInstalled) == NotInstalled && flipped(NotInstalled | WorksHere, Installed) == (Installed | WorksHere) &&
          flipped(Installed, Installed) == 0 && flipped(Installed, Updates) == (Installed | Updates));
}

static void many()
{
    std::vector<Entry> e;
    for (int i = 0; i < 300; ++i)
        e.push_back(entry(("Mod " + std::to_string(i) + std::string(400, 'x') + " tail").c_str(), Category(i % core::modmeta::kCategoryCount), i));
    const auto start = std::chrono::steady_clock::now();
    size_t shown = 0;
    for (int i = 0; i < 100; ++i)
        shown += size_t(arrangeEntries(e, searchWords("tail mod"), WorksHere * (i & 1), Sort::Size).shown);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 100;
    CHECK(shown == 50 * 300);
    std::printf("300 entries: %.3f ms a frame\n", ms);
    CHECK(ms < 5);
}

int main()
{
    searchRules();
    sections();
    filters();
    many();
    std::printf(g_fail ? "%d FAILED\n" : "all ok\n", g_fail);
    return g_fail ? 1 : 0;
}
