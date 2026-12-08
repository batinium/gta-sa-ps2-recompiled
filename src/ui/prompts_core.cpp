// [sa] Button prompts, the plain C++ half (prompts_core.h).
#include "ui/prompts_core.h"

#include <cctype>

namespace ui::prompts
{
    namespace
    {
        Item face(Button b, Device d, const NameFn &name, const std::string &label)
        {
            Item it;
            it.look = Look::Face;
            it.face = b;
            it.device = d;
            it.cap = name(b, d);
            it.label = label;
            return it;
        }

        Item pill(Device d, const std::string &cap, const std::string &label)
        {
            Item it;
            it.look = Look::Pill;
            it.device = d;
            it.cap = cap;
            it.label = label;
            return it;
        }

        Item plainItem(Device d, const std::string &label)
        {
            Item it;
            it.look = Look::Plain;
            it.device = d;
            it.label = label;
            return it;
        }
    }

    std::vector<Item> resolve(const std::vector<Hint> &hints, Device d, const NameFn &name)
    {
        std::vector<Item> out;
        for (const Hint &h : hints)
        {
            if (d == Device::Touch) // a finger has no buttons: only the words made for it
            {
                if (!h.touch.empty())
                    out.push_back(plainItem(d, h.touch));
                continue;
            }
            if (h.act == Act::Text)
            {
                if (!h.key.empty()) // a keyboard shortcut: a key cap there, nothing on a pad
                {
                    if (d == Device::Keyboard)
                    {
                        Item it = plainItem(d, h.label);
                        it.look = Look::Cap;
                        it.cap = h.key;
                        out.push_back(it);
                    }
                    continue;
                }
                const std::string &t = d != Device::Keyboard && !h.pad.empty() ? h.pad : h.label;
                if (!t.empty())
                    out.push_back(plainItem(d, t));
                continue;
            }
            if (d == Device::Keyboard)
            {
                Item it;
                it.look = Look::Cap;
                it.device = d;
                it.label = h.label;
                switch (h.act)
                {
                case Act::Confirm: it.cap = h.key.empty() ? "Enter" : h.key; break;
                case Act::Back: it.cap = h.key.empty() ? "Backspace" : h.key; break;
                case Act::Close: it.cap = h.key.empty() ? "Esc" : h.key; break;
                case Act::Change: it.cap = h.key.empty() ? "Left/Right" : h.key; break;
                case Act::Move: it.cap = h.key.empty() ? "Up/Down" : h.key; break;
                case Act::Tab: it.cap = h.key.empty() ? "Tab" : h.key; break;
                case Act::Chip: it.cap = h.key.empty() ? "Tab" : h.key; break;
                default: it.cap = h.key; break; // Square / Triangle: only with a key of their own
                }
                if (!it.cap.empty())
                    out.push_back(it);
                continue;
            }
            switch (h.act)
            {
            case Act::Confirm: out.push_back(face(Button::Cross, d, name, h.label)); break;
            case Act::Back: out.push_back(face(Button::Circle, d, name, h.label)); break;
            case Act::Square: out.push_back(face(Button::Square, d, name, h.label)); break;
            case Act::Triangle: out.push_back(face(Button::Triangle, d, name, h.label)); break;
            case Act::Close: out.push_back(pill(d, name(Button::Start, d), h.label)); break;
            case Act::Change: out.push_back(pill(d, "D-pad L/R", h.label)); break;
            case Act::Move: out.push_back(pill(d, "D-pad U/D", h.label)); break;
            case Act::Tab: out.push_back(pill(d, name(Button::L1, d) + " / " + name(Button::R1, d), h.label)); break;
            case Act::Switch: out.push_back(pill(d, name(Button::L1, d) + " / " + name(Button::R1, d), h.label)); break;
            case Act::Chip: out.push_back(pill(d, name(Button::L2, d) + " / " + name(Button::R2, d), h.label)); break;
            default: break;
            }
        }
        return out;
    }

    std::string plain(const std::vector<Item> &items)
    {
        std::string s;
        for (const Item &it : items)
        {
            if (!s.empty())
                s += "  ";
            s += it.cap;
            if (!it.cap.empty() && !it.label.empty())
                s += " ";
            s += it.label;
        }
        return s;
    }

    bool namesPcKey(const std::string &text)
    {
        static const char *const kWords[] = {"enter", "return", "esc", "escape", "backspace", "space", "spacebar", "shift", "ctrl",
                                             "alt", "delete", "del", "arrows", "arrow", "pgup", "pgdn", "pageup", "pagedown", "click",
                                             "left/right", "up/down", "wasd"};
        auto hit = [&](const std::string &w) {
            if (w.empty())
                return false;
            if (w == "Tab") // the key (a lower-case "tab" is a page's tab)
                return true;
            std::string l;
            for (char c : w)
                l += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            for (const char *k : kWords)
                if (l == k)
                    return true;
            return l.size() >= 2 && l.size() <= 3 && l[0] == 'f' && std::isdigit(static_cast<unsigned char>(l[1])) &&
                   (l.size() == 2 || std::isdigit(static_cast<unsigned char>(l[2])));
        };
        std::string word;
        for (size_t i = 0; i <= text.size(); ++i)
        {
            const char c = i < text.size() ? text[i] : ' ';
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '/')
                word += c;
            else
            {
                if (hit(word))
                    return true;
                word.clear();
            }
        }
        return false;
    }
}
