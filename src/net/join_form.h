// [bully] [sa] What a player typed to join a game (the forms of the Multiplayer page), without a window: tests/net/net_test.cpp.
#pragma once

#include "net/invite.h"
#include "net/meet_address.h"
#include "net/seal.h"

#include <algorithm>
#include <cctype>
#include <string>

namespace sa_net
{
    inline constexpr size_t kNearCodeLetters = 8; // freshCode(): a game in the own network

    // a join code and nothing else, as people type or read it out ("abcd-2345", "ABCD 2345 EFGH"); an address has dots
    inline bool looksLikeCode(const std::string &typed)
    {
        const bool plain = std::all_of(typed.begin(), typed.end(), [](unsigned char c) { return c < 0x80 && (std::isalnum(c) || c == '-' || c == ' '); });
        const size_t letters = cleanCode(typed).size();
        return plain && (letters == kNearCodeLetters || letters == kOpenCodeLetters);
    }
    struct Typed
    {
        std::string address, code;
    };
    // the two fields as they are meant: a code typed into the address, with none in its own field, is the code
    inline Typed readTyped(const std::string &address, const std::string &code)
    {
        if (cleanCode(code).empty() && looksLikeCode(address))
            return {"", cleanCode(address)};
        return {address, cleanCode(code)};
    }
    // Is the form over? `in`: this player is in a game by now, however he got there. `missingMs`: for how long the game whose code it asks for
    // has not answered. A host that loads a place is silent for some seconds, and nobody wants to type a code twice.
    enum class JoinForm { Stays, In, Gone };
    inline constexpr double kPickedGoneMs = 12000.0;
    inline JoinForm joinFormNow(bool in, double missingMs) { return in ? JoinForm::In : missingMs > kPickedGoneMs ? JoinForm::Gone : JoinForm::Stays; }
}
