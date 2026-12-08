// Checks the Mod Bay's text helpers (src/game/sa_modmgr_meta.h): readme encodings, which file is the readme, the first useful
// paragraph, the generated summary, that describing a folder twice or in a different file order gives the same bytes, and that
// what the player edited is never overwritten. No game, no disc, a scratch folder only.
#include "game/sa_modmgr_meta.h"
#include "../test_files.h"
#include "util/file_io.h"

#include <cstdio>
#include <cstdlib>
#include <iostream>

namespace fs = std::filesystem;
using namespace gtasa::modmgr::meta;

static int g_fail = 0;
#define CHECK(c)                                                                          \
    do                                                                                    \
    {                                                                                     \
        if (!(c))                                                                         \
        {\
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                      \
            ++g_fail;                                                                     \
        }                                                                                 \
    } while (0)


// the same fake mod, files created in the given order
static void makeMod(const fs::path &dir, bool reversed)
{
    const std::string readme = std::string("==========\nCOP CAR PACK v1\n==========\n\nInstall: copy the files into your game folder and start it. Then read more.\n\n") +
                               "This pack replaces the police cars of Los Santos with a realistic caf\xE9 racer livery set made by a fan. It also adds new scripts.\n\nCredits: nobody in particular.\n";
    std::vector<std::pair<std::string, std::string>> files = {
        {"models/copcarla.dff", std::string(64, 'x')}, {"models/copcarla.txd", std::string(64, 'y')}, {"data/script/main.scm", std::string(64, 'z')},
        {"cleo/a.cs", "a"}, {"cleo/b.cs", "b"}, {"plugin.asi", "MZ"}, {"helper.dll", "MZ"}, {"Read Me.txt", readme},
        {"Instalar.txt", "Para instalar copie los archivos a la carpeta del juego y ejecute el juego dos veces para probarlo bien.\n"},
        {"changelog.txt", "v1: first release of this pack, with many many words in it so that it would look like prose indeed.\n"},
        {"mod.ini", "name=Cop Car Pack\nauthor=Somebody\n"}};
    if (reversed)
        std::reverse(files.begin(), files.end());
    for (const auto &f : files)
        sa_test::writeFile(dir / f.first, f.second);
}

int main()
{
    // encodings
    CHECK(toUtf8("caf\xE9") == "caf\xC3\xA9");                                  // Windows-1252
    CHECK(toUtf8("\xEF\xBB\xBFhi\r\nthere") == "hi\nthere");                    // UTF-8 BOM, CRLF
    CHECK(toUtf8("\xC3\xA9") == "\xC3\xA9");                                    // valid UTF-8 stays
    CHECK(toUtf8(std::string("\xFF\xFE" "h\0i\0", 6)) == "hi");                 // UTF-16 LE
    CHECK(toUtf8("a\x01" "b") == "ab");                                         // control characters dropped
    CHECK(toUtf8("\x93quoted\x94") == "\xE2\x80\x9Cquoted\xE2\x80\x9D");        // CP1252 curly quotes
    // which file is the readme
    CHECK(readmeScore("Read Me.txt") > readmeScore("notes.txt"));
    CHECK(readmeScore("Leeme.txt") >= 100);
    CHECK(readmeScore("README.md") >= 100);
    CHECK(readmeScore("Instalar.txt") == 10 && readmeScore("install.txt") == 10);
    CHECK(readmeScore("changelog.txt") == 0 && readmeScore("license.txt") == 0 && readmeScore("gta.dat") == 0 && readmeScore("a.dff") == 0);
    // first useful paragraph
    {
        const std::string t = "=====\nTITLE\n=====\n\nInstall: put it in the folder and then run the game twice to test it out ok.\n\nA big pack of racing cars for the city streets, with working lights and new sounds for every one.\n";
        CHECK(firstParagraph(t).rfind("A big pack of racing cars", 0) == 0);
        CHECK(firstParagraph("short.\n").empty());
        CHECK(firstParagraph("Install the files by copying them to the game folder and starting it up again for this to work.\n").find("Install") == 0); // only paragraph: used
        const std::string longp(900, 'a');
        CHECK(firstParagraph(longp + " " + longp, 100).size() <= 110);
    }
    // determinism: two scratch installs of the same mod, created in different file order
    const fs::path base = fs::temp_directory_path() / ("modmgr_meta_check_" + std::to_string(std::rand()));
    fs::remove_all(base);
    const fs::path a = base / "a" / "Cop Car Pack", b = base / "b" / "Cop Car Pack";
    makeMod(a, false);
    makeMod(b, true);
    CHECK(describeFolder(a));
    CHECK(describeFolder(b));
    CHECK(sa_util::readFile(a / kAboutFile) == sa_util::readFile(b / kAboutFile));
    CHECK(sa_util::readFile(a / "mod.ini") == sa_util::readFile(b / "mod.ini"));
    const std::string about = sa_util::readFile(a / kAboutFile), ini = sa_util::readFile(a / "mod.ini");
    CHECK(about.find("summary: Changes 1 model (copcarla)") != std::string::npos);
    CHECK(about.find("2 CLEO scripts") != std::string::npos);
    CHECK(about.find("main.scm") != std::string::npos);
    CHECK(about.find("2 PC plug-in files") != std::string::npos);
    CHECK(about.find("source: Read Me.txt") != std::string::npos);
    CHECK(about.find("caf\xC3\xA9") != std::string::npos);
    CHECK(ini.find("description=This pack replaces the police cars") != std::string::npos);
    CHECK(ini.find("description_source=readme Read Me.txt") != std::string::npos);
    CHECK(ini.find("name=Cop Car Pack") != std::string::npos && ini.find("author=Somebody") != std::string::npos); // the mod's own lines stay
    // idempotent: a second run changes nothing and returns false
    CHECK(!describeFolder(a));
    CHECK(sa_util::readFile(a / "mod.ini") == ini && sa_util::readFile(a / kAboutFile) == about);
    // the player edits: saved to mod.ini, noted, and a forced re-describe keeps them
    std::string why;
    CHECK(saveMeta(a, {{"description", "My own words about this pack."}, {"author", "Me"}}, why));
    CHECK(iniGet(a / "mod.ini", "description") == "My own words about this pack.");
    CHECK(iniGet(a / "mod.ini", "author") == "Me");
    CHECK(iniGet(a / "mod.ini", "edited") == "description,author");
    CHECK(describeFolder(a, true));
    CHECK(iniGet(a / "mod.ini", "description") == "My own words about this pack.");
    CHECK(iniGet(a / "mod.ini", "author") == "Me");
    // emptying a field gives it back to the automatic text and drops it from the note
    CHECK(saveMeta(a, {{"description", ""}}, why));
    CHECK(iniGet(a / "mod.ini", "description").empty() && iniGet(a / "mod.ini", "edited") == "author");
    CHECK(describeFolder(a, true));
    CHECK(iniGet(a / "mod.ini", "description").find("This pack replaces") == 0);
    // an author's own description in mod.ini is never replaced
    {
        const fs::path c = base / "c" / "Own";
        sa_test::writeFile(c / "mod.ini", "description=The author wrote this.\n");
        sa_test::writeFile(c / "x.dff", "d");
        sa_test::writeFile(c / "readme.txt", "A long readme that talks about everything this little test mod does for the game and its players.\n");
        CHECK(describeFolder(c));
        CHECK(iniGet(c / "mod.ini", "description") == "The author wrote this.");
        CHECK(iniGet(c / "mod.ini", "description_source").empty());
        CHECK(sa_util::readFile(c / kAboutFile).find("source: readme.txt") != std::string::npos);
    }
    // a mod with no readme at all gets the generated summary as its description
    {
        const fs::path d = base / "d" / "Bare";
        sa_test::writeFile(d / "a.cs", "x");
        CHECK(describeFolder(d));
        CHECK(iniGet(d / "mod.ini", "description") == "1 CLEO script.");
        CHECK(iniGet(d / "mod.ini", "description_source") == "summary");
        const std::string before = sa_util::readFile(d / kAboutFile);
        CHECK(describeFolder(d, true));
        CHECK(sa_util::readFile(d / kAboutFile) == before); // the file it made is never taken for a readme
        CHECK(readmeScore(kAboutFile) == 0);
    }
    fs::remove_all(base);
    std::printf(g_fail ? "modmgr_meta_check: %d FAILED\n" : "modmgr_meta_check: all ok\n", g_fail);
    return g_fail ? 1 : 0;
}
