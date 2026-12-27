// A key code's name ("F9", "Ctrl", "Keypad 4"). Pure (no SDL): the game's platform layer (keyName, keyId), the launcher (the
// tool keys it shows from sa.ini) and the checks share this one table.
// [shared] KEYLAYOUT: keyNameOf is the fixed name (a US keyboard's letters): the one written to files and handed to mods, so a
// saved name means the same key on every keyboard. keyLabelOf is what the player reads: on the keys whose character depends on
// the keyboard layout (letters, digits, punctuation, the ISO and JIS keys) it shows what that key types in the player's layout
// (AZERTY's key at US "Q" reads "A"); every other key keeps its fixed name.
#pragma once

#include "key_codes.h" // relative: the launcher has a platform/ folder of its own

#include <cstdint>
#include <cstdio>

namespace platform
{
    // `buffer` (at least 16 chars) holds the digits / letters / F-keys / keypad names; the rest are literals.
    inline const char *keyNameOf(int key, char *buffer)
    {
        if ((key >= KEY_A && key <= KEY_Z) || (key >= KEY_ZERO && key <= KEY_NINE))
            return (buffer[0] = static_cast<char>(key), buffer[1] = 0, buffer);
        if (key >= KEY_F1 && key <= KEY_F12)
            return (std::snprintf(buffer, 16, "F%d", key - KEY_F1 + 1), buffer);
        if (key >= KEY_KP_0 && key <= KEY_KP_9)
            return (std::snprintf(buffer, 16, "Keypad %d", key - KEY_KP_0), buffer);
        switch (key)
        {
        case KEY_SPACE: return "Space";
        case KEY_GRAVE: return "`";
        case KEY_MINUS: return "-";
        case KEY_EQUAL: return "=";
        case KEY_LEFT_BRACKET: return "[";
        case KEY_RIGHT_BRACKET: return "]";
        case KEY_BACKSLASH: return "\\";
        case KEY_SEMICOLON: return ";";
        case KEY_APOSTROPHE: return "'";
        case KEY_COMMA: return ",";
        case KEY_PERIOD: return ".";
        case KEY_SLASH: return "/";
        case KEY_NON_US_BACKSLASH: return "<>";
        case KEY_INTL_RO: return "Ro";
        case KEY_INTL_YEN: return "Yen";
        case KEY_INTL_HIRAGANA: return "Hiragana";
        case KEY_INTL_HENKAN: return "Henkan";
        case KEY_INTL_MUHENKAN: return "Muhenkan";
        case KEY_LANG_KANA: return "Kana";
        case KEY_LANG_EISU: return "Eisu";
        case KEY_ESCAPE: return "Escape";
        case KEY_ENTER: return "Enter";
        case KEY_TAB: return "Tab";
        case KEY_BACKSPACE: return "Backspace";
        case KEY_INSERT: return "Insert";
        case KEY_DELETE: return "Delete";
        case KEY_RIGHT: return "Right";
        case KEY_LEFT: return "Left";
        case KEY_DOWN: return "Down";
        case KEY_UP: return "Up";
        case KEY_HOME: return "Home";
        case KEY_END: return "End";
        case KEY_PAGE_UP: return "Page Up";
        case KEY_PAGE_DOWN: return "Page Down";
        case KEY_CAPS_LOCK: return "Caps Lock";
        case KEY_KP_DECIMAL: return "Keypad .";
        case KEY_KP_DIVIDE: return "Keypad /";
        case KEY_KP_MULTIPLY: return "Keypad *";
        case KEY_KP_SUBTRACT: return "Keypad -";
        case KEY_KP_ADD: return "Keypad +";
        case KEY_KP_ENTER: return "Keypad Enter";
        case KEY_LEFT_SHIFT: return "Shift"; // control bindings accept either side
        case KEY_LEFT_CONTROL: return "Ctrl";
        case KEY_LEFT_ALT: return "Alt";
        case KEY_RIGHT_SHIFT: return "Right Shift";
        case KEY_RIGHT_CONTROL: return "Right Ctrl";
        case KEY_RIGHT_ALT: return "Right Alt";
        case KEY_MOUSE_LEFT: return "Left mouse";
        case KEY_MOUSE_RIGHT: return "Right mouse";
        case KEY_MOUSE_MIDDLE: return "Middle mouse";
        case KEY_MOUSE_X1: return "Mouse 4";
        case KEY_MOUSE_X2: return "Mouse 5";
        case KEY_WHEEL_UP: return "Wheel up";
        case KEY_WHEEL_DOWN: return "Wheel down";
        default: return "?";
        }
    }

    // The keys whose character comes from the keyboard layout (keyLabelOf); the rest are named by keyNameOf alone.
    inline bool keyFollowsLayout(int key)
    {
        if ((key >= KEY_A && key <= KEY_Z) || (key >= KEY_ZERO && key <= KEY_NINE))
            return true;
        switch (key)
        {
        case KEY_GRAVE: case KEY_MINUS: case KEY_EQUAL: case KEY_LEFT_BRACKET: case KEY_RIGHT_BRACKET: case KEY_BACKSLASH:
        case KEY_SEMICOLON: case KEY_APOSTROPHE: case KEY_COMMA: case KEY_PERIOD: case KEY_SLASH:
        case KEY_NON_US_BACKSLASH: case KEY_INTL_RO: case KEY_INTL_YEN:
            return true;
        default:
            return false;
        }
    }

    // A typed character as it is printed on a key cap: the capital of a letter (Latin, Latin-1, Latin Extended-A, Greek,
    // Cyrillic); anything else as it is (ß has no capital on a key).
    inline uint32_t keyCapOf(uint32_t c)
    {
        if (c >= 'a' && c <= 'z')
            return c - 32;
        if (c >= 0xE0 && c <= 0xFE && c != 0xF7)
            return c - 32;
        if (c == 0xFF)
            return 0x178;
        if (c == 0x131) // Turkish dotless i: its key reads I (the dotted one's reads İ: the layout gives that capital, see below)
            return 'I';
        if (c >= 0x100 && c <= 0x17F && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x17F)
        {
            const bool oddUpper = (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E);
            if (oddUpper ? (c % 2 == 0) : (c % 2 == 1))
                return c - 1;
            return c;
        }
        if (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2)
            return c - 32;
        if (c >= 0x430 && c <= 0x44F)
            return c - 32;
        if (c >= 0x450 && c <= 0x45F)
            return c - 80;
        return c;
    }

    // The name the player reads. `typed`: the character the key types in the current layout without Shift (0: not known, as on
    // a build without a layout, or a key that types nothing; a layout whose capital is not the usual one, Turkish i -> İ, may
    // hand the capital itself); `asciiOnly`: for the game's own font, which has no other
    // characters (a key that types one of them keeps its fixed name). `buffer` as keyNameOf's.
    inline const char *keyLabelOf(int key, char *buffer, uint32_t typed, bool asciiOnly = false)
    {
        const bool printable = typed >= 0x21 && typed != 0x7F && !(typed >= 0x80 && typed < 0xA0) && typed != 0xA0 && typed != 0xAD &&
                               !(typed >= 0xD800 && typed <= 0xF8FF) && typed <= 0x10FFFF; // private use: the Mac's function keys
        if (!keyFollowsLayout(key) || !printable)
            return keyNameOf(key, buffer);
        const uint32_t c = keyCapOf(typed);
        if (asciiOnly && c > 0x7E)
        {
            // the game's font: an accented capital as its plain letter (Ü -> U, İ -> I); anything else keeps the fixed name
            static const char fold[] = "AAAAAAACEEEEIIIIDNOOOOO_OUUUUY";
            const char base = c >= 0xC0 && c <= 0xDD ? fold[c - 0xC0] : c == 0x130 ? 'I' : '_';
            if (base == '_')
                return keyNameOf(key, buffer);
            return (buffer[0] = base, buffer[1] = 0, buffer);
        }
        char *o = buffer; // UTF-8
        if (c < 0x80)
            *o++ = static_cast<char>(c);
        else if (c < 0x800)
            *o++ = static_cast<char>(0xC0 | (c >> 6)), *o++ = static_cast<char>(0x80 | (c & 0x3F));
        else if (c < 0x10000)
            *o++ = static_cast<char>(0xE0 | (c >> 12)), *o++ = static_cast<char>(0x80 | ((c >> 6) & 0x3F)), *o++ = static_cast<char>(0x80 | (c & 0x3F));
        else
            *o++ = static_cast<char>(0xF0 | (c >> 18)), *o++ = static_cast<char>(0x80 | ((c >> 12) & 0x3F)),
            *o++ = static_cast<char>(0x80 | ((c >> 6) & 0x3F)), *o++ = static_cast<char>(0x80 | (c & 0x3F));
        *o = 0;
        return buffer;
    }

    // The key that types `ch` (lower case, no Shift) by `typedOf(key)` (what keyLabelOf gets as `typed`); a key whose layout
    // is not known counts as its US letter. 0: none.
    template <class TypedOf>
    int keyTypingOf(char32_t ch, TypedOf typedOf)
    {
        int fixed = 0;
        char own[16];
        for (int k = 1; k < KEY_COUNT; ++k)
        {
            if (!keyFollowsLayout(k))
                continue;
            const uint32_t typed = typedOf(k);
            if (typed == static_cast<uint32_t>(ch))
                return k;
            const char *n = keyNameOf(k, own);
            if (!fixed && typed == 0 && ch < 0x80 && n[1] == 0 && keyCapOf(static_cast<uint32_t>(ch)) == static_cast<unsigned char>(n[0]))
                fixed = k;
        }
        return fixed;
    }
}
