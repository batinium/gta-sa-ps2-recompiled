// Plain C++ check of the key names that follow the keyboard layout (src/platform/key_name.h: keyLabelOf, keyTypingOf;
// docs/CONTROLS.md "Key names follow your keyboard layout"). No SDL: each layout is a small table written here of what SDL hands
// the game for a key (SDL_GetKeyFromScancode with its default keycode options: AZERTY's number row as digits).
#include "platform/key_name.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>

static int g_fail = 0;
#define SAME(got, want)                                                                                \
    do                                                                                                 \
    {                                                                                                  \
        const std::string g_ = (got), w_ = (want);                                                     \
        if (g_ != w_)                                                                                  \
        {                                                                                              \
            std::printf("FAIL line %d: %s gave \"%s\", wanted \"%s\"\n", __LINE__, #got, g_.c_str(), w_.c_str()); \
            ++g_fail;                                                                                  \
        }                                                                                              \
    } while (0)

using namespace platform;
using Layout = std::map<int, uint32_t>;

static Layout us()
{
    Layout l;
    for (int k = KEY_A; k <= KEY_Z; ++k)
        l[k] = static_cast<uint32_t>('a' + (k - KEY_A));
    for (int k = KEY_ZERO; k <= KEY_NINE; ++k)
        l[k] = static_cast<uint32_t>(k);
    for (int k : {KEY_GRAVE, KEY_MINUS, KEY_EQUAL, KEY_LEFT_BRACKET, KEY_RIGHT_BRACKET, KEY_BACKSLASH, KEY_SEMICOLON, KEY_APOSTROPHE,
                  KEY_COMMA, KEY_PERIOD, KEY_SLASH})
        l[k] = static_cast<uint32_t>(k);
    return l;
}

static Layout french() // AZERTY (Windows / Linux; the Mac's differs in punctuation only)
{
    Layout l = us();
    l[KEY_Q] = 'a', l[KEY_A] = 'q', l[KEY_W] = 'z', l[KEY_Z] = 'w', l[KEY_SEMICOLON] = 'm', l[KEY_M] = ',';
    l[KEY_GRAVE] = 0xB2, l[KEY_MINUS] = ')', l[KEY_LEFT_BRACKET] = '^', l[KEY_RIGHT_BRACKET] = '$', l[KEY_APOSTROPHE] = 0xF9;
    l[KEY_BACKSLASH] = '*', l[KEY_COMMA] = ';', l[KEY_PERIOD] = ':', l[KEY_SLASH] = '!', l[KEY_NON_US_BACKSLASH] = '<';
    return l;
}

static Layout german() // QWERTZ
{
    Layout l = us();
    l[KEY_Y] = 'z', l[KEY_Z] = 'y', l[KEY_MINUS] = 0xDF, l[KEY_EQUAL] = 0xB4, l[KEY_LEFT_BRACKET] = 0xFC, l[KEY_RIGHT_BRACKET] = '+';
    l[KEY_SEMICOLON] = 0xF6, l[KEY_APOSTROPHE] = 0xE4, l[KEY_BACKSLASH] = '#', l[KEY_GRAVE] = '^', l[KEY_SLASH] = '-';
    l[KEY_NON_US_BACKSLASH] = '<';
    return l;
}

static Layout turkish() // Turkish Q: the I key types the dotless i, the next-but-one types i whose capital is İ (the platform hands İ)
{
    Layout l = us();
    l[KEY_I] = 0x131, l[KEY_APOSTROPHE] = 0x130, l[KEY_SEMICOLON] = 0x15F, l[KEY_LEFT_BRACKET] = 0x11F;
    return l;
}

static Layout japanese() // JIS
{
    Layout l = us();
    l[KEY_INTL_YEN] = 0xA5, l[KEY_INTL_RO] = '\\', l[KEY_EQUAL] = '^', l[KEY_LEFT_BRACKET] = '@';
    return l;
}

static Layout russian() // what SDL gives without its latin_letters option: Cyrillic
{
    Layout l = us();
    l[KEY_A] = 0x444, l[KEY_Q] = 0x439;
    return l;
}

static std::string layoutLabel(const Layout &l, int key, bool ascii = false)
{
    char buffer[16];
    const auto it = l.find(key);
    return keyLabelOf(key, buffer, it == l.end() ? 0u : it->second, ascii);
}

static int letterKeyIn(const Layout &l, char32_t ch)
{
    return keyTypingOf(ch, [&](int k) {
        const auto it = l.find(k);
        return it == l.end() ? 0u : it->second;
    });
}

int main()
{
    char fixed[16];
    // US: every key reads as its fixed name
    const Layout u = us();
    for (int k = 1; k < KEY_COUNT; ++k)
        SAME(layoutLabel(u, k), keyNameOf(k, fixed));
    // no layout known: the fixed names; the new keys have names of their own
    const Layout none;
    SAME(layoutLabel(none, KEY_Q), "Q");
    SAME(layoutLabel(none, KEY_NON_US_BACKSLASH), "<>");
    SAME(layoutLabel(none, KEY_INTL_RO), "Ro");
    SAME(layoutLabel(none, KEY_INTL_YEN), "Yen");
    SAME(layoutLabel(none, KEY_INTL_HENKAN), "Henkan");
    SAME(layoutLabel(none, KEY_LANG_KANA), "Kana");

    // French AZERTY
    const Layout fr = french();
    SAME(layoutLabel(fr, KEY_Q), "A");
    SAME(layoutLabel(fr, KEY_A), "Q");
    SAME(layoutLabel(fr, KEY_W), "Z");
    SAME(layoutLabel(fr, KEY_Z), "W");
    SAME(layoutLabel(fr, KEY_SEMICOLON), "M");
    SAME(layoutLabel(fr, KEY_M), ",");
    SAME(layoutLabel(fr, KEY_ONE), "1");
    SAME(layoutLabel(fr, KEY_APOSTROPHE), "\xC3\x99"); // Ù
    SAME(layoutLabel(fr, KEY_APOSTROPHE, true), "U");  // the game's font
    SAME(layoutLabel(fr, KEY_GRAVE), "\xC2\xB2");      // ²
    SAME(layoutLabel(fr, KEY_GRAVE, true), "`");       // no plain letter: the fixed name
    SAME(layoutLabel(fr, KEY_NON_US_BACKSLASH), "<");
    SAME(layoutLabel(fr, KEY_F1), "F1");
    SAME(layoutLabel(fr, KEY_LEFT_SHIFT), "Shift");
    SAME(layoutLabel(fr, KEY_KP_4), "Keypad 4");
    SAME(layoutLabel(fr, KEY_SPACE), "Space");

    // German QWERTZ
    const Layout de = german();
    SAME(layoutLabel(de, KEY_Y), "Z");
    SAME(layoutLabel(de, KEY_Z), "Y");
    SAME(layoutLabel(de, KEY_MINUS), "\xC3\x9F"); // ß has no capital on a key
    SAME(layoutLabel(de, KEY_MINUS, true), "-");
    SAME(layoutLabel(de, KEY_LEFT_BRACKET), "\xC3\x9C"); // Ü
    SAME(layoutLabel(de, KEY_LEFT_BRACKET, true), "U");
    SAME(layoutLabel(de, KEY_SEMICOLON), "\xC3\x96"); // Ö
    SAME(layoutLabel(de, KEY_NON_US_BACKSLASH), "<");

    // Turkish Q
    const Layout tr = turkish();
    SAME(layoutLabel(tr, KEY_I), "I");
    SAME(layoutLabel(tr, KEY_APOSTROPHE), "\xC4\xB0"); // İ
    SAME(layoutLabel(tr, KEY_APOSTROPHE, true), "I");
    SAME(layoutLabel(tr, KEY_SEMICOLON), "\xC5\x9E"); // Ş
    SAME(layoutLabel(tr, KEY_LEFT_BRACKET), "\xC4\x9E"); // Ğ

    // Japanese JIS
    const Layout jp = japanese();
    SAME(layoutLabel(jp, KEY_INTL_YEN), "\xC2\xA5"); // ¥
    SAME(layoutLabel(jp, KEY_INTL_YEN, true), "Yen");
    SAME(layoutLabel(jp, KEY_INTL_RO), "\\");
    SAME(layoutLabel(jp, KEY_INTL_HENKAN), "Henkan"); // types nothing: its own name
    SAME(layoutLabel(jp, KEY_LEFT_BRACKET), "@");

    // Cyrillic capitals
    const Layout ru = russian();
    SAME(layoutLabel(ru, KEY_A), "\xD0\xA4"); // Ф
    SAME(layoutLabel(ru, KEY_Q), "\xD0\x99"); // Й
    SAME(layoutLabel(ru, KEY_A, true), "A");

    // what a key cannot show: control characters, a Mac function key's private-use character, a space
    Layout odd = us();
    odd[KEY_A] = 0x0D, odd[KEY_B] = 0xF704, odd[KEY_C] = ' ';
    SAME(layoutLabel(odd, KEY_A), "A");
    SAME(layoutLabel(odd, KEY_B), "B");
    SAME(layoutLabel(odd, KEY_C), "C");

    // the question cards' Y and N: the keys that type them
    SAME(std::to_string(letterKeyIn(u, U'y')), std::to_string(KEY_Y));
    SAME(std::to_string(letterKeyIn(de, U'y')), std::to_string(KEY_Z));
    SAME(std::to_string(letterKeyIn(de, U'z')), std::to_string(KEY_Y));
    SAME(std::to_string(letterKeyIn(fr, U'y')), std::to_string(KEY_Y));
    SAME(std::to_string(letterKeyIn(fr, U'n')), std::to_string(KEY_N));
    SAME(std::to_string(letterKeyIn(fr, U'a')), std::to_string(KEY_Q));
    SAME(std::to_string(letterKeyIn(none, U'y')), std::to_string(KEY_Y)); // no layout known: the US key
    SAME(std::to_string(letterKeyIn(ru, U'q')), std::to_string(0));      // nothing types it (and its US key types another letter)

    std::printf("key names: %s\n", g_fail ? "FAILED" : "all passed");
    return g_fail ? 1 : 0;
}
