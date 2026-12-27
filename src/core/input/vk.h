// [sa] Windows virtual-key codes (what PC CLEO scripts pass to 0AB0 IS_KEY_PRESSED, and what mod ini files often hold) to
// platform::Key. Header-only, needs only the Key enum (platform/key_codes.h), so the headless mod-keys check includes it too.
// Moved here from sa_cleo.cpp (its key test) for the Mod keys page (sa_modkeys.h): one table for both.
#pragma once

#include "../../platform/key_codes.h" // relative: the launcher has a platform/ folder of its own

#include <cstdint>

namespace core::vk
{
    // a virtual-key code as a platform::Key; 0 for a code this port has no key for
    inline int toKey(uint32_t vk)
    {
        using namespace platform;
        if (vk >= 0x41 && vk <= 0x5A)
            return KEY_A + static_cast<int>(vk - 0x41);
        if (vk >= 0x30 && vk <= 0x39)
            return KEY_ZERO + static_cast<int>(vk - 0x30);
        if (vk >= 0x60 && vk <= 0x69)
            return KEY_KP_0 + static_cast<int>(vk - 0x60);
        if (vk >= 0x70 && vk <= 0x7B)
            return KEY_F1 + static_cast<int>(vk - 0x70);
        switch (vk)
        {
        case 0x01: return KEY_MOUSE_LEFT;
        case 0x02: return KEY_MOUSE_RIGHT;
        case 0x04: return KEY_MOUSE_MIDDLE;
        case 0x05: return KEY_MOUSE_X1;
        case 0x06: return KEY_MOUSE_X2;
        case 0x08: return KEY_BACKSPACE;
        case 0x09: return KEY_TAB;
        case 0x0D: return KEY_ENTER;
        case 0x10: case 0xA0: return KEY_LEFT_SHIFT;
        case 0x11: case 0xA2: return KEY_LEFT_CONTROL;
        case 0x12: case 0xA4: return KEY_LEFT_ALT;
        case 0xA1: return KEY_RIGHT_SHIFT;
        case 0xA3: return KEY_RIGHT_CONTROL;
        case 0xA5: return KEY_RIGHT_ALT;
        case 0x14: return KEY_CAPS_LOCK;
        case 0x1B: return KEY_ESCAPE;
        case 0x20: return KEY_SPACE;
        case 0x21: return KEY_PAGE_UP;
        case 0x22: return KEY_PAGE_DOWN;
        case 0x23: return KEY_END;
        case 0x24: return KEY_HOME;
        case 0x25: return KEY_LEFT;
        case 0x26: return KEY_UP;
        case 0x27: return KEY_RIGHT;
        case 0x28: return KEY_DOWN;
        case 0x2D: return KEY_INSERT;
        case 0x2E: return KEY_DELETE;
        case 0x6A: return KEY_KP_MULTIPLY;
        case 0x6B: return KEY_KP_ADD;
        case 0x6D: return KEY_KP_SUBTRACT;
        case 0x6E: return KEY_KP_DECIMAL;
        case 0x6F: return KEY_KP_DIVIDE;
        case 0xBA: return KEY_SEMICOLON;
        case 0xBB: return KEY_EQUAL;
        case 0xBC: return KEY_COMMA;
        case 0xBD: return KEY_MINUS;
        case 0xBE: return KEY_PERIOD;
        case 0xBF: return KEY_SLASH;
        case 0xC0: return KEY_GRAVE;
        case 0xDB: return KEY_LEFT_BRACKET;
        case 0xDC: return KEY_BACKSLASH;
        case 0xDD: return KEY_RIGHT_BRACKET;
        case 0xDE: return KEY_APOSTROPHE;
        case 0xE2: return KEY_NON_US_BACKSLASH; // VK_OEM_102, the ISO key
        case 0x1C: return KEY_INTL_HENKAN; // VK_CONVERT
        case 0x1D: return KEY_INTL_MUHENKAN; // VK_NONCONVERT
        default: return 0;
        }
    }
}
