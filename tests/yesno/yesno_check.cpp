// Which button a San Andreas help text names for yes and for no (src/game/sa_yesno_text.h): tools/yesno_check.py builds and runs it.
//   yesno_check            the cases below
//   yesno_check FILE       also every line of FILE (one text per line): the questions it finds (read only)
#include "game/sa_yesno_text.h"

#include <cstdio>
#include <fstream>
#include <string>

using gtasa::yesno::parseQuestion;

static int g_fails = 0;
static void checkAnswer(const char *text, char yes, char no)
{
    const gtasa::yesno::Question q = parseQuestion(text);
    const bool ok = q.yes == yes && q.no == no;
    std::printf("%s yes=%c no=%c  %s\n", ok ? "ok  " : "FAIL", q.yes ? q.yes : '-', q.no ? q.no : '-', text);
    g_fails += !ok;
}

int main(int argc, char **argv)
{
    // the game's questions
    checkAnswer("~>~ YES or ~<~ NO", '>', '<');
    checkAnswer("Press ~<~ to answer 'NO' or press ~>~ to answer 'YES'.", '>', '<');
    checkAnswer("Press ~<~ to answer NO or ~>~ for YES", '>', '<');
    checkAnswer("~<~ = YES ~>~ = NO", '<', '>');
    checkAnswer("To reply negatively press ~<~~n~To reply positively press ~>~", '>', '<');
    checkAnswer("Press ~>~ to agree or ~<~ to disagree", '>', '<');
    checkAnswer("When in a conversation, press ~>~ to respond positively and ~<~ to respond negatively.", '>', '<');
    checkAnswer("~X~ Buy~N~~T~ Back", 'X', 'T');
    checkAnswer("~x~ = Buy~N~~T~ = Back", 'x', 'T');
    checkAnswer("Are you sure? ~N~~x~ Confirm and quit.~N~~t~ Back to dance.", 'x', 't');
    checkAnswer("Use the ~h~left analog stick~w~ or ~<~ and ~>~ to select a meal.~N~~X~ Buy~N~~T~ Quit", 'X', 'T');
    checkAnswer("Press ~K~ to buy this property.", 'K', 0);
    // not questions
    checkAnswer("~x~ SELECT ~t~ EXIT ~<~~>~~u~~d~ NAVIGATE", 0, 0);
    checkAnswer("Press ~t~ to view the vehicles available to buy.", 0, 0);
    checkAnswer("Press ~X~ to skip to the end of the flight.~N~Press ~T~ to jump from the plane.", 0, 0);
    checkAnswer("~<~ ~>~ Change wager~N~~x~ Place wager~N~~q~ Max wager", 0, 0);
    checkAnswer("If you have previously completed a journey in a mission that you failed you may press ~>~ to activate a 'Trip Skip'.", 0, 0);
    checkAnswer("No tokens: yes or no", 0, 0);
    checkAnswer("", 0, 0);
    if (argc > 1)
    {
        std::ifstream in(argv[1]);
        std::string line;
        int n = 0;
        while (std::getline(in, line))
            if (const gtasa::yesno::Question q = parseQuestion(line.c_str()); q.any())
                std::printf("found yes=%c no=%c  %s\n", q.yes, q.no ? q.no : '-', line.c_str()), ++n;
        std::printf("%d questions in %s\n", n, argv[1]);
    }
    std::printf("%s\n", g_fails ? "yesno_check: FAILED" : "yesno_check: ok");
    return g_fails ? 1 : 0;
}
