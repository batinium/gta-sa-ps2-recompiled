// The PC's cheat words (src/game/sa_typedcheats_core.h): every word typed gives its own cheat once, no word is hidden behind another, ordinary
// play cannot write one, and the map key is a letter only inside a word. Run by tools/typed_cheats_check.py.
#include "game/sa_typedcheats_core.h"

#include <cstdio>
#include <cstring>
#include <string>

using namespace gtasa::typedcheats;

static int g_fail = 0;
#define CHECK(x) \
    do \
    { \
        if (!(x)) \
            std::printf("FAILED line %d: %s\n", __LINE__, #x), ++g_fail; \
    } while (0)

int main()
{
    Typed all;
    for (const Word &w : kWords)
    {
        Typed t;
        for (const char *noise : {"", "WASD"}) // on its own, and straight after running about
        {
            for (const char *c = noise; *c; ++c)
                t.push(*c);
            int fired = 0;
            for (const char *c = w.word; *c; ++c)
            {
                CHECK(all.push(*c) == (c[1] ? -1 : w.slot));
                if (const int s = t.push(*c); s >= 0)
                {
                    CHECK(!c[1] && s == w.slot);
                    ++fired;
                }
            }
            CHECK(fired == 1);
        }
        CHECK(w.slot >= 0 && w.slot < 90 && w.slot != 34 && w.slot != 59 && std::strlen(w.word) >= 6);
        // keys that are held or tapped all the time (moving, jumping aside, weapons, camera, radio): no word is made of them alone
        CHECK(std::strspn(w.word, "WASDQEFCXZVBH") < std::strlen(w.word));
    }
    Typed t;
    for (char c : std::string("WWAEZAK"))
        t.push(c);
    CHECK(t.wants('M', 200) && !t.wants('M', 5000)); // AEZAKMI; a pause and the map key is the map key
    t.push('M');
    CHECK(t.wants('M', 5) && !t.wants('M', 1000)); // counted already / pressed again
    Typed play;
    for (char c : std::string("WASDWWA"))
        play.push(c);
    CHECK(!play.wants('M', 50)); // running and opening the map
    Typed two;
    for (char c : std::string("HES"))
        two.push(c);
    CHECK(two.nextOf("YO") == 1 && two.nextOf("OY") == 0); // two keys in one picture
    std::printf("typed_cheats_check: %s, %zu words (%d failure(s))\n", g_fail ? "FAILED" : "ok", std::size(kWords), g_fail);
    return g_fail ? 1 : 0;
}
