// [sa] Text mods (docs/MODS.md "Text"): .fxt files and PC .gxt files of a mod, merged by key into the game's text.
//
// The game looks every string up by key in CText::Get (0x18ED90: a CRC32 of the upper-case key, binary search in the
// language's GXT, mission table first). This layer sits in front of that call: when the mods hold a text for the key it is
// returned (a host-written copy in guest memory that stays valid), otherwise the call goes on to the game. The disc's GXT is
// never touched: a mod adds keys and changes keys, tables by name (MAIN, a mission table), later mods win.
//
//   .fxt  "KEY  text" lines (CLEO / Mod Loader style), "[TABLE]" headers, '#' comments. Entries before any header are MAIN.
//   .gxt  the PC game's GXT (version 4, 8-bit; the PS2 file has the same layout, key hash and character set), read as it is,
//         by language: american / english = the game's American table, french, german, italian, spanish. A 16-bit file
//         (older games) is converted. The PC's control tokens ~k~~PED_SPRINT~ become the console's button tokens.
//   Encodings: UTF-8 (BOM or valid), UTF-16 BOM, CP1252, CP1251 (long runs of high bytes); written to the console font's
//   character set (Latin accents of Spanish / French / German / Italian are in it; Cyrillic is not: transliterated to Latin).
//
// SA_TEXTMOD=0: off (text tables are listed as unsupported, as before). Control command `textmod`.
#pragma once

#include <string>

class PS2Runtime;

namespace sa::textmod
{
    // before the mods folder is first scanned: .fxt / .gxt become text mods
    void registerFormats();
    // after gtasa::mods::install: the CText::Get hook and the `textmod` command
    void install(PS2Runtime &runtime);
    // The mods' text for a key (MAIN, then any table), as UTF-8 for the host's own text (CLEO's 0ACA ... commands show keys
    // of .fxt files). false = no mod has that key.
    bool lookup(const std::string &key, std::string &utf8);
}
