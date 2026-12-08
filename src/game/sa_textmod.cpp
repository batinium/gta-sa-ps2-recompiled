// [sa] See sa_textmod.h.
#include "game/sa_textmod.h"
#include "util/str.h" // sa_util string helpers (trimChars, splitVerb)
#include "game/sa_hook.h" // [sa] sa_hook::tryReplace / replace
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_diag.h" // [sa] plugin health (docs/REPORTING.md)
#include "game/sa_mod_formats.h"
#include "game/sa_mods.h"
#include "runtime/ps2_control.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace sa::textmod
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace formats = gtasa::mods::formats;

        constexpr uint32_t kMissionFlag = 0x23u;    // CText +0x23: a mission table is loaded; +0x24: its name (8 bytes)
        constexpr uint32_t kMissionName = 0x24u;
        constexpr uint32_t kChunk = 64u * 1024u;
        constexpr uint32_t kMaxChunks = 64u; // 4 MB of host-made strings in guest memory at most
        constexpr uint64_t kMaxFile = 64ull << 20;
        const char *const kLangName[] = {"American", "French", "German", "Italian", "Spanish"};
        const char *const kLangFile[] = {"TEXT/AMERICAN.GXT", "TEXT/FRENCH.GXT", "TEXT/GERMAN.GXT", "TEXT/ITALIAN.GXT", "TEXT/SPANISH.GXT"};

        // ---- the console font's character set (verified against the Spanish GXT: á 0x98, é 0x9E, í 0xA2, ó 0xA6, ú 0xAA,
        // ñ 0xAE, ¿ 0xAF, ü 0xAC; ¡ is drawn by the font's '^') ----
        const char32_t kHi[0x30] = {
            0xC0, 0xC1, 0xC2, 0xC4, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xCB, 0xCC, 0xCD, 0xCE, 0xCF, 0xD2, 0xD3,  // 0x80 À Á Â Ä Æ Ç È É Ê Ë Ì Í Î Ï Ò Ó
            0xD4, 0xD6, 0xD9, 0xDA, 0xDB, 0xDC, 0xDF, 0xE0, 0xE1, 0xE2, 0xE4, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA,  // 0x90 Ô Ö Ù Ú Û Ü ß à á â ä æ ç è é ê
            0xEB, 0xEC, 0xED, 0xEE, 0xEF, 0xF2, 0xF3, 0xF4, 0xF6, 0xF9, 0xFA, 0xFB, 0xFC, 0xD1, 0xF1, 0xBF}; // 0xA0 ë ì í î ï ò ó ô ö ù ú û ü Ñ ñ ¿
        constexpr uint8_t kHiEnd = 0xAF;

        const char32_t kCp1252[32] = {0x20AC, '?',    0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, '?',    0x017D, '?',
                                      '?',    0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, '?',    0x017E, 0x0178};
        const char *const kCyr[64] = {"A", "B", "V", "G", "D", "E", "Zh", "Z", "I", "J", "K", "L", "M", "N", "O", "P",
                                      "R", "S", "T", "U", "F", "H", "C", "Ch", "Sh", "Sch", "", "Y", "", "E", "Yu", "Ya",
                                      "a", "b", "v", "g", "d", "e", "zh", "z", "i", "j", "k", "l", "m", "n", "o", "p",
                                      "r", "s", "t", "u", "f", "h", "c", "ch", "sh", "sch", "", "y", "", "e", "yu", "ya"};

        struct EncStats
        {
            int cyrillic = 0, folded = 0, lost = 0, highBytes = 0, tokensMapped = 0, tokensGeneric = 0;
            std::set<char32_t> lostCp;
        };

        const char *fold(char32_t c)
        {
            switch (c)
            {
            case 0xC3: case 0xC5: case 0x0104: return "A";
            case 0xE3: case 0xE5: case 0x0105: return "a";
            case 0xD5: case 0xD8: case 0x0150: return "O";
            case 0xF5: case 0xF8: case 0x0151: return "o";
            case 0xDD: case 0x0178: return "Y";
            case 0xFD: case 0xFF: return "y";
            case 0xD0: return "D";
            case 0xF0: return "d";
            case 0xDE: return "Th";
            case 0xFE: return "th";
            case 0x0152: return "OE";
            case 0x0153: return "oe";
            case 0x0160: case 0x015A: case 0x015E: return "S";
            case 0x0161: case 0x015B: case 0x015F: return "s";
            case 0x017D: case 0x0179: case 0x017B: return "Z";
            case 0x017E: case 0x017A: case 0x017C: return "z";
            case 0x010C: case 0x0106: return "C";
            case 0x010D: case 0x0107: return "c";
            case 0x0141: return "L";
            case 0x0142: return "l";
            case 0x0143: return "N";
            case 0x0144: return "n";
            case 0x0118: return "E";
            case 0x0119: return "e";
            case 0x011E: return "G";
            case 0x011F: return "g";
            case 0x0130: return "I";
            case 0x0131: return "i";
            case 0x2122: return "TM";
            case 0xA9: return "(c)";
            case 0xAE: return "(R)";
            case 0x20AC: return "EUR";
            case 0xA3: return "GBP";
            case 0xB0: return "o";
            }
            return nullptr;
        }

        // one code point -> the console font's bytes
        void putGame(std::string &out, char32_t c, EncStats &st)
        {
            if (c < 0x80)
            {
                if (c == '\t')
                    out += ' ';
                else if (c >= 0x20 && c != 0x7F)
                    out += static_cast<char>(c);
                return;
            }
            for (uint32_t i = 0; i < sizeof kHi / sizeof kHi[0]; ++i)
                if (kHi[i] == c)
                {
                    out += static_cast<char>(0x80 + i);
                    return;
                }
            switch (c)
            {
            case 0xA1: out += '^'; return;
            case 0xA0: out += ' '; return;
            case 0x2018: case 0x2019: case 0x201A: out += '\''; return;
            case 0x201C: case 0x201D: case 0x201E: out += '"'; return;
            case 0x2013: case 0x2014: case 0x2022: out += '-'; return;
            case 0x2026: out += "..."; return;
            }
            if ((c >= 0x410 && c <= 0x44F) || c == 0x401 || c == 0x451)
            {
                out += c == 0x401 ? "Yo" : c == 0x451 ? "yo" : kCyr[c - 0x410];
                ++st.cyrillic;
                return;
            }
            if (const char *f = fold(c))
            {
                out += f;
                ++st.folded;
                return;
            }
            out += '?';
            ++st.lost;
            if (st.lostCp.size() < 12)
                st.lostCp.insert(c);
        }

        // the console font's bytes -> UTF-8 (the host's toasts and the control channel)
        std::string gameToUtf8(const std::string &s)
        {
            std::string o;
            for (unsigned char b : s)
            {
                char32_t c = b;
                if (b >= 0x80 && b <= kHiEnd)
                    c = kHi[b - 0x80];
                else if (b > kHiEnd)
                    c = '?';
                if (c < 0x80)
                    o += static_cast<char>(c);
                else
                {
                    o += static_cast<char>(0xC0 | (c >> 6));
                    o += static_cast<char>(0x80 | (c & 0x3F));
                }
            }
            return o;
        }

        // ---- decoders (to code points) ----
        bool validUtf8(const std::string &s, bool &multi)
        {
            multi = false;
            for (size_t i = 0; i < s.size();)
            {
                const unsigned char c = static_cast<unsigned char>(s[i]);
                const size_t n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 99;
                if (n == 99)
                    return false;
                for (size_t k = 1; k <= n; ++k)
                    if (i + k >= s.size() || (static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80)
                        return false;
                if (n)
                    multi = true;
                i += n + 1;
            }
            return true;
        }
        std::u32string decodeUtf8(const std::string &s)
        {
            std::u32string o;
            for (size_t i = 0; i < s.size();)
            {
                const unsigned char c = static_cast<unsigned char>(s[i]);
                if (c < 0x80)
                    o += c, ++i;
                else
                {
                    const size_t n = (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : 3;
                    char32_t v = c & (0x3F >> n);
                    for (size_t k = 1; k <= n && i + k < s.size(); ++k)
                        v = (v << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
                    o += v;
                    i += n + 1;
                }
            }
            return o;
        }
        char32_t cp1252(unsigned char c) { return c >= 0x80 && c < 0xA0 ? kCp1252[c - 0x80] : c; }
        std::u32string decode8(const std::string &s, bool cyr)
        {
            std::u32string o;
            for (unsigned char c : s)
            {
                if (cyr && c >= 0xC0)
                    o += static_cast<char32_t>(0x410 + (c - 0xC0));
                else if (cyr && c == 0xA8)
                    o += 0x401;
                else if (cyr && c == 0xB8)
                    o += 0x451;
                else
                    o += cp1252(c);
            }
            return o;
        }
        // Cyrillic text has long runs of high bytes; accented Latin has single ones
        bool looksCp1251(const std::string &s)
        {
            size_t run = 0, best = 0;
            for (unsigned char c : s)
            {
                run = c >= 0xC0 ? run + 1 : 0;
                best = std::max(best, run);
            }
            return best >= 4;
        }

        // PC control tokens ~k~~PED_SPRINT~ -> the console's ~x~ (the pairs the PC and PS2 texts of the same line give)
        const char *padToken(const std::string &n)
        {
            static const std::map<std::string, const char *> m = {
                {"CONVERSATION_NO", "~<~"}, {"CONVERSATION_YES", "~>~"}, {"GO_LEFT", "~<~"}, {"GO_RIGHT", "~>~"}, {"GO_FORWARD", "~u~"},
                {"GO_BACK", "~d~"}, {"GROUP_CONTROL_BWD", "~d~"}, {"GROUP_CONTROL_FWD", "~u~"}, {"PED_ANSWER_PHONE", "~K~"},
                {"PED_CYCLE_WEAPON_LEFT", "~M~"}, {"PED_CYCLE_WEAPON_RIGHT", "~V~"}, {"PED_DUCK", "~A~"}, {"PED_FIREWEAPON", "~o~"},
                {"PED_JUMPING", "~q~"}, {"PED_LOCK_TARGET", "~J~"}, {"PED_LOOKBEHIND", "~C~"}, {"PED_SNIPER_ZOOM_IN", "~M~"},
                {"PED_SNIPER_ZOOM_OUT", "~V~"}, {"PED_SPRINT", "~x~"}, {"TOGGLE_SUBMISSIONS", "~C~"}, {"VEHICLE_ACCELERATE", "~x~"},
                {"VEHICLE_BRAKE", "~q~"}, {"VEHICLE_ENTER_EXIT", "~t~"}, {"VEHICLE_FIREWEAPON_ALT", "~K~"}, {"VEHICLE_HANDBRAKE", "~J~"},
                {"VEHICLE_HORN", "~A~"}, {"VEHICLE_LOOKLEFT", "~M~"}, {"VEHICLE_LOOKRIGHT", "~V~"}, {"VEHICLE_STEERLEFT", "~<~"},
                {"VEHICLE_STEERRIGHT", "~>~"}, {"VEHICLE_STEERUP", "~u~"}, {"VEHICLE_STEERDOWN", "~d~"}, {"VEHICLE_TURRETUP", "~u~"},
                {"VEHICLE_TURRETDOWN", "~d~"}, {"VEHICLE_TURRETLEFT", "~<~"}, {"VEHICLE_TURRETRIGHT", "~>~"}};
            auto it = m.find(n);
            return it == m.end() ? nullptr : it->second;
        }
        std::string convertTokens(const std::string &s, EncStats &st)
        {
            if (s.find("~k~~") == std::string::npos)
                return s;
            std::string o;
            for (size_t i = 0; i < s.size();)
            {
                if (s.compare(i, 4, "~k~~") == 0)
                {
                    const size_t e = s.find('~', i + 4);
                    bool ok = e != std::string::npos && e > i + 4 && e - (i + 4) <= 40;
                    for (size_t k = i + 4; ok && k < e; ++k)
                        ok = std::isupper(static_cast<unsigned char>(s[k])) || std::isdigit(static_cast<unsigned char>(s[k])) || s[k] == '_';
                    if (ok)
                    {
                        const std::string name = s.substr(i + 4, e - i - 4);
                        if (const char *t = padToken(name))
                        {
                            o += t;
                            ++st.tokensMapped;
                        }
                        else
                        {
                            std::string w = name;
                            for (char &c : w)
                                c = c == '_' ? ' ' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                            o += "(" + w + ")";
                            ++st.tokensGeneric;
                        }
                        i = e + 1;
                        continue;
                    }
                }
                o += s[i++];
            }
            return o;
        }

        // ---- the key hash (CText::KeyGetHash: CRC32 of the upper-case key, no final inversion) ----
        uint32_t g_crc[256];
        const bool g_crcInit = [] {
            for (uint32_t i = 0; i < 256; ++i)
            {
                uint32_t c = i;
                for (int k = 0; k < 8; ++k)
                    c = c & 1u ? (c >> 1) ^ 0xEDB88320u : c >> 1;
                g_crc[i] = c;
            }
            return true;
        }();
        uint32_t hashKey(const std::string &k)
        {
            uint32_t c = 0xFFFFFFFFu;
            for (unsigned char ch : k)
                c = (c >> 8) ^ g_crc[(c & 0xFFu) ^ static_cast<uint32_t>(std::toupper(ch))];
            return c;
        }
        using sa_util::lower, sa_util::upper; // util/str.h

        // ---- parsed files ----
        struct Item
        {
            std::string table; // upper case
            uint32_t hash = 0;
            std::string key; // "" for GXT (only the hash is stored)
            std::string text; // console font bytes
        };
        struct Parsed
        {
            bool gxt = false;
            std::string error, encoding;
            int lang = -1; // GXT: 0..4, -1 = a language the PS2 game has no table for
            std::string langName;
            std::vector<Item> items;
            std::map<std::string, size_t> perTable;
            EncStats st;
            int longKeys = 0, tables = 0;
        };

        int langOf(const std::string &leaf, std::string &name)
        {
            const std::string b = lower(leaf.substr(0, leaf.rfind('.')));
            name = b;
            if (b == "american" || b == "english" || b == "en" || b == "usa")
                return 0;
            if (b == "french")
                return 1;
            if (b == "german")
                return 2;
            if (b == "italian")
                return 3;
            if (b == "spanish")
                return 4;
            return -1;
        }

        bool readAll(const fs::path &p, std::string &out)
        {
            std::error_code ec;
            const uint64_t sz = fs::file_size(p, ec);
            if (ec || sz > kMaxFile)
                return false;
            out.resize(static_cast<size_t>(sz));
            std::ifstream in(p, std::ios::binary);
            return in && in.read(out.data(), static_cast<std::streamsize>(sz));
        }

        void parseFxt(const std::string &raw, const std::string &pathHint, Parsed &p)
        {
            std::u32string text;
            std::string enc;
            if (raw.size() >= 2 && static_cast<unsigned char>(raw[0]) == 0xFF && static_cast<unsigned char>(raw[1]) == 0xFE)
            {
                enc = "UTF-16 LE";
                for (size_t i = 2; i + 1 < raw.size(); i += 2)
                    text += static_cast<char32_t>(static_cast<unsigned char>(raw[i]) | (static_cast<unsigned char>(raw[i + 1]) << 8));
            }
            else if (raw.size() >= 2 && static_cast<unsigned char>(raw[0]) == 0xFE && static_cast<unsigned char>(raw[1]) == 0xFF)
            {
                enc = "UTF-16 BE";
                for (size_t i = 2; i + 1 < raw.size(); i += 2)
                    text += static_cast<char32_t>((static_cast<unsigned char>(raw[i]) << 8) | static_cast<unsigned char>(raw[i + 1]));
            }
            else
            {
                std::string s = raw;
                bool bom = s.size() >= 3 && s.compare(0, 3, "\xEF\xBB\xBF") == 0;
                if (bom)
                    s.erase(0, 3);
                bool multi = false;
                if (bom || (validUtf8(s, multi) && multi))
                {
                    enc = "UTF-8";
                    text = decodeUtf8(s);
                }
                else if (looksCp1251(s) || lower(pathHint).find("russian") != std::string::npos)
                {
                    enc = "CP1251 (Cyrillic)";
                    text = decode8(s, true);
                }
                else
                {
                    bool high = false;
                    for (unsigned char c : s)
                        high = high || c >= 0x80;
                    enc = high ? "CP1252" : "ASCII";
                    text = decode8(s, false);
                }
            }
            p.encoding = enc;
            std::string table = "MAIN";
            std::set<std::string> seenTables;
            size_t pos = 0;
            while (pos <= text.size())
            {
                size_t e = text.find(U'\n', pos);
                if (e == std::u32string::npos)
                    e = text.size();
                std::u32string line = text.substr(pos, e - pos);
                pos = e + 1;
                while (!line.empty() && (line.back() == U'\r' || line.back() == U' ' || line.back() == U'\t'))
                    line.pop_back();
                size_t b = 0;
                while (b < line.size() && (line[b] == U' ' || line[b] == U'\t' || line[b] == 0xFEFF))
                    ++b;
                line.erase(0, b);
                if (line.empty() || line[0] == U'#' || line[0] == U';' || (line.size() > 1 && line[0] == U'/' && line[1] == U'/'))
                    continue;
                if (line[0] == U'[')
                {
                    const size_t c = line.find(U']');
                    if (c != std::u32string::npos && c > 1 && c <= 9)
                    {
                        table.clear();
                        for (size_t i = 1; i < c; ++i)
                            table += static_cast<char>(std::toupper(static_cast<int>(line[i] & 0x7F)));
                        continue;
                    }
                }
                size_t k = 0;
                while (k < line.size() && line[k] != U' ' && line[k] != U'\t')
                    ++k;
                std::string key;
                for (size_t i = 0; i < k; ++i)
                    key += static_cast<char>(line[i] & 0x7F);
                size_t v = k;
                while (v < line.size() && (line[v] == U' ' || line[v] == U'\t'))
                    ++v;
                std::string val;
                for (size_t i = v; i < line.size(); ++i)
                    putGame(val, line[i], p.st);
                Item it;
                it.table = table;
                it.key = key;
                it.hash = hashKey(key);
                it.text = convertTokens(val, p.st);
                if (key.size() > 7)
                    ++p.longKeys;
                ++p.perTable[table];
                p.items.push_back(std::move(it));
            }
            p.tables = static_cast<int>(p.perTable.size());
        }

        // ---- GXT (PC and PS2 share the layout: version 4, TABL / TKEY / TDAT) ----
        struct RawTable
        {
            std::string name;
            std::vector<std::pair<uint32_t, std::string>> e; // hash, bytes as stored (8-bit) or UTF-8-ish code units (16-bit: u16 pairs)
        };
        struct RawGxt
        {
            int bits = 8, version = 0;
            std::vector<RawTable> tables;
        };
        uint32_t rd32(const std::string &d, size_t o) { uint32_t v = 0; std::memcpy(&v, d.data() + o, 4); return v; }
        uint16_t rd16(const std::string &d, size_t o) { uint16_t v = 0; std::memcpy(&v, d.data() + o, 2); return v; }

        bool readGxt(const std::string &d, RawGxt &g, std::string &err)
        {
            if (d.size() < 16)
                return err = "too short for a GXT", false;
            g.version = rd16(d, 0);
            g.bits = rd16(d, 2);
            if (d.compare(4, 4, "TABL") != 0)
                return err = "GXT version " + std::to_string(g.version) + " without a TABL chunk (an older game's GXT or not a GXT)", false;
            if (g.version != 4 || (g.bits != 8 && g.bits != 16))
                return err = "GXT version " + std::to_string(g.version) + " / " + std::to_string(g.bits) + " bit is not the San Andreas layout (version 4, 8 or 16 bit)", false;
            const uint32_t tsz = rd32(d, 8);
            if (tsz % 12 || tsz / 12 > 2048 || 12ull + tsz > d.size())
                return err = "damaged TABL chunk", false;
            for (uint32_t i = 0; i < tsz / 12; ++i)
            {
                char nm[9] = {};
                std::memcpy(nm, d.data() + 12 + i * 12, 8);
                size_t p = rd32(d, 12 + i * 12 + 8);
                RawTable t;
                t.name = upper(nm);
                if (p + 8 > d.size())
                    return err = "table " + t.name + " lies outside the file", false;
                if (d.compare(p, 4, "TKEY") != 0)
                    p += 8; // a mission table starts with its name
                if (p + 8 > d.size() || d.compare(p, 4, "TKEY") != 0)
                    return err = "table " + t.name + ": no TKEY chunk", false;
                const uint32_t ks = rd32(d, p + 4);
                const size_t keys = p + 8, tdat = keys + ks;
                if (ks % 8 || tdat + 8 > d.size() || d.compare(tdat, 4, "TDAT") != 0)
                    return err = "table " + t.name + ": damaged TKEY / TDAT chunks", false;
                const uint32_t ds = rd32(d, tdat + 4);
                const size_t data = tdat + 8;
                if (data + ds > d.size())
                    return err = "table " + t.name + ": TDAT outside the file", false;
                const size_t unit = g.bits / 8;
                for (uint32_t k = 0; k < ks / 8; ++k)
                {
                    const uint32_t off = rd32(d, keys + k * 8), hash = rd32(d, keys + k * 8 + 4);
                    if (off >= ds)
                        continue;
                    size_t e = data + off;
                    while (e + unit <= data + ds && (unit == 1 ? d[e] != 0 : (d[e] || d[e + 1])))
                        e += unit;
                    t.e.emplace_back(hash, d.substr(data + off, e - (data + off)));
                }
                g.tables.push_back(std::move(t));
            }
            return true;
        }

        void parseGxt(const std::string &raw, Parsed &p)
        {
            RawGxt g;
            if (!readGxt(raw, g, p.error))
                return;
            p.gxt = true;
            p.encoding = g.bits == 8 ? "8-bit (the console font's set)" : "16-bit, converted";
            for (const RawTable &t : g.tables)
            {
                p.perTable[t.name] = t.e.size();
                for (const auto &[hash, bytes] : t.e)
                {
                    Item it;
                    it.table = t.name;
                    it.hash = hash;
                    if (g.bits == 8)
                    {
                        std::string s;
                        for (unsigned char c : bytes)
                        {
                            if (c > kHiEnd)
                            {
                                s += '?';
                                ++p.st.highBytes;
                            }
                            else
                                s += static_cast<char>(c);
                        }
                        it.text = convertTokens(s, p.st);
                    }
                    else
                    {
                        std::string s;
                        for (size_t i = 0; i + 1 < bytes.size(); i += 2)
                            putGame(s, static_cast<char32_t>(static_cast<unsigned char>(bytes[i]) | (static_cast<unsigned char>(bytes[i + 1]) << 8)), p.st);
                        it.text = convertTokens(s, p.st);
                    }
                    p.items.push_back(std::move(it));
                }
            }
            p.tables = static_cast<int>(g.tables.size());
        }

        Parsed parseFile(const fs::path &path, const std::string &rel)
        {
            Parsed p;
            std::string raw;
            if (!readAll(path, raw) || raw.empty())
            {
                p.error = "empty, unreadable or over 64 MB";
                return p;
            }
            const std::string leaf = path.filename().string();
            const std::string ext = lower(leaf.substr(leaf.rfind('.') == std::string::npos ? leaf.size() : leaf.rfind('.')));
            if (ext == ".gxt")
            {
                p.lang = langOf(leaf, p.langName);
                parseGxt(raw, p);
            }
            else
                parseFxt(raw, rel, p);
            return p;
        }

        std::string describe(const Parsed &p)
        {
            std::string s = p.gxt ? "text table (GXT, " + p.encoding + ")" : "text table (FXT, " + p.encoding + ")";
            size_t n = p.items.size();
            s += ": " + std::to_string(n) + " entries";
            if (p.gxt)
                s += " in " + std::to_string(p.tables) + " tables, language " + (p.lang >= 0 ? std::string(kLangName[p.lang]) : p.langName);
            else if (p.tables > 1 || (p.tables == 1 && !p.perTable.count("MAIN")))
                s += " in " + std::to_string(p.tables) + " tables";
            s += "; merged by key into the game's text, the disc's file is not changed (textmod list)";
            if (p.st.tokensMapped || p.st.tokensGeneric)
                s += "; " + std::to_string(p.st.tokensMapped) + " PC control tokens became console buttons" +
                     (p.st.tokensGeneric ? ", " + std::to_string(p.st.tokensGeneric) + " other ones are written as (name)" : "");
            if (p.st.cyrillic)
                s += "; " + std::to_string(p.st.cyrillic) + " Cyrillic letters written in Latin (the console font has no Cyrillic)";
            if (p.st.folded)
                s += "; " + std::to_string(p.st.folded) + " letters outside the console font written as plain Latin";
            if (p.st.lost || p.st.highBytes)
                s += "; " + std::to_string(p.st.lost + p.st.highBytes) + " characters the console font has no glyph for show as '?'";
            if (p.longKeys)
                s += "; " + std::to_string(p.longKeys) + " keys over 7 characters (reachable only from CLEO text commands)";
            return s;
        }

        // ---- state ----
        struct Slot
        {
            std::string text, key, mod;
            uint32_t guest = 0;
        };
        using TableMap = std::unordered_map<uint32_t, Slot>;
        struct File
        {
            std::string mod, rel;
            Parsed p;
        };
        struct DiscText
        {
            bool loaded = false, found = false;
            std::unordered_map<std::string, std::unordered_map<uint32_t, std::string>> t;
        };

        std::mutex g_mu;
        std::vector<File> g_files;
        std::unordered_map<std::string, TableMap> g_eff; // upper-case table name -> overrides in force
        int g_effLang = -9, g_lang = 0;
        uint64_t g_builtGen = ~0ull;
        std::atomic<uint64_t> g_gen{~0ull};
        DiscText g_disc[5];
        size_t g_same = 0, g_changed = 0, g_added = 0;
        std::atomic<bool> g_on{true}, g_any{false};
        std::atomic<uint64_t> g_served{0}, g_missed{0}, g_arenaFull{0};
        PS2Runtime::RecompiledFunction g_orig = nullptr;
        struct Chunk
        {
            uint32_t base, used;
        };
        std::vector<Chunk> g_arena;

        void loadDisc(int lang)
        {
            DiscText &d = g_disc[lang];
            if (d.loaded)
                return;
            d.loaded = true;
            auto *disc = gtasa::mods::current();
            std::vector<uint8_t> bytes;
            if (!disc || !disc->discLooseFile(kLangFile[lang], bytes))
                return;
            RawGxt g;
            std::string err;
            if (!readGxt(std::string(bytes.begin(), bytes.end()), g, err) || g.bits != 8)
                return;
            d.found = true;
            for (const RawTable &t : g.tables)
            {
                auto &m = d.t[t.name];
                for (const auto &[h, s] : t.e)
                    m[h] = s;
            }
        }

        // g_mu held: the overrides for this language, later files over earlier ones, what the disc already says dropped
        void compose(int lang)
        {
            std::unordered_map<std::string, TableMap> old;
            old.swap(g_eff);
            g_effLang = lang;
            for (const File &f : g_files)
            {
                if (!f.p.error.empty() || (f.p.gxt && f.p.lang != lang))
                    continue;
                for (const Item &it : f.p.items)
                {
                    Slot &s = g_eff[it.table][it.hash];
                    s.text = it.text;
                    s.key = it.key;
                    s.mod = f.mod;
                    s.guest = 0;
                }
            }
            loadDisc(lang);
            g_same = g_changed = g_added = 0;
            const DiscText &d = g_disc[lang];
            for (auto &[tn, tm] : g_eff)
            {
                const auto dt = d.t.find(tn);
                for (auto it = tm.begin(); it != tm.end();)
                {
                    bool erase = false;
                    if (d.found && dt != d.t.end())
                    {
                        const auto dv = dt->second.find(it->first);
                        if (dv != dt->second.end())
                        {
                            if (dv->second == it->second.text)
                                erase = true, ++g_same;
                            else
                                ++g_changed;
                        }
                        else
                            ++g_added;
                    }
                    else
                        ++g_added;
                    if (!erase)
                    {
                        const auto o = old.find(tn);
                        if (o != old.end())
                            if (const auto os = o->second.find(it->first); os != o->second.end() && os->second.text == it->second.text)
                                it->second.guest = os->second.guest;
                    }
                    it = erase ? tm.erase(it) : std::next(it);
                }
            }
            g_any = !g_eff.empty();
        }

        // g_mu held
        void rebuild()
        {
            g_files.clear();
            auto *disc = gtasa::mods::current();
            if (!disc)
                return;
            g_builtGen = disc->generation();
            g_gen = g_builtGen;
            for (const auto &m : disc->reports())
            {
                if (!m.enabled)
                    continue;
                for (const auto &f : m.entries)
                {
                    if (f.status != gtasa::mods::ModDisc::FileStatus::Loaded || (f.ext != ".fxt" && f.ext != ".gxt"))
                        continue;
                    File file;
                    file.mod = m.name;
                    file.rel = f.rel;
                    file.p = parseFile(m.dir / fs::path(f.rel), f.rel);
                    g_files.push_back(std::move(file));
                }
            }
            g_effLang = -9;
            compose(g_lang);
            size_t n = 0;
            for (const auto &[t, m] : g_eff)
                n += m.size();
            std::fprintf(stderr, "[sa-textmod] %zu text files, %zu entries in force (language %s)\n", g_files.size(), n,
                         g_lang >= 0 && g_lang < 5 ? kLangName[g_lang] : "?");
        }

        // g_mu held; the guest copy of a slot's text (kept for the run)
        uint32_t guestText(PS2Runtime *rt, uint8_t *rdram, Slot &s)
        {
            if (s.guest)
                return s.guest;
            const uint32_t need = static_cast<uint32_t>(s.text.size()) + 1u;
            if (need > 4096u)
                return 0;
            if (g_arena.empty() || g_arena.back().used + need > kChunk)
            {
                if (g_arena.size() >= kMaxChunks)
                {
                    if (!g_arenaFull.fetch_add(1))
                        std::fprintf(stderr, "[sa-textmod] guest text memory is full (4 MB): the disc's text is used for the rest\n");
                    return 0;
                }
                const uint32_t base = rt->guestMalloc(kChunk, 16u);
                if (!base)
                    return 0;
                g_arena.push_back({base, 0});
            }
            Chunk &c = g_arena.back();
            const uint32_t addr = c.base + c.used;
            std::memcpy(rdram + (addr & 0x1FFFFFFFu), s.text.c_str(), need);
            c.used += (need + 3u) & ~3u;
            s.guest = addr;
            return addr;
        }

        PS2_GUEST_CC void getHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            auto *disc = gtasa::mods::current();
            if (g_on.load(std::memory_order_relaxed) && disc)
            {
                if (disc->generation() != g_gen.load(std::memory_order_relaxed)) // a scan since: `mods reload`, a switch, an install
                {
                    std::lock_guard<std::mutex> lock(g_mu);
                    if (disc->generation() != g_builtGen)
                        rebuild();
                }
                if (g_any.load(std::memory_order_relaxed))
                {
                    const uint32_t self = GPR_U32(ctx, 4) & 0x1FFFFFFFu, kp = GPR_U32(ctx, 5) & 0x1FFFFFFFu;
                    if (kp && kp < PS2_RAM_SIZE - 64u && self && self < PS2_RAM_SIZE - 64u)
                    {
                        char key[40] = {};
                        for (int i = 0; i < 39 && rdram[kp + i]; ++i)
                            key[i] = static_cast<char>(rdram[kp + i]);
                        if (key[0] && key[0] != ' ')
                        {
                            const uint32_t h = hashKey(key);
                            uint32_t lang = rdram[::gtasa::addr::kPrefsLanguage & 0x1FFFFFFFu]; // [sa] one byte (the game reads it with lb), not a word
                            if (lang > 4)
                                lang = 0;
                            std::lock_guard<std::mutex> lock(g_mu);
                            g_lang = static_cast<int>(lang);
                            if (g_effLang != g_lang)
                                compose(g_lang);
                            Slot *hit = nullptr;
                            if (rdram[self + kMissionFlag])
                            {
                                char nm[9] = {};
                                std::memcpy(nm, rdram + self + kMissionName, 8);
                                if (const auto t = g_eff.find(upper(nm)); t != g_eff.end())
                                    if (const auto s = t->second.find(h); s != t->second.end())
                                        hit = &s->second;
                            }
                            if (!hit)
                                if (const auto t = g_eff.find("MAIN"); t != g_eff.end())
                                    if (const auto s = t->second.find(h); s != t->second.end())
                                        hit = &s->second;
                            if (hit)
                                if (const uint32_t addr = guestText(runtime, rdram, *hit))
                                {
                                    g_served.fetch_add(1, std::memory_order_relaxed);
                                    setReturnU32(ctx, addr);
                                    ctx->pc = GPR_U32(ctx, 31);
                                    return;
                                }
                            g_missed.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }
            }
            g_orig(rdram, ctx, runtime);
        }

        // ---- control channel ----
        std::string status()
        {
            std::lock_guard<std::mutex> lock(g_mu);
            size_t n = 0;
            for (const auto &[t, m] : g_eff)
                n += m.size();
            uint32_t arena = 0;
            for (const Chunk &c : g_arena)
                arena += c.used;
            char b[420];
            std::snprintf(b, sizeof b,
                          "ok on=%d files=%zu language=%s(%d) tables=%zu entries=%zu changed=%zu added=%zu same_as_disc=%zu served=%llu disc_gxt=%s "
                          "guest_text_bytes=%u gen=%llu",
                          g_on.load() ? 1 : 0, g_files.size(), g_lang >= 0 && g_lang < 5 ? kLangName[g_lang] : "?", g_lang, g_eff.size(), n, g_changed,
                          g_added, g_same, static_cast<unsigned long long>(g_served.load()),
                          g_lang >= 0 && g_lang < 5 && g_disc[g_lang].found ? kLangFile[g_lang] : "none", arena,
                          static_cast<unsigned long long>(g_builtGen));
            return b;
        }

        void command(const std::string &args, ps2control::Reply reply)
        {
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            if (verb == "on" || verb == "off")
            {
                g_on = verb == "on";
                return reply(g_on ? "ok on" : "ok off");
            }
            if (verb == "reload")
            {
                {
                    std::lock_guard<std::mutex> lock(g_mu);
                    rebuild();
                    for (DiscText &d : g_disc)
                        d = DiscText{};
                    g_effLang = -9;
                    compose(g_lang);
                }
                return reply(status());
            }
            if (verb == "list")
            {
                std::lock_guard<std::mutex> lock(g_mu);
                if (g_files.empty())
                    return reply("ok no text files in the enabled mods");
                std::string o = "ok";
                for (const File &f : g_files)
                {
                    o += ";; " + f.mod + " / " + f.rel + ": ";
                    if (!f.p.error.empty())
                        o += "NOT USED: " + f.p.error;
                    else if (f.p.gxt && f.p.lang < 0)
                        o += "NOT USED: language '" + f.p.langName + "' has no table in the PS2 game";
                    else
                    {
                        o += describe(f.p);
                        if (f.p.gxt && f.p.lang != g_lang)
                            o += " [not the game's language now]";
                        if (f.p.perTable.size() <= 12)
                            for (const auto &[t, c] : f.p.perTable)
                                o += " " + t + "=" + std::to_string(c);
                    }
                }
                return reply(o);
            }
            if (verb == "get")
            {
                std::string key = rest, table = "MAIN";
                if (const size_t s2 = rest.find(' '); s2 != std::string::npos)
                {
                    key = rest.substr(0, s2);
                    table = upper(rest.substr(s2 + 1));
                }
                if (key.empty())
                    return reply("error textmod get KEY [TABLE]");
                std::lock_guard<std::mutex> lock(g_mu);
                if (g_effLang != g_lang)
                    compose(g_lang);
                const uint32_t h = hashKey(key);
                char hx[16];
                std::snprintf(hx, sizeof hx, "0x%08x", h);
                std::string o = "ok " + table + "/" + key + " hash=" + hx;
                if (const auto t = g_eff.find(table); t != g_eff.end())
                    if (const auto s = t->second.find(h); s != t->second.end())
                        o += " mod[" + s->second.mod + "]=\"" + gameToUtf8(s->second.text) + "\"";
                    else
                        o += " no mod text";
                else
                    o += " no mod text";
                const DiscText &d = g_disc[g_lang < 0 || g_lang > 4 ? 0 : g_lang];
                if (d.found)
                    if (const auto t = d.t.find(table); t != d.t.end())
                        if (const auto s = t->second.find(h); s != t->second.end())
                            o += " disc=\"" + gameToUtf8(s->second) + "\"";
                return reply(o);
            }
            reply(status());
        }
    }

    bool lookup(const std::string &key, std::string &utf8)
    {
        if (!g_on.load() || !g_any.load() || key.empty() || key.size() > 24)
            return false;
        std::lock_guard<std::mutex> lock(g_mu);
        const uint32_t h = hashKey(key);
        if (g_effLang != g_lang)
            compose(g_lang);
        auto find = [&](const std::string &t) -> const Slot * {
            const auto it = g_eff.find(t);
            if (it == g_eff.end())
                return nullptr;
            const auto s = it->second.find(h);
            return s == it->second.end() ? nullptr : &s->second;
        };
        const Slot *s = find("MAIN");
        for (auto it = g_eff.begin(); !s && it != g_eff.end(); ++it)
            s = find(it->first);
        if (!s)
            return false;
        utf8 = gameToUtf8(s->text);
        return true;
    }

    void registerFormats()
    {
        if (sa_env::off("SA_TEXTMOD"))
            return;
        for (const char *ext : {".fxt", ".gxt"})
        {
            const formats::Handler *old = formats::find(ext);
            if (!old)
                continue;
            formats::Handler h = *old;
            h.what = "text table";
            h.unsupported.clear();
            h.hostFirst = true; // asked before any disc path match: a text/american.gxt is merged by key, never laid over the disc's file
            h.converts = "text: .fxt lines and PC .gxt tables merged by key into the game's text; UTF-8 / CP1252 / CP1251 to the console font";
            h.acceptLoose = [](const formats::HostFile &f, std::string &note) {
                const Parsed p = parseFile(f.path, f.rel);
                if (!p.error.empty())
                {
                    note = "text table not used: " + p.error;
                    return false;
                }
                if (p.gxt && p.lang < 0)
                {
                    note = "text table not used: language '" + p.langName +
                           "' has no table in the PS2 game (it has American, French, German, Italian and Spanish); its font cannot show that script";
                    return false;
                }
                if (p.items.empty())
                {
                    note = "text table not used: no entries found";
                    return false;
                }
                note = describe(p);
                return true;
            };
            formats::registerHandler(h);
        }
    }

    void install(PS2Runtime &runtime)
    {
        const bool off = sa_env::off("SA_TEXTMOD");
        gtasa::diag::health::add("textmod", "text mods: .fxt / PC .gxt merged by key into the game's text (SA_TEXTMOD=0: off)",
                                 !off && gtasa::mods::current(), [] { g_on = false; });
        if (off || !gtasa::mods::current())
            return;
        if (!sa_hook::tryReplace(runtime, ::gtasa::addr::kFnTextGet, &getHook, g_orig))
            std::fprintf(stderr, "[sa-textmod] cannot hook CText::Get 0x%x: text mods are listed but not applied\n", ::gtasa::addr::kFnTextGet);
        // textmod [status|list|get KEY [TABLE]|reload|on|off]
        ps2control::addCommand("textmod", [](const std::string &args, ps2control::Reply reply) { command(args, std::move(reply)); });
        std::lock_guard<std::mutex> lock(g_mu);
        rebuild();
    }
}
