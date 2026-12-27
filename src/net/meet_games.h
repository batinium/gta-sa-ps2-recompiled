// [sa] The games that share the meeting point (server/meeting/rooms.mjs kSections has the same list): the name a game gives itself
// (core::net::start, launcher/core/game.h netGame), its section there and its number on a host's card. A game that is not here uses the old
// requests, which name no game, and works as before.
#pragma once

#include "net/invite.h"

namespace sa_net
{
    struct MeetGame
    {
        const char *name;    // what versionNumber() is made with, and what a player reads
        const char *section;
        uint8_t number;      // never changes; 0 on a card: not said
    };
    // shared-ok: one server for all of them; nothing else may ask which game this is
    inline constexpr MeetGame kMeetGames[] = {
        {"San Andreas", "sa", 1}, {"Bully", "bully", 2}, {"GTA Liberty City Stories", "lcs", 3}, {"GTA Vice City Stories", "vcs", 4}};
    inline constexpr size_t kCardVersionBytes = 12;

    inline const MeetGame *meetGame(const std::string &name)
    {
        for (const MeetGame &g : kMeetGames)
            if (name == g.name)
                return &g;
        return nullptr;
    }

    // Whose version number is it? True only when it is proven: `number` and `said` (from a card, so from a stranger) make it, or, for a card of
    // 0.1.2, which says neither, exactly one of the versions 0.0.0 to 0.9.30 does.
    inline bool gameOfNumber(uint32_t versionIs, uint8_t number, const std::string &said, std::string &game, std::string &version)
    {
        for (const MeetGame &g : kMeetGames)
            if (g.number == number && !said.empty() && versionNumber(said, g.name) == versionIs)
                return game = g.name, version = said, true;
        int found = 0;
        for (const MeetGame &g : kMeetGames)
            for (int minor = 0; minor <= 9; ++minor)
                for (int patch = 0; patch <= 30; ++patch)
                    if (const std::string v = "0." + std::to_string(minor) + "." + std::to_string(patch); versionNumber(v, g.name) == versionIs)
                        game = g.name, version = v, ++found;
        if (found != 1)
            game.clear(), version.clear();
        return found == 1;
    }
}
