// The game's key codes alone, without the rest of platform.h: the launcher (which has a platform::Key of its own) reads the
// player's key settings with them too.
#pragma once

namespace platform
{
    // Key codes: the values raylib / GLFW use, so existing call sites and the control channel keep their numbers.
    enum KeyCode : int
    {
        KEY_NULL = 0,
        KEY_SPACE = 32,
        KEY_APOSTROPHE = 39,
        KEY_COMMA = 44,
        KEY_MINUS = 45,
        KEY_PERIOD = 46,
        KEY_SLASH = 47,
        KEY_ZERO = 48, KEY_ONE, KEY_TWO, KEY_THREE, KEY_FOUR, KEY_FIVE, KEY_SIX, KEY_SEVEN, KEY_EIGHT, KEY_NINE,
        KEY_SEMICOLON = 59,
        KEY_EQUAL = 61,
        KEY_A = 65, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O,
        KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
        KEY_LEFT_BRACKET = 91,
        KEY_BACKSLASH = 92,
        KEY_RIGHT_BRACKET = 93,
        KEY_GRAVE = 96,
        // [shared] KEYLAYOUT: the keys a US keyboard does not have. 161 is GLFW's WORLD_1; the rest have no GLFW number.
        KEY_NON_US_BACKSLASH = 161, // ISO keyboards: the key between left Shift and Z (<> on German and French ones)
        KEY_INTL_RO = 162,          // JIS: the key left of right Shift (ro, \ _)
        KEY_INTL_YEN = 163,         // JIS: the key left of Backspace (yen, |)
        KEY_INTL_HIRAGANA = 164,    // JIS (Windows): Katakana/Hiragana
        KEY_INTL_HENKAN = 165,      // JIS: Henkan (convert), right of Space
        KEY_INTL_MUHENKAN = 166,    // JIS: Muhenkan (no convert), left of Space
        KEY_LANG_KANA = 167,        // JIS (Mac): Kana; Korean keyboards: Han/Yeong
        KEY_LANG_EISU = 168,        // JIS (Mac): Eisu; Korean keyboards: Hanja
        KEY_ESCAPE = 256,
        KEY_ENTER = 257,
        KEY_TAB = 258,
        KEY_BACKSPACE = 259,
        KEY_INSERT = 260,
        KEY_DELETE = 261,
        KEY_RIGHT = 262,
        KEY_LEFT = 263,
        KEY_DOWN = 264,
        KEY_UP = 265,
        KEY_PAGE_UP = 266,
        KEY_PAGE_DOWN = 267,
        KEY_HOME = 268,
        KEY_END = 269,
        KEY_CAPS_LOCK = 280,
        KEY_F1 = 290, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12,
        KEY_KP_0 = 320, KEY_KP_1, KEY_KP_2, KEY_KP_3, KEY_KP_4, KEY_KP_5, KEY_KP_6, KEY_KP_7, KEY_KP_8, KEY_KP_9,
        KEY_KP_DECIMAL = 330,
        KEY_KP_DIVIDE = 331,
        KEY_KP_MULTIPLY = 332,
        KEY_KP_SUBTRACT = 333,
        KEY_KP_ADD = 334,
        KEY_KP_ENTER = 335,
        KEY_LEFT_SHIFT = 340,
        KEY_LEFT_CONTROL = 341,
        KEY_LEFT_ALT = 342,
        KEY_RIGHT_SHIFT = 344,
        KEY_RIGHT_CONTROL = 345,
        KEY_RIGHT_ALT = 346,
        // Mouse buttons and wheel notches as keys, so a control binding can be either (keyDown works for them; a wheel
        // notch is a short press: down 50 ms, then up 50 ms before the next one).
        KEY_MOUSE_LEFT = 400,
        KEY_MOUSE_RIGHT = 401,
        KEY_MOUSE_MIDDLE = 402,
        KEY_MOUSE_X1 = 403,
        KEY_MOUSE_X2 = 404,
        KEY_WHEEL_UP = 405,
        KEY_WHEEL_DOWN = 406,
        KEY_COUNT = 512,
    };
}
