// See sa_keymap_core.h.
#include "game/sa_keymap_core.h"

#include "platform/platform.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace gtasa::keymap
{
    namespace
    {
        using namespace platform;

        // A script that tests "Shift" / "Ctrl" / "Alt" / "Enter" reads either side (sa_modkeys.cpp folds them to the left one)
        void alsoKeys(int key, std::vector<int> &out)
        {
            out.push_back(key);
            switch (key)
            {
            case KEY_LEFT_SHIFT: out.push_back(KEY_RIGHT_SHIFT); break;
            case KEY_LEFT_CONTROL: out.push_back(KEY_RIGHT_CONTROL); break;
            case KEY_LEFT_ALT: out.push_back(KEY_RIGHT_ALT); break;
            case KEY_ENTER: out.push_back(KEY_KP_ENTER); break;
            default: break;
            }
        }
        std::string clean(std::string s) // the command's separators stay out of the words
        {
            for (char &c : s)
                if (c == ';' || c == '|' || c == ',' || c == '\n')
                    c = ' ';
            return s;
        }
    }

    const char *ownerName(Owner o)
    {
        static const char *const words[] = {"free", "game", "menu", "tool", "mod"};
        return words[static_cast<int>(o)];
    }
    const char *ownerTitle(Owner o)
    {
        static const char *const words[] = {"Free", "Game control", "Port menu key", "Port tool key", "Mod key"};
        return words[static_cast<int>(o)];
    }
    const char *toolModeName(ToolMode m)
    {
        static const char *const words[] = {"off", "chord", "plain"};
        return words[static_cast<int>(m)];
    }

    Owner tintOf(const std::vector<Use> &uses)
    {
        bool menu = false, toolPlain = false, game = false, mod = false, toolChord = false;
        for (const Use &u : uses)
        {
            menu = menu || u.owner == Owner::Menu;
            toolPlain = toolPlain || (u.owner == Owner::Tool && !u.chord);
            game = game || u.owner == Owner::Game;
            mod = mod || u.owner == Owner::Mod;
            toolChord = toolChord || (u.owner == Owner::Tool && u.chord);
        }
        if (menu)
            return Owner::Menu;
        if (toolPlain)
            return Owner::Tool;
        if (game)
            return Owner::Game;
        if (mod)
            return Owner::Mod;
        return toolChord ? Owner::Tool : Owner::Free;
    }

    std::vector<KeyInfo> resolveOwners(const Inputs &in)
    {
        std::map<int, KeyInfo> m;
        auto add = [&](int key, Use u) {
            KeyInfo &k = m[key];
            k.key = key;
            k.uses.push_back(std::move(u));
        };
        for (const Binding &b : in.bindings)
        {
            if (b.key <= 0)
                continue;
            Use u;
            u.owner = b.owner;
            u.what = b.what;
            u.setting = b.setting;
            if (b.owner == Owner::Tool && b.followsMode)
            {
                if (in.mode == ToolMode::Off)
                    continue; // no direct key at all: the plain key is free
                u.chord = in.mode == ToolMode::Chord;
            }
            add(b.key, std::move(u));
        }
        if (in.mode == ToolMode::Chord)
            for (int key : in.chordKeys)
            {
                Use u;
                u.owner = Owner::Tool;
                u.what = "Held with a tool key (" + in.chord + ")";
                u.chord = u.modifier = true;
                add(key, std::move(u));
            }
        for (const ModUse &mu : in.mods)
        {
            if (mu.key <= 0)
                continue;
            std::vector<int> keys;
            alsoKeys(mu.key, keys);
            for (int key : keys)
            {
                Use u;
                u.owner = Owner::Mod;
                u.what = "Mod key";
                u.mod = mu.mod;
                u.file = mu.file;
                u.exact = mu.exact;
                add(key, std::move(u));
            }
        }
        std::vector<KeyInfo> out;
        for (auto &[key, k] : m)
        {
            bool mod = false, port = false;
            std::vector<std::string> mods;
            for (const Use &u : k.uses)
            {
                if (u.owner == Owner::Mod)
                {
                    mod = true;
                    if (std::find(mods.begin(), mods.end(), u.mod) == mods.end())
                        mods.push_back(u.mod);
                }
                port = port || u.owner == Owner::Menu || (u.owner == Owner::Tool && !u.chord);
                k.game = k.game || u.owner == Owner::Game;
            }
            k.clash = mod && port;
            k.shared = mods.size() > 1;
            k.game = k.game && mod;
            k.tint = tintOf(k.uses);
            out.push_back(std::move(k));
        }
        return out;
    }

    std::string useText(const Use &u, int key, const std::string &chord, const NameFn &name)
    {
        const std::string setting = u.setting.empty() ? " (fixed key)" : " (" + u.setting + ")";
        switch (u.owner)
        {
        case Owner::Game: return "Game control: " + u.what + setting;
        case Owner::Menu: return "Port menu: " + u.what + setting;
        case Owner::Tool:
            if (u.modifier)
                return "Port tools: " + u.what;
            if (u.chord)
                return "Port tool: " + u.what + ", pressed as " + chord + "+" + name(key) + setting;
            return "Port tool: " + u.what + setting;
        case Owner::Mod:
            return "Mod " + u.mod + ": " + u.file + (u.exact ? " (seen while the game ran)" : " (found in its files; CLEO and ini matches are a guess)");
        case Owner::Free: break;
        }
        return u.what;
    }

    std::string detailText(const KeyInfo &k, const Inputs &in, const NameFn &name)
    {
        std::string s = name(k.key) + ": " + (k.uses.empty() ? "Free" : ownerTitle(k.tint));
        if (k.uses.empty())
            return s + "\nNothing uses this key: no game control, no key of the port, no mod. Free for a mod.";
        for (const Use &u : k.uses)
            s += "\n" + useText(u, k.key, in.chord, name);
        if (k.clash)
            s += "\nClash: a plain press reaches the port and a mod. Move the mod's key, or the port's in Settings > Keyboard & mouse"
                 " (or use the Tool keys chord).";
        else if (k.game)
            s += "\nThe mod's key is also a game control: CJ reacts to it as well.";
        if (k.shared)
            s += "\nSeveral mods use this key.";
        bool chordTool = false;
        for (const Use &u : k.uses)
            chordTool = chordTool || (u.owner == Owner::Tool && u.chord && !u.modifier);
        if (chordTool)
            s += "\nA plain press of " + name(k.key) + " does not reach the tool: mods may use it.";
        return s;
    }

    std::string keyLine(const KeyInfo &k, const NameFn &name)
    {
        std::string flags;
        auto flag = [&](bool on, const char *w) {
            if (on)
                flags += (flags.empty() ? "" : ",") + std::string(w);
        };
        flag(k.clash, "clash");
        flag(k.shared, "shared");
        flag(k.game, "game");
        std::string uses;
        for (const Use &u : k.uses)
        {
            if (!uses.empty())
                uses += ",";
            uses += std::string(ownerName(u.owner)) + (u.chord ? "/chord" : "") + ":" + clean(u.owner == Owner::Mod ? u.mod : u.what);
        }
        return name(k.key) + ";" + ownerName(k.tint) + ";" + (flags.empty() ? "-" : flags) + ";" + uses;
    }

    // ---------------- the picture ----------------
    namespace
    {
        struct Layout
        {
            std::vector<Cell> cells;
            float w = 0, h = 0;
        };
        const Layout &built()
        {
            static const Layout L = [] {
                Layout l;
                auto put = [&](int key, const char *label, float x, float y, float w = 1.0f, float h = 1.0f) {
                    l.cells.push_back({key, label, x, y, w, h});
                    l.w = std::max(l.w, x + w);
                    l.h = std::max(l.h, y + h);
                };
                // function row
                put(KEY_ESCAPE, "Esc", 0, 0);
                for (int i = 0; i < 12; ++i)
                {
                    static const char *const fn[] = {"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12"};
                    put(KEY_F1 + i, fn[i], 2.0f + static_cast<float>(i) + static_cast<float>(i / 4) * 0.5f, 0);
                }
                // number row
                float x = 0;
                put(KEY_GRAVE, "`", x++, 1.5f);
                for (int d = 1; d <= 9; ++d)
                {
                    static const char *const dg[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
                    put(KEY_ZERO + d, dg[d - 1], x++, 1.5f);
                }
                put(KEY_ZERO, "0", x++, 1.5f);
                put(KEY_MINUS, "-", x++, 1.5f);
                put(KEY_EQUAL, "=", x++, 1.5f);
                put(KEY_BACKSPACE, "Bksp", x, 1.5f, 2.0f);
                // top letter row
                put(KEY_TAB, "Tab", 0, 2.5f, 1.5f);
                {
                    static const int top[] = {KEY_Q, KEY_W, KEY_E, KEY_R, KEY_T, KEY_Y, KEY_U, KEY_I, KEY_O, KEY_P};
                    static const char *const tl[] = {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P"};
                    for (int i = 0; i < 10; ++i)
                        put(top[i], tl[i], 1.5f + static_cast<float>(i), 2.5f);
                }
                put(KEY_LEFT_BRACKET, "[", 11.5f, 2.5f);
                put(KEY_RIGHT_BRACKET, "]", 12.5f, 2.5f);
                put(KEY_BACKSLASH, "\\", 13.5f, 2.5f, 1.5f);
                // home row
                put(KEY_CAPS_LOCK, "Caps", 0, 3.5f, 1.75f);
                {
                    static const int home[] = {KEY_A, KEY_S, KEY_D, KEY_F, KEY_G, KEY_H, KEY_J, KEY_K, KEY_L};
                    static const char *const hl[] = {"A", "S", "D", "F", "G", "H", "J", "K", "L"};
                    for (int i = 0; i < 9; ++i)
                        put(home[i], hl[i], 1.75f + static_cast<float>(i), 3.5f);
                }
                put(KEY_SEMICOLON, ";", 10.75f, 3.5f);
                put(KEY_APOSTROPHE, "'", 11.75f, 3.5f);
                put(KEY_ENTER, "Enter", 12.75f, 3.5f, 2.25f);
                // bottom letter row
                put(KEY_LEFT_SHIFT, "Shift", 0, 4.5f, 2.25f);
                {
                    static const int bot[] = {KEY_Z, KEY_X, KEY_C, KEY_V, KEY_B, KEY_N, KEY_M};
                    static const char *const bl[] = {"Z", "X", "C", "V", "B", "N", "M"};
                    for (int i = 0; i < 7; ++i)
                        put(bot[i], bl[i], 2.25f + static_cast<float>(i), 4.5f);
                }
                put(KEY_COMMA, ",", 9.25f, 4.5f);
                put(KEY_PERIOD, ".", 10.25f, 4.5f);
                put(KEY_SLASH, "/", 11.25f, 4.5f);
                put(KEY_RIGHT_SHIFT, "Shift", 12.25f, 4.5f, 2.75f);
                // space row (the keys between Ctrl and Alt are the computer's own: not drawn)
                put(KEY_LEFT_CONTROL, "Ctrl", 0, 5.5f, 1.5f);
                put(KEY_LEFT_ALT, "Alt", 3.0f, 5.5f, 1.5f);
                put(KEY_SPACE, "Space", 4.5f, 5.5f, 6.0f);
                put(KEY_RIGHT_ALT, "Alt", 10.5f, 5.5f, 1.5f);
                put(KEY_RIGHT_CONTROL, "Ctrl", 13.5f, 5.5f, 1.5f);
                // navigation block
                put(KEY_INSERT, "Ins", 15.5f, 1.5f);
                put(KEY_HOME, "Home", 16.5f, 1.5f);
                put(KEY_PAGE_UP, "PgUp", 17.5f, 1.5f);
                put(KEY_DELETE, "Del", 15.5f, 2.5f);
                put(KEY_END, "End", 16.5f, 2.5f);
                put(KEY_PAGE_DOWN, "PgDn", 17.5f, 2.5f);
                put(KEY_UP, "Up", 16.5f, 4.5f);
                put(KEY_LEFT, "Left", 15.5f, 5.5f);
                put(KEY_DOWN, "Down", 16.5f, 5.5f);
                put(KEY_RIGHT, "Right", 17.5f, 5.5f);
                // numpad
                put(KEY_KP_DIVIDE, "/", 20.0f, 1.5f);
                put(KEY_KP_MULTIPLY, "*", 21.0f, 1.5f);
                put(KEY_KP_SUBTRACT, "-", 22.0f, 1.5f);
                put(KEY_KP_7, "7", 19.0f, 2.5f);
                put(KEY_KP_8, "8", 20.0f, 2.5f);
                put(KEY_KP_9, "9", 21.0f, 2.5f);
                put(KEY_KP_ADD, "+", 22.0f, 2.5f, 1.0f, 2.0f);
                put(KEY_KP_4, "4", 19.0f, 3.5f);
                put(KEY_KP_5, "5", 20.0f, 3.5f);
                put(KEY_KP_6, "6", 21.0f, 3.5f);
                put(KEY_KP_1, "1", 19.0f, 4.5f);
                put(KEY_KP_2, "2", 20.0f, 4.5f);
                put(KEY_KP_3, "3", 21.0f, 4.5f);
                put(KEY_KP_ENTER, "Ent", 22.0f, 4.5f, 1.0f, 2.0f);
                put(KEY_KP_0, "0", 19.0f, 5.5f, 2.0f);
                put(KEY_KP_DECIMAL, ".", 21.0f, 5.5f);
                // the mouse (fire and aim are on it by default)
                put(KEY_MOUSE_LEFT, "LMB", 0, 7.2f, 1.6f);
                put(KEY_MOUSE_MIDDLE, "MMB", 1.8f, 7.2f, 1.6f);
                put(KEY_MOUSE_RIGHT, "RMB", 3.6f, 7.2f, 1.6f);
                put(KEY_MOUSE_X1, "X1", 5.4f, 7.2f, 1.6f);
                put(KEY_MOUSE_X2, "X2", 7.2f, 7.2f, 1.6f);
                put(KEY_WHEEL_UP, "Whl up", 9.0f, 7.2f, 1.6f);
                put(KEY_WHEEL_DOWN, "Whl dn", 10.8f, 7.2f, 1.6f);
                return l;
            }();
            return L;
        }
    }

    const std::vector<Cell> &pictureLayout() { return built().cells; }
    float layoutWidth() { return built().w; }
    float layoutHeight() { return built().h; }
    const Cell *cellOf(int key)
    {
        for (const Cell &c : built().cells)
            if (c.key == key)
                return &c;
        return nullptr;
    }

    int neighbour(int key, Dir d)
    {
        const Cell *cur = cellOf(key);
        if (!cur)
            return key;
        const float cx = cur->x + cur->w * 0.5f, cy = cur->y + cur->h * 0.5f;
        const bool horizontal = d == Dir::Left || d == Dir::Right;
        const float sign = (d == Dir::Right || d == Dir::Down) ? 1.0f : -1.0f;
        int best = key;
        float bestScore = 1e9f;
        for (const Cell &c : built().cells)
        {
            if (c.key == key)
                continue;
            const float dx = c.x + c.w * 0.5f - cx, dy = c.y + c.h * 0.5f - cy;
            const float along = (horizontal ? dx : dy) * sign, across = std::fabs(horizontal ? dy : dx);
            if (along < 0.4f) // not in that direction (half a key of slack for the wide keys' centres)
                continue;
            if (horizontal ? across > 0.9f : across > 3.0f) // left / right stay in the row; up / down may jump a gap
                continue;
            const float score = along + across * (horizontal ? 4.0f : 1.5f);
            if (score < bestScore)
                bestScore = score, best = c.key;
        }
        return best;
    }

    const char *viewName(View v)
    {
        static const char *const kNames[] = {"picture", "list", "actions", "pad"};
        return kNames[static_cast<int>(v)];
    }
    bool viewFromName(const std::string &name, View &out)
    {
        for (View v : {View::Picture, View::List, View::Actions, View::Pad})
            if (name == viewName(v))
                return out = v, true;
        return false;
    }
    View effectiveView(View want, bool pictureFits, bool remap)
    {
        if ((want == View::Actions || want == View::Pad) && !remap)
            want = View::Picture;
        if (want == View::Picture && !pictureFits)
            want = View::List;
        return want;
    }
    View stepView(View cur, int dir, bool pictureFits, bool remap)
    {
        std::vector<View> offered;
        for (View v : {View::Picture, View::List, View::Actions, View::Pad})
            if ((v != View::Picture || pictureFits) && ((v != View::Actions && v != View::Pad) || remap))
                offered.push_back(v);
        const int n = static_cast<int>(offered.size());
        for (int i = 0; i < n; ++i)
            if (offered[static_cast<size_t>(i)] == cur)
                return offered[static_cast<size_t>((i + (dir < 0 ? n - 1 : 1)) % n)];
        return offered[0];
    }
    int stepIndex(int cur, int dir, int count)
    {
        if (count <= 0)
            return 0;
        return ((cur + (dir < 0 ? -1 : 1)) % count + count) % count;
    }
}
