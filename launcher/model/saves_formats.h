// The PS2 save container formats the Saves page writes and reads besides the game's own folder: the EMS / PSU file (one save
// folder in one file) and a formatted PS2 memory card image (PCSX2's raw .ps2). Plain C++17 over byte vectors, nothing from the
// launcher (zlib for .cbs), so tests/saves_native builds it on its own (tools/saves_native_check.py). docs/SAVES.md has the layouts.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace launcher::savesnative::formats
{
    struct Item // one file of the save folder
    {
        std::string name; // the card's name for it: at most 31 bytes, no '/'
        std::vector<uint8_t> data;
    };

    constexpr size_t kCardBytes = 8388608; // an 8 MB card: 8192 clusters of 2 pages of 512 bytes
    constexpr size_t kNameMax = 31;

    // `stamp` is "YYYYMMDDHHMMSS" (the time written into the entries). On failure `why` says what is wrong (a name too long ...).
    bool buildPsu(const std::string &folder, const std::vector<Item> &items, const std::string &stamp, std::vector<uint8_t> &out, std::string &why);
    // The first 512 bytes look like a PSU's folder entry (a folder with a name and a count): cheap, before parsePsu.
    bool looksLikePsu(const std::vector<uint8_t> &bytes);
    bool parsePsu(const std::vector<uint8_t> &bytes, std::string &folder, std::vector<Item> &items, std::string &why);

    // A PS2 Max Drive .max file ("Ps2PowerSave", the folder's files compressed with LZARI): read only, never written. The files
    // are checked for sizes and names; the header's CRC is not checked (its algorithm is not known here).
    bool looksLikeMax(const std::vector<uint8_t> &bytes);
    bool parseMax(const std::vector<uint8_t> &bytes, std::string &folder, std::vector<Item> &items, std::string &why);

    // A CodeBreaker .cbs file ("CFU\0": the folder's files, zlib-packed, then RC4 with CodeBreaker's fixed table): read only,
    // never written.
    bool looksLikeCbs(const std::vector<uint8_t> &bytes);
    bool parseCbs(const std::vector<uint8_t> &bytes, std::string &folder, std::vector<Item> &items, std::string &why);

    // A .psv file ("\0VSP": a PS2 save exported from a PlayStation 3's virtual memory card): read only, never written. The signature
    // is not checked; a PS1 save is refused.
    bool looksLikePsv(const std::vector<uint8_t> &bytes);
    bool parsePsv(const std::vector<uint8_t> &bytes, std::string &folder, std::vector<Item> &items, std::string &why);

    // A formatted card holding one folder (the root's other entries: "." and ".."). Raw form, without the spare bytes.
    bool buildCardImage(const std::string &folder, const std::vector<Item> &items, const std::string &stamp, std::vector<uint8_t> &out, std::string &why);
}
