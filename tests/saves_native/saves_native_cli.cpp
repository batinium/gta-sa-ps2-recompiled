// The launcher's native saves code (launcher/model/saves_native.h) as a command line, for tools/saves_native_check.py:
//   saves_native_cli DATA_DIR COMMAND [ARGS...]   prints the answer's JSON on one line; a failure prints {"error": ..., "message": ...}
// SAVES_CLI_CARD=PREFIX,FOLDER,NAME,SAVEFILE makes it another game's card (Bully: BASLUS-21269,BASLUS-21269BULLY000,Bully,BullyFile);
// with ,SAVESIZE,TAG,TITLE,QUICKMARK behind it one whose save files are checked, and a second such card after a ';' is the launcher's other title
//   saves_native_cli DATA_DIR export-both|restore-both ID ID2 DATA_DIR2 FILE   the two titles of SAVES_CLI_CARD in one file
#include "model/saves_native.h"
#include "util/env.h"

#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: saves_native_cli DATA_DIR COMMAND [ARGS...]\n");
        return 2;
    }
    std::vector<std::string> args(argv + 2, argv + argc);
    static std::vector<std::string> card[2]; // kept: CardGame holds pointers
    static launcher::savesnative::CardGame games[2];
    if (const char *c = std::getenv("SAVES_CLI_CARD"))
    {
        std::stringstream all(c);
        int count = 0;
        for (std::string one; count < 2 && std::getline(all, one, ';'); ++count)
        {
            std::vector<std::string> &p = card[count];
            std::stringstream in(one);
            for (std::string part; std::getline(in, part, ',');)
                p.push_back(part);
            if (p.size() < 4)
                break;
            games[count] = {p[0].c_str(), p[1].c_str(), p[2].c_str(), p[3].c_str()};
            if (p.size() >= 8)
                games[count].saveSize = std::strtoul(p[4].c_str(), nullptr, 10), games[count].saveTag = p[5].c_str(), games[count].title = p[6].c_str(),
                p[7] = "\n" + p[7] + "\n", games[count].quickMark = p[7].c_str();
        }
        if (count == 2)
            games[0].others = &games[1], games[0].otherCount = 1;
    }
    games[0].psv = games[1].psv = sa_env::is1("SAVES_CLI_PSV"); // 1: a game whose import takes .psv files (core/game.h psvSaves)
    launcher::savesnative::setCard(games[0]);
    launcher::savesnative::Outcome out;
    if (args.size() == 2 && (args[0] == "verify-saves-only" || args[0] == "import-saves-only"))
        out = launcher::savesnative::importSavesOnly(argv[1], args[1], args[0] == "import-saves-only");
    else if (args.size() == 5 && args[0].find("-both") != std::string::npos)
    {
        const std::vector<launcher::savesnative::TitleCard> titles = {{args[1], games[0], argv[1]}, {args[2], games[1], args[3]}};
        out = args[0] == "export-both" ? launcher::savesnative::exportTitles(titles, args[4]) : launcher::savesnative::restoreTitles(titles, args[4]);
    }
    else
        out = launcher::savesnative::run(std::filesystem::path(argv[1]), args);
    if (!out.ok)
    {
        std::printf("{\"error\": \"%s\", \"message\": \"%s\"}\n", out.errorCode.c_str(), out.errorMessage.c_str());
        return 1;
    }
    std::printf("%s\n", out.json.c_str());
    return 0;
}
