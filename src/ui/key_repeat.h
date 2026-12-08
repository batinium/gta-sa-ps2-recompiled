// [sa] The overlay menus' key tracker state: this frame's and the last frame's keys, edges and auto-repeat (an edge,
// then every 60 ms once a key has been held 0.38 s). Cleanup F8: was the same edge / repeat code in the trainer
// (sa_trainer_menu.inc), the mod manager (sa_modmgr_ui.cpp) and the settings menu (settings_menu.cpp). Each menu keeps
// its own begin(): where its time and its keys come from (steady clock or ImGui time, the pad as keys) differ.
#pragma once

#include "platform/platform.h"

namespace ui
{
    // [sa] Numpad navigation (docs/UX_MENUS.md section 3): the keypad is the arrow keys for the menus - 8 / 2 up / down, 4 / 6 left / right,
    // 5 select (Enter), 0 back (Backspace), + / - the next / previous page or tab (Page Down / Up). The menus read the arrow keys, so a
    // menu's begin() calls KeyRepeat::applyNumpad() once its `now` is filled and before the edges are taken.
    inline constexpr int kNumpadNav[][2] = {
        {platform::KEY_KP_8, platform::KEY_UP},         {platform::KEY_KP_2, platform::KEY_DOWN},
        {platform::KEY_KP_4, platform::KEY_LEFT},       {platform::KEY_KP_6, platform::KEY_RIGHT},
        {platform::KEY_KP_5, platform::KEY_ENTER},      {platform::KEY_KP_0, platform::KEY_BACKSPACE},
        {platform::KEY_KP_ADD, platform::KEY_PAGE_DOWN}, {platform::KEY_KP_SUBTRACT, platform::KEY_PAGE_UP},
    };
    // the keypad key that stands for `key` in a menu is one of the keys a menu takes from the game
    inline bool isNumpadNavKey(int key)
    {
        for (const auto &p : kNumpadNav)
            if (p[0] == key)
                return true;
        return false;
    }

    struct KeyRepeat
    {
        static constexpr int kKeys = 512;
        static constexpr double kFirstRepeat = 0.38, kRepeatEvery = 0.06; // seconds
        bool now[kKeys] = {}, prev[kKeys] = {};
        double nextRepeat[kKeys] = {};
        double t = 0; // this frame's time in seconds (set by the menu's begin())

        // [sa] the keypad's keys count as the arrow / Enter / Backspace / Page keys they stand for (kNumpadNav)
        void applyNumpad()
        {
            for (const auto &p : kNumpadNav)
                if (now[p[0]])
                    now[p[1]] = true;
        }
        // a key went down this frame
        bool edge(int k) const { return now[k] && !prev[k]; }
        // an edge, then every kRepeatEvery while held (from kFirstRepeat after the edge: begin() sets nextRepeat)
        bool repeat(int k)
        {
            if (edge(k))
                return true;
            if (now[k] && t >= nextRepeat[k])
            {
                nextRepeat[k] = t + kRepeatEvery;
                return true;
            }
            return false;
        }
    };
}
