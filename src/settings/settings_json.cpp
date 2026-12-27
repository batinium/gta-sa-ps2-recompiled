// settings::writeJson (settings.h): the registry as JSON (sa.exe --dump-settings-json). One source: every key, label,
// help line, range and choice the F2 menu shows, with the values sa.ini holds.
#include "settings/settings.h"
#include "settings/settings_layout.h"

#include <cstdio>
#include <ostream>

namespace settings
{
    namespace
    {
        std::string quoted(const std::string &s)
        {
            std::string out = "\"";
            for (const unsigned char c : s)
            {
                switch (c)
                {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20)
                    {
                        char esc[8];
                        std::snprintf(esc, sizeof(esc), "\\u%04x", c);
                        out += esc;
                    }
                    else
                        out += static_cast<char>(c); // UTF-8 passes through
                }
            }
            return out + "\"";
        }

        const char *typeName(Type t)
        {
            switch (t)
            {
            case Type::Toggle: return "toggle";
            case Type::Choice: return "choice";
            case Type::Integer: return "integer";
            case Type::Key: return "key";
            case Type::Action: return "action";
            }
            return "toggle";
        }

        // the second places of a row in the menu: [{"category": ..., "sub": ...}]
        std::string alsoJson(const Spec &s)
        {
            const std::vector<layout::Place> places = layout::settingPlaces(s);
            std::string out = "[";
            for (size_t i = 1; i < places.size(); ++i)
                out += std::string(i > 1 ? ", " : "") + "{\"category\": " + quoted(places[i].cat) + ", \"sub\": " + quoted(places[i].sub) + "}";
            return out + "]";
        }
    }

    void writeJson(std::ostream &out, const std::vector<std::pair<std::string, std::string>> &header)
    {
        out << "{";
        for (const auto &[name, text] : header)
            out << quoted(name) << ": " << quoted(text) << ", ";
        out << "\"settings\": [";
        bool first = true;
        for (const Spec &s : all())
        {
            out << (first ? "\n" : ",\n");
            first = false;
            const bool locked = s.locked && s.locked();
            out << "{\"otherGame\": " << (s.inert ? "true" : "false") << ", ";
            out << "\"key\": " << quoted(s.key) << ", \"page\": " << quoted(s.page) << ", \"section\": " << quoted(s.section)
                << ", \"f2Category\": " << quoted(layout::placeOf(s).cat) << ", \"f2Sub\": " << quoted(layout::placeOf(s).sub) << ", \"f2Group\": " << quoted(layout::placeOf(s).group)
                << ", \"f2Label\": " << quoted(layout::placeOf(s).label) << ", \"f2Mapped\": " << (layout::placeOf(s).mapped ? "true" : "false")
                << ", \"f2Device\": " << quoted(layout::deviceTag(layout::deviceOf(layout::placeOf(s)))) << ", \"f2Also\": " << alsoJson(s)
                << ", \"label\": " << quoted(s.label) << ", \"help\": " << quoted(s.help) << ", \"type\": \"" << typeName(s.type)
                << "\", \"default\": " << s.defaultValue << ", \"legacyDefault\": " << s.legacyDefault << ", \"changedIn\": " << s.changedIn << ", \"value\": " << value(s.key) << ", \"min\": " << s.min
                << ", \"max\": " << s.max << ", \"format\": " << quoted(s.format) << ", \"apply\": \""
                << (s.apply == Apply::Live ? "live" : "restart") << "\", \"env\": " << quoted(s.env)
                << ", \"overridden\": " << (overridden(s.key) ? "true" : "false") << ", \"hidden\": " << (s.hidden ? "true" : "false") << ", \"transient\": " << (s.transient ? "true" : "false")
                << ", \"locked\": " << (locked ? "true" : "false") << ", \"lockedValue\": " << s.lockedValue
                << ", \"lockedNote\": " << quoted(s.lockedNote) << ", \"button\": " << quoted(s.button) << ", \"choices\": [";
            for (size_t i = 0; i < s.choices.size(); ++i)
                out << (i ? ", " : "") << "{\"label\": " << quoted(s.choices[i].label) << ", \"value\": " << s.choices[i].value << "}";
            out << "]}";
        }
        out << "\n]}\n";
    }
}
