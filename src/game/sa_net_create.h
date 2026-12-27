// [sa] Free roam: "Create your CJ" (docs/MULTIPLAYER.md "Free roam"). When a free roam begins without a save the player picks CJ's hair, clothes,
// tattoos and body with CJ in the picture beside the list, or skips it. Later it is in F2 (Create your CJ).
//
// The pieces are those of the game's own price list (sa_wardrobe.h), put on with the shops' commands, so they are in the next free roam save like
// clothes that were bought, and in the wardrobe at home. Fat and muscle are the game's stats 21 and 23, inside the range a gym or a restaurant
// reaches (0 to 1000). Meanwhile the game goes on for everybody else: CJ stands where he is, seen by the others, and can be neither hurt nor
// pushed. A fight, a race, a car, another world: the screen closes by itself and keeps what was picked.
// SA_NET_CREATECJ=0: no such screen. Control commands `createcj` (the page) and `createcj info`.
#pragma once

#include <cstdint>
#include <string>

namespace gtasa::net::create
{
    void install();                    // main thread, before the control channel starts; after freeroam's
    // ---- game thread ----
    void newWorld();                   // a free roam has begun without a save: the screen comes by itself
    bool createCamera(float src[3], float front[3], float up[3]); // false: the game's own
    // ---- any thread ----
    bool offered();                    // this game is a free roam that has the screen
    bool creating();                   // it is up, or about to be: nothing is saved, nobody is moved
    // ---- main thread ----
    void openCreate();                 // from F2; says why when it cannot be now
    bool createShown();
    void drawCreate();                 // once a host frame
}
