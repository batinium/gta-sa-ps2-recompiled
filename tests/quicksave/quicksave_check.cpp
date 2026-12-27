// The quick saves' files without a game (src/util/quicksave_file.h): what is written, what is refused, what stays of each kind.
#include "game/sa_quicksave_car.h"
#include "util/quicksave_file.h"

#include "test_files.h"

#include <cmath>
#include <cstdio>

namespace
{
    namespace fs = std::filesystem;
    namespace quick = sa_util::quicksave;
    int g_failed = 0, g_checks = 0;

    void check(bool ok, const char *what)
    {
        ++g_checks;
        if (!ok)
            ++g_failed, std::printf("FAIL: %s\n", what);
    }

    std::string madeUpSave() // what the game checks, nothing else
    {
        std::string s(quick::kSaveSize, '\0');
        s.replace(0, 5, "BLOCK");
        sa_test::setWord(s, 5, quick::kGameVersion);
        s[5 + 0x86] = 13, s[5 + 0x87] = 37;
        sa_test::setWord(s, 5 + 0x94, 90u * 60000u);
        uint32_t sum = 0;
        for (size_t i = 0; i < s.size() - 4; ++i)
            sum += static_cast<uint8_t>(s[i]);
        sa_test::setWord(s, s.size() - 4, sum);
        return s;
    }

    void files(const fs::path &folder)
    {
        const std::string save = madeUpSave();
        for (int i = 0; i < 5; ++i)
        {
            quick::Info a, q;
            a.kind = quick::Kind::Auto;
            a.time = q.time = 1700000000 + i * 60;
            a.title = "Big\nSmoke", a.place = "Ganton", a.heading = 135.0f;
            check(quick::storeSave(folder, save, a).empty() && quick::storeSave(folder, save, q).empty(), "a save is stored");
        }
        sa_test::writeFile(folder / "auto-x.sav.tmp-1", "half");
        sa_test::writeFile(folder / "broken.sav", save.substr(0, 1000));
        quick::Info last;
        last.time = 1700000000 + 4 * 60; // the same second as the newest quick save
        check(quick::storeSave(folder, save, last).empty() && fs::exists(last.path), "two saves in one second are two files");
        const std::vector<quick::Info> all = quick::listSaves(folder);
        int autos = 0;
        for (const quick::Info &i : all)
            autos += i.kind == quick::Kind::Auto;
        check(all.size() == 6 && autos == 3, "three of each kind stay, a broken file is not listed");
        check(all.front().time == 1700000240 && all.back().time >= 1700000120, "the newest, newest first");
        check(!fs::exists(folder / "auto-x.sav.tmp-1"), "half a file of an ended game goes");
        check(fs::exists(folder / "broken.sav"), "a file that is no save is left alone");
        for (const quick::Info &i : all)
            if (i.kind == quick::Kind::Auto)
            {
                check(i.title == "Big Smoke" && i.place == "Ganton" && i.heading == 135.0f, "title, place and heading come back on one line each");
                check(i.hour == 13 && i.minute == 37 && i.playMs == 90u * 60000u, "clock and playing time are the game's");
                break;
            }
        std::string bytes;
        check(sa_util::readFile(all.front().path, bytes) && bytes.compare(0, quick::kSaveSize, save) == 0, "the game's bytes are unchanged");
    }

    void clockSetBack(const fs::path &folder)
    {
        const std::string save = madeUpSave();
        quick::Info i;
        for (int n = 0; n < 3; ++n)
            i.time = 1700000000 + n * 60, quick::storeSave(folder, save, i);
        i.time = 1600000000;
        check(quick::storeSave(folder, save, i).empty() && fs::exists(i.path) && quick::listSaves(folder).size() == 3, "a save made after the clock was set back stays");
        quick::Info m;
        m.kind = quick::Kind::Mission, m.time = 1700000000, quick::storeSave(folder, save, m);
        const fs::path before = m.path;
        m.time = 1600000000;
        check(quick::storeSave(folder, save, m).empty() && fs::exists(m.path) && !fs::exists(before), "the save before a mission as well");
    }

    void refusals()
    {
        std::string s = madeUpSave();
        check(!*quick::saveProblem(s) && !*quick::saveProblem(s + "more"), "a good save is taken");
        check(*quick::saveProblem(s.substr(0, 5000)), "half a save is refused");
        s[4000] = 1;
        check(*quick::saveProblem(s), "a changed byte is refused");
        sa_test::setWord(s = madeUpSave(), 5, 0x35DA8175u);
        check(*quick::saveProblem(s), "a PC save is refused");
    }

    void ownSlots(const fs::path &card)
    {
        const fs::path folder = card / quick::kSlotFolder;
        sa_test::writeFile(folder / "3  Old one.b", madeUpSave());
        sa_test::writeFile(folder / "4  Other.b", madeUpSave());
        sa_test::writeFile(folder / "5  Half.b", "BLOCK");
        sa_test::writeFile(folder / "icon.sys", "x");
        auto all = quick::listSlots(folder);
        check(!all[2].path.empty() && !all[3].path.empty() && all[4].path.empty() && all[0].path.empty(), "the saves are found by their slot, a broken one is not");
        check(all[2].heading < 0.0f && all[2].time > std::time(nullptr) - 60 && all[2].time <= std::time(nullptr) + 2, "with the time the file was written, and without a direction");
        quick::Info i;
        check(quick::storeSlot(folder, madeUpSave(), 3, i).empty() && fs::exists(i.path), "a save goes into a slot");
        int in3 = 0;
        for (const auto &e : fs::directory_iterator(folder))
            in3 += quick::saveSlotOf(e.path().filename().string()) == 3;
        check(in3 == 1 && fs::file_size(i.path) == quick::kSaveSize && fs::exists(folder / "4  Other.b") && fs::exists(folder / "icon.sys"), "one save in it, the game's bytes only, and nothing else is touched");
        check(!quick::storeSlot(folder, "BLOCK", 3, i).empty() && fs::exists(quick::listSlots(folder)[2].path), "half a save replaces nothing");
        check(!quick::storeSlot(folder, madeUpSave(), 9, i).empty() && !quick::saveSlotOf("9  x.b") && !quick::saveSlotOf("12 x.b"), "there are eight slots");
    }

    void theCar(const fs::path &folder)
    {
        namespace car = gtasa::quicksave::car;
        car::Record r;
        r.model = 411, r.type = 0, r.colours[0] = 3, r.colours[1] = 99, r.paintjob = 2, r.parts = {1010, 1080, 1087}, r.nitro = 7, r.health = 640.5f, r.dirt = 3.25f;
        r.m[9] = 2488.1f, r.m[10] = -1666.25f, r.m[11] = 12.9f;
        const std::string line = car::toLine(r);
        car::Record back;
        check(car::fromLine(line, back) && back.model == 411 && back.colours[1] == 99 && back.paintjob == 2 && back.parts.size() == 3 && back.parts[2] == 1087 && back.nitro == 7, "a car comes back from its line");
        check(std::fabs(back.m[10] + 1666.25f) < 0.01f && std::fabs(back.health - 640.5f) < 0.1f && std::fabs(back.dirt - 3.25f) < 0.01f, "its place, health and dirt too");
        check(!car::fromLine("v1 model=411", back) && !car::fromLine("v2 model=411 m=0,1,0,0,0,1,0,0,0,1,0,0", back) && !car::fromLine("v1 model=3 m=0,1,0,0,0,1,0,0,0,1,0,0", back), "a line without a matrix, of another version or with no vehicle is refused");
        quick::Info i;
        i.kind = quick::Kind::Quick, i.time = 1700001000, i.car = line;
        check(quick::storeSave(folder, madeUpSave(), i).empty(), "a save with a car is stored");
        std::string bytes;
        quick::Info read;
        check(sa_util::readFile(i.path, bytes) && quick::readSaveInfo(bytes, read) && read.car == line, "the car is in the file's trailer");
        i.car.clear(), i.time += 1;
        quick::storeSave(folder, madeUpSave(), i);
        check(sa_util::readFile(i.path, bytes) && quick::readSaveInfo(bytes, read = {}) && read.car.empty(), "a save on foot has none");
    }

    void cannotWrite(const fs::path &folder)
    {
        sa_test::writeFile(folder / "file", "x"); // a file where the folder should be
        quick::Info i;
        check(!quick::storeSave(folder / "file" / "quicksaves", madeUpSave(), i).empty(), "a save that cannot be written says so");
    }
}

int main(int argc, char **argv)
{
    const fs::path folder = fs::path(argc > 1 ? argv[1] : ".") / "quicksaves";
    files(folder);
    clockSetBack(folder.parent_path() / "clock");
    refusals();
    ownSlots(folder.parent_path());
    theCar(folder);
    cannotWrite(folder);
    std::printf("quicksave: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
