// See sa_modkeys_scan.h.
#include "game/sa_modkeys_scan.h"

#include "game/sa_vk.h"
#include "util/kv.h"  // sa_util::splitLine
#include "util/str.h" // sa_util::lower / trim / startsWith

#include <algorithm>
#include <cctype>
#include <cstring>

namespace gtasa::modkeys
{
    namespace
    {
        bool hasKey(const std::vector<Hit> &v, How how, int key, const std::string &text)
        {
            return std::any_of(v.begin(), v.end(), [&](const Hit &h) { return h.how == how && h.key == key && h.text == text; });
        }
        void addHit(std::vector<Hit> &v, Hit h)
        {
            if (!hasKey(v, h.how, h.key, h.text))
                v.push_back(std::move(h));
        }
        uint32_t readLe(const std::string &b, size_t at, int n) // n bytes little-endian; the caller checked the size
        {
            uint32_t v = 0;
            for (int i = n - 1; i >= 0; --i)
                v = (v << 8) | static_cast<uint8_t>(b[at + static_cast<size_t>(i)]);
            return v;
        }
        // a typed cheat's text: letters and digits only, 2-24 of them (anything else is not a code a player types)
        bool cheatText(const std::string &t)
        {
            return t.size() >= 2 && t.size() <= 24 && std::all_of(t.begin(), t.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; });
        }
        // the 0ADC operand at p (its type byte): the text, "" when it is not a literal text
        std::string cheatAt(const std::string &b, size_t p)
        {
            if (p >= b.size())
                return {};
            const uint8_t t = static_cast<uint8_t>(b[p]);
            size_t from = 0, n = 0;
            if (t == 0x0E && p + 1 < b.size()) // length byte + characters
                from = p + 2, n = static_cast<uint8_t>(b[p + 1]);
            else if (t == 0x09) // 8 characters
                from = p + 1, n = 8;
            else if (t == 0x0F) // 16 characters
                from = p + 1, n = 16;
            else if (t >= 0x20 && t < 0x7F) // an old-style 8-character text without a type byte
                from = p, n = 8;
            else
                return {};
            if (from + n > b.size())
                return {};
            std::string s = b.substr(from, n);
            s.resize(std::strlen(s.c_str()));
            if (!cheatText(s))
                return {};
            std::transform(s.begin(), s.end(), s.begin(), [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });
            return s; // the game's cheat codes are upper case
        }
        // true when "--" (a Lua comment) starts on this line before `at`
        bool inLuaComment(const std::string &t, size_t at)
        {
            const size_t ls = t.rfind('\n', at);
            const size_t from = ls == std::string::npos ? 0 : ls + 1;
            const size_t c = t.find("--", from);
            return c != std::string::npos && c < at;
        }
        // the quoted literal after `call(` at p, "" when the argument is not a literal
        std::string luaLiteralArg(const std::string &t, size_t p)
        {
            while (p < t.size() && (t[p] == ' ' || t[p] == '\t'))
                ++p;
            if (p >= t.size() || t[p] != '(')
                return {};
            ++p;
            while (p < t.size() && (t[p] == ' ' || t[p] == '\t'))
                ++p;
            if (p >= t.size() || (t[p] != '"' && t[p] != '\''))
                return {};
            const char q = t[p++];
            const size_t end = t.find(q, p);
            if (end == std::string::npos || end - p > 32 || end == p)
                return {};
            const std::string s = t.substr(p, end - p);
            return s.find('\n') == std::string::npos ? s : std::string();
        }
    } // namespace

    const char *howName(How h)
    {
        static const char *const kNames[] = {"cleo", "pad3", "cheat", "dynamic", "lua", "lua-any", "ini", "setting", "declared"}; // the order of How
        const size_t i = static_cast<size_t>(h);
        return i < sizeof kNames / sizeof kNames[0] ? kNames[i] : "?";
    }

    std::vector<Hit> scanCleo(const std::string &b)
    {
        std::vector<Hit> out;
        for (size_t i = 0; i + 3 < b.size(); ++i)
        {
            const uint8_t lo = static_cast<uint8_t>(b[i]), hi = static_cast<uint8_t>(b[i + 1]);
            const uint16_t id = static_cast<uint16_t>(lo | ((hi & 0x7F) << 8)); // bit 15: the negated form (8AB0 ...)
            if (id == 0x0AB0)
            {
                // operand: 04 int8, 05 int16, 01 int32 (a literal key); 02 / 03 / 07 / 08 a variable or an array element
                const uint8_t t = static_cast<uint8_t>(b[i + 2]);
                const size_t n = t == 4 ? 1 : t == 5 ? 2 : t == 1 ? 4 : 0;
                if (n && i + 3 + n <= b.size())
                {
                    const uint32_t vk = readLe(b, i + 3, static_cast<int>(n));
                    const int key = vk::toKey(vk);
                    if (key)
                    {
                        Hit h;
                        h.how = How::ScriptKey, h.key = key, h.vk = vk;
                        addHit(out, h);
                    }
                }
                else if ((t == 2 || t == 3 || t == 7 || t == 8) && i + 5 <= b.size())
                {
                    Hit h;
                    h.how = How::Dynamic;
                    addHit(out, h);
                }
            }
            else if (id == 0x00E1 && i + 5 < b.size())
            {
                // pad 3 (04 03), button 1-9 (04 0N): CLEO for Android's touch zones, the digit keys here (sa_cleo.cpp g_pad3Keys)
                const uint8_t t0 = static_cast<uint8_t>(b[i + 2]), pad = static_cast<uint8_t>(b[i + 3]), t1 = static_cast<uint8_t>(b[i + 4]),
                              btn = static_cast<uint8_t>(b[i + 5]);
                if (t0 == 4 && pad == 3 && t1 == 4 && btn >= 1 && btn <= 9)
                {
                    Hit h;
                    h.how = How::PadDigit, h.vk = 0x30u + btn, h.key = vk::toKey(h.vk);
                    addHit(out, h);
                }
            }
            else if (id == 0x0ADC)
            {
                const std::string t = cheatAt(b, i + 2);
                if (!t.empty())
                {
                    Hit h;
                    h.how = How::Cheat, h.text = t;
                    addHit(out, h);
                }
            }
        }
        return out;
    }

    std::vector<Hit> scanLua(const std::string &t, NameToKey byName)
    {
        std::vector<Hit> out;
        for (const char *call : {"keys.on", "keys.down"})
        {
            const size_t len = std::strlen(call);
            for (size_t p = t.find(call); p != std::string::npos; p = t.find(call, p + len))
            {
                if (p > 0 && (std::isalnum(static_cast<unsigned char>(t[p - 1])) || t[p - 1] == '_' || t[p - 1] == '.'))
                    continue;
                if (inLuaComment(t, p))
                    continue;
                const std::string name = luaLiteralArg(t, p + len);
                if (name.empty())
                    continue;
                Hit h;
                h.how = How::LuaKey, h.text = name, h.key = byName ? byName(name) : 0;
                addHit(out, h);
            }
        }
        for (size_t p = t.find("events.on"); p != std::string::npos; p = t.find("events.on", p + 9))
        {
            if (inLuaComment(t, p))
                continue;
            if (sa_util::lower(luaLiteralArg(t, p + 9)) == "key")
            {
                Hit h;
                h.how = How::LuaAny;
                addHit(out, h);
            }
        }
        return out;
    }

    bool iniNameIsKey(const std::string &name)
    {
        const std::string n = sa_util::lower(name);
        if (n.find("key") == std::string::npos)
            return false;
        for (const char *no : {"keyboard", "keyframe", "monkey", "turkey", "jockey", "hockey", "whiskey", "keyword"})
            if (n.find(no) != std::string::npos)
                return false;
        return true;
    }

    int iniValueKey(const std::string &value, NameToKey byName, uint32_t *vkOut)
    {
        std::string v = sa_util::trim(value);
        const size_t cut = v.find_first_of(";#");
        if (cut != std::string::npos && cut > 0)
            v = sa_util::trim(v.substr(0, cut));
        if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'') && v.back() == v.front())
            v = v.substr(1, v.size() - 2);
        if (v.empty() || v.size() > 24)
            return 0;
        const std::string l = sa_util::lower(v);
        auto fromVk = [&](unsigned long n) {
            if (n == 0 || n > 0xFE)
                return 0;
            if (vkOut)
                *vkOut = static_cast<uint32_t>(n);
            return vk::toKey(static_cast<uint32_t>(n));
        };
        if (l.size() > 2 && l[0] == '0' && l[1] == 'x' && std::all_of(l.begin() + 2, l.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }))
            return fromVk(std::strtoul(l.c_str() + 2, nullptr, 16));
        if (l.size() > 1 && std::all_of(l.begin(), l.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }))
            return fromVk(std::strtoul(l.c_str(), nullptr, 10)); // one digit alone is the digit key (below), not a code
        std::string name = v;
        if (sa_util::startsWith(l, "vk_"))
            name = v.substr(3);
        return byName ? byName(name) : 0;
    }

    std::vector<Hit> scanDeclared(const std::string &text, NameToKey byName)
    {
        std::vector<Hit> out;
        size_t at = 0;
        while (at < text.size())
        {
            size_t end = text.find('\n', at);
            if (end == std::string::npos)
                end = text.size();
            const std::string line = sa_util::trim(text.substr(at, end - at));
            at = end + 1;
            std::string k, v;
            if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[' || !sa_util::splitLine(line, k, v) || sa_util::lower(k) != "keys")
                continue;
            size_t pos = 0;
            while (pos <= v.size())
            {
                size_t comma = v.find(',', pos);
                if (comma == std::string::npos)
                    comma = v.size();
                const std::string item = sa_util::trim(v.substr(pos, comma - pos));
                pos = comma + 1;
                if (item.empty())
                    continue;
                std::string name = item, label;
                if (const size_t colon = item.find(':'); colon != std::string::npos)
                    name = sa_util::trim(item.substr(0, colon)), label = sa_util::trim(item.substr(colon + 1));
                Hit h;
                h.how = How::Declared;
                h.key = iniValueKey(name, byName, &h.vk);
                h.text = label.empty() ? name : label;
                out.push_back(std::move(h));
            }
        }
        return out;
    }

    std::vector<Hit> scanIni(const std::string &text, NameToKey byName)
    {
        std::vector<Hit> out;
        size_t at = 0;
        while (at < text.size())
        {
            size_t end = text.find('\n', at);
            if (end == std::string::npos)
                end = text.size();
            const std::string line = sa_util::trim(text.substr(at, end - at));
            at = end + 1;
            if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[')
                continue;
            std::string k, v;
            if (!sa_util::splitLine(line, k, v) || !iniNameIsKey(k))
                continue;
            uint32_t vk = 0;
            const int key = iniValueKey(v, byName, &vk);
            if (!key)
                continue;
            Hit h;
            h.how = How::Ini, h.key = key, h.vk = vk, h.text = k;
            addHit(out, h);
        }
        return out;
    }
}
