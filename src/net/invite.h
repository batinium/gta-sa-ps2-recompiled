// [sa] The text a host sends to friends and they paste: in the launcher's Multiplayer page and on the game's (docs/MULTIPLAYER.md).
//
//   Join my San Andreas game (version 0.1.2)
//   Address: 192.168.1.20:7777 or 100.101.102.103:7777
//   Code: ABCD2345
//
// It may come back with anything around it (a chat's name and time, quote marks, one line instead of three). What is read: up to
// kInviteAddresses addresses, the code and the version. All of them are tried in their order, so nobody has to know which one fits.
// The words are the same in every language, or the other side could not read them.
#pragma once

#include "net/seal.h"
#include "net/udp.h"
#include "util/crc32.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace sa_net
{
    inline constexpr size_t kInviteAddresses = 4;

    // [bully] The number a Hello, a Look and the meeting point carry, so that only the same version of the same game plays together. San
    // Andreas' is the CRC-32 of its version, as it always was; the name of any other game changes it (the two CRCs of "San Andreas" cancel).
    inline uint32_t versionNumber(const std::string &version, const std::string &game = "San Andreas")
    {
        const auto crc = [](const std::string &t) { return sa_util::crc32(reinterpret_cast<const uint8_t *>(t.data()), t.size()); };
        return crc(version) ^ crc(game) ^ crc("San Andreas");
    }

    struct Invite
    {
        std::vector<Address> at; // the host's addresses, the likeliest first
        std::string code;        // cleanCode(); "": the game is open to everybody who knows the address
        std::string version;     // "" when the text does not say
        std::string game = "San Andreas"; // [bully] whose game: the first line names it
    };

    inline std::string inviteText(const Invite &i)
    {
        std::string t = "Join my " + i.game + " game" + (i.version.empty() ? std::string() : " (version " + i.version + ")") + "\nAddress: ";
        for (size_t k = 0; k < i.at.size() && k < kInviteAddresses; ++k)
            t += (k ? " or " : "") + addressText(i.at[k]);
        return t + (i.code.empty() ? std::string() : "\nCode: " + i.code);
    }

    // A new join code: eight letters and digits that are not mistaken for each other (no 0 O 1 I L).
    // For friends on the internet twelve of them (net/meet_address.h says why).
    inline std::string freshCode(size_t letters = 8)
    {
        static const char kLetters[] = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";
        std::random_device random;
        std::uniform_int_distribution<size_t> pick(0, sizeof kLetters - 2);
        std::string c;
        while (c.size() < letters)
            c += kLetters[pick(random)];
        return c;
    }

    // A code for the internet runs out after an hour, so one that got into wrong hands does not open every later game. `made`, `now`: seconds since 1970
    // (net.codetime in sa.ini). The seconds it is still good; 0: too old, or a time that is missing or lies ahead
    inline constexpr int64_t kCodeSeconds = 3600;
    inline int64_t codeSecondsLeft(int64_t made, int64_t now)
    {
        if (made <= 0 || made > now + 600 || now - made >= kCodeSeconds)
            return 0;
        return std::min(kCodeSeconds, kCodeSeconds - (now - made));
    }

    // "ABCD-2345-EFGH": easier to read out; cleanCode() takes the dashes away again
    inline std::string codeText(std::string code)
    {
        if (code.size() == 8 || code.size() == 12)
            for (size_t at = code.size() - 4; at > 0; at -= 4)
                code.insert(at, "-");
        return code;
    }

    // False: no address in it. `text` is whatever was in the clipboard: only its first 2000 bytes are looked at.
    inline bool parseInvite(const std::string &text, Invite &out)
    {
        out = {};
        std::vector<std::string> words(1);
        for (char c : text.substr(0, 2000))
        {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == ':' || c == '-')
                words.back() += c;
            else if (!words.back().empty())
                words.emplace_back();
        }
        const auto is = [](std::string w, const char *what) {
            while (!w.empty() && w.back() == ':')
                w.pop_back();
            std::transform(w.begin(), w.end(), w.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return w == what;
        };
        for (size_t k = 0; k < words.size(); ++k)
        {
            std::string w = words[k];
            while (!w.empty() && (w.back() == '.' || w.back() == ':'))
                w.pop_back();
            if (Address a; parseAddress(w, false, a) || (std::count(w.begin(), w.end(), '.') == 3 && parseAddress(w + ":7777", false, a)))
            {
                if (out.at.size() < kInviteAddresses && std::find(out.at.begin(), out.at.end(), a) == out.at.end())
                    out.at.push_back(a);
            }
            else if (is(w, "code") && k + 1 < words.size() && out.code.empty())
                out.code = cleanCode(words[k + 1]);
            else if (is(w, "version") && k + 1 < words.size() && out.version.empty())
                out.version = words[k + 1].substr(0, 16);
        }
        return !out.at.empty();
    }
}
