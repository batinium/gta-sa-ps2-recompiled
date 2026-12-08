// [sa] See sa_modsettings.h.
#include "game/sa_modsettings.h"

#include "platform/touch/touch_json.h"
#include "util/kv.h"
#include "util/str.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace gtasa::modsettings
{
    using sa_util::lower;
    using sa_util::trim;

    namespace
    {
        bool validKey(const std::string &k)
        {
            return !k.empty() && k.size() <= 40 && std::all_of(k.begin(), k.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-'; });
        }
        bool parseNumber(const std::string &s, double &out)
        {
            const std::string t = trim(s);
            if (t.empty())
                return false;
            char *end = nullptr;
            out = std::strtod(t.c_str(), &end);
            return end && *end == '\0' && std::isfinite(out);
        }
        std::vector<std::string> splitOptions(const std::string &s)
        {
            std::vector<std::string> v;
            size_t at = 0;
            while (at <= s.size())
            {
                const size_t comma = s.find_first_of(",|", at);
                const std::string one = trim(s.substr(at, comma == std::string::npos ? std::string::npos : comma - at));
                if (!one.empty())
                    v.push_back(one);
                if (comma == std::string::npos)
                    break;
                at = comma + 1;
            }
            return v;
        }
        bool boolText(const std::string &raw, bool &out)
        {
            const std::string l = lower(trim(raw));
            if (l == "1" || l == "true" || l == "yes" || l == "on")
                return out = true, true;
            if (l == "0" || l == "false" || l == "no" || l == "off")
                return out = false, true;
            return false;
        }
        // fills the rest of a definition once its fields are in
        void completeDef(Def &d, const std::string &rawDefault, bool haveDefault, KeyCanon canon, std::vector<std::string> &problems)
        {
            if (d.label.empty())
                d.label = d.key;
            if (d.type == Type::Number)
            {
                if (d.max < d.min)
                    std::swap(d.min, d.max);
                if (d.step <= 0.0)
                    d.step = 1.0;
            }
            if (d.type == Type::Choice && d.options.empty())
            {
                problems.push_back(d.key + ": a choice needs options");
                d.options.push_back("default");
            }
            d.def.clear();
            Def probe = d;
            probe.def = "";
            bool ok = true;
            if (haveDefault)
                d.def = normalize(probe, rawDefault, canon, &ok);
            else
                d.def = normalize(probe, d.type == Type::Number ? numberText(d.min, d.step) : d.type == Type::Choice ? d.options[0] : "", canon, nullptr);
            if (haveDefault && !ok)
                problems.push_back(d.key + ": the default '" + rawDefault + "' does not fit its type; using " + d.def);
        }
    }

    const char *settingTypeName(Type t)
    {
        static const char *const kNames[] = {"toggle", "number", "choice", "key"};
        const size_t i = static_cast<size_t>(t);
        return i < 4 ? kNames[i] : kNames[0];
    }
    static bool typeOf(const std::string &s, Type &t)
    {
        const std::string l = lower(trim(s));
        if (l.empty() || l == "toggle" || l == "bool" || l == "boolean" || l == "switch")
            return t = Type::Toggle, true;
        if (l == "number" || l == "range" || l == "int" || l == "float" || l == "slider")
            return t = Type::Number, true;
        if (l == "choice" || l == "select" || l == "enum" || l == "list")
            return t = Type::Choice, true;
        if (l == "key" || l == "keybind" || l == "hotkey")
            return t = Type::Key, true;
        return false;
    }

    std::string numberText(double v, double step)
    {
        char b[48];
        const bool whole = std::fabs(step - std::round(step)) < 1e-9;
        if (whole)
            std::snprintf(b, sizeof b, "%.0f", std::round(v));
        else
        {
            std::snprintf(b, sizeof b, "%.4f", v);
            std::string s = b;
            while (s.size() > 1 && s.back() == '0')
                s.pop_back();
            if (!s.empty() && s.back() == '.')
                s.pop_back();
            return s;
        }
        return b;
    }

    std::string normalize(const Def &d, const std::string &raw, KeyCanon canon, bool *ok)
    {
        if (ok)
            *ok = true;
        const auto bad = [&](const std::string &fallback) {
            if (ok)
                *ok = false;
            return d.def.empty() ? fallback : d.def; // no default yet (this IS the default being made): the type's own
        };
        switch (d.type)
        {
        case Type::Toggle:
        {
            bool b = false;
            if (!boolText(raw, b))
                return bad("0");
            return b ? "1" : "0";
        }
        case Type::Number:
        {
            double v = 0.0;
            if (!parseNumber(raw, v))
                return bad(numberText(d.min, d.step));
            v = std::clamp(v, d.min, d.max);
            if (d.step > 0.0)
                v = std::min(d.max, d.min + std::round((v - d.min) / d.step) * d.step);
            return numberText(v, d.step);
        }
        case Type::Choice:
        {
            const std::string t = trim(raw);
            for (const std::string &o : d.options)
                if (lower(o) == lower(t))
                    return o;
            return bad(d.options.empty() ? std::string() : d.options[0]);
        }
        case Type::Key:
        {
            const std::string t = trim(raw);
            if (t.empty() || lower(t) == "none")
                return "";
            if (!canon)
                return t;
            const std::string c = canon(t);
            return c.empty() ? bad("") : c;
        }
        }
        return d.def;
    }

    bool makeDef(Def &d, const std::string &type, const std::string &def, const std::string &options, KeyCanon canon, std::string &why)
    {
        if (!validKey(d.key))
        {
            why = "a setting's key is letters, digits, _ or - (up to 40)";
            return false;
        }
        if (!typeOf(type, d.type))
        {
            why = d.key + ": unknown type '" + type + "' (toggle, number, choice, key)";
            return false;
        }
        d.options = splitOptions(options);
        std::vector<std::string> problems;
        completeDef(d, def, !trim(def).empty(), canon, problems);
        why = problems.empty() ? "" : problems[0];
        return true;
    }

    void mergeDefs(std::vector<Def> &base, const std::vector<Def> &later)
    {
        for (const Def &d : later)
        {
            const auto it = std::find_if(base.begin(), base.end(), [&](const Def &b) { return lower(b.key) == lower(d.key); });
            if (it == base.end())
                base.push_back(d);
            else
                *it = d;
        }
    }

    Parsed fromIniText(const std::string &modIni, KeyCanon canon)
    {
        Parsed out;
        struct Raw
        {
            Def d;
            std::string type, def, options;
            bool haveDef = false;
        };
        std::vector<Raw> raws;
        bool inSection = false;
        size_t at = 0;
        while (at <= modIni.size())
        {
            const size_t nl = modIni.find('\n', at);
            std::string line = trim(modIni.substr(at, nl == std::string::npos ? std::string::npos : nl - at));
            at = nl == std::string::npos ? modIni.size() + 1 : nl + 1;
            if (line.empty() || line[0] == ';' || line[0] == '#')
                continue;
            if (line.front() == '[' && line.back() == ']')
            {
                inSection = lower(trim(line.substr(1, line.size() - 2))) == "settings";
                continue;
            }
            if (!inSection)
                continue;
            std::string k, v;
            if (!sa_util::splitLine(line, k, v))
                continue;
            const size_t dot = k.find('.');
            if (dot == std::string::npos)
            {
                out.problems.push_back("[settings] line '" + k + "': write <key>.<field> = value");
                continue;
            }
            const std::string key = k.substr(0, dot), field = lower(k.substr(dot + 1));
            auto it = std::find_if(raws.begin(), raws.end(), [&](const Raw &r) { return lower(r.d.key) == lower(key); });
            if (it == raws.end())
            {
                raws.push_back({});
                raws.back().d.key = key;
                it = raws.end() - 1;
            }
            Raw &r = *it;
            double n = 0.0;
            if (field == "label")
                r.d.label = v;
            else if (field == "type")
                r.type = v;
            else if (field == "default")
                r.def = v, r.haveDef = true;
            else if (field == "help")
                r.d.help = v;
            else if (field == "options")
                r.options = v;
            else if (field == "file")
                r.d.file = v;
            else if (field == "ini_key" || field == "key")
                r.d.iniKey = v;
            else if ((field == "min" || field == "max" || field == "step") && parseNumber(v, n))
                (field == "min" ? r.d.min : field == "max" ? r.d.max : r.d.step) = n;
            else
                out.problems.push_back(key + ": unknown field '" + field + "'");
        }
        for (Raw &r : raws)
        {
            std::string why;
            if (!validKey(r.d.key) || !typeOf(r.type, r.d.type))
            {
                out.problems.push_back(r.d.key + (validKey(r.d.key) ? ": unknown type '" + r.type + "' (toggle, number, choice, key)" : ": a key is letters, digits, _ or -"));
                continue;
            }
            r.d.options = splitOptions(r.options);
            if (r.d.mapped() && !safeRelative(r.d.file))
            {
                out.problems.push_back(r.d.key + ": file must be a path below the mod's folder");
                r.d.file.clear();
            }
            completeDef(r.d, r.def, r.haveDef, canon, out.problems);
            out.defs.push_back(r.d);
        }
        return out;
    }

    Parsed fromJsonText(const std::string &json, KeyCanon canon)
    {
        Parsed out;
        touch::json::Value root;
        std::string err;
        if (!touch::json::parse(json, root, err))
        {
            out.problems.push_back("settings.json: " + err);
            return out;
        }
        const touch::json::Value *list = root.isArray() ? &root : root.find("settings");
        if (!list || !list->isArray())
        {
            out.problems.push_back("settings.json: expected {\"settings\": [ ... ]}");
            return out;
        }
        for (const touch::json::Value &e : list->arr)
        {
            if (!e.isObject())
                continue;
            Def d;
            d.key = e.string("key");
            d.label = e.string("label");
            d.help = e.string("help");
            d.file = e.string("file");
            d.iniKey = e.string("ini_key", e.string("iniKey"));
            d.min = e.number("min", 0.0);
            d.max = e.number("max", 100.0);
            d.step = e.number("step", 1.0);
            std::string options, def;
            if (const touch::json::Value *o = e.find("options"); o && o->isArray())
                for (const touch::json::Value &x : o->arr)
                    options += (options.empty() ? "" : ",") + (x.isString() ? x.str : x.isNumber() ? numberText(x.num, 0.0001) : std::string());
            bool haveDef = false;
            if (const touch::json::Value *dv = e.find("default"))
            {
                haveDef = true;
                def = dv->isString() ? dv->str : dv->isNumber() ? numberText(dv->num, 0.0001) : dv->type == touch::json::Value::Type::Bool ? (dv->b ? "1" : "0") : "";
            }
            if (!validKey(d.key) || !typeOf(e.string("type"), d.type))
            {
                out.problems.push_back((d.key.empty() ? std::string("a setting") : d.key) + ": needs a key (letters, digits, _ or -) and a known type (toggle, number, choice, key)");
                continue;
            }
            d.options = splitOptions(options);
            if (d.mapped() && !safeRelative(d.file))
            {
                out.problems.push_back(d.key + ": file must be a path below the mod's folder");
                d.file.clear();
            }
            completeDef(d, def, haveDef, canon, out.problems);
            out.defs.push_back(std::move(d));
        }
        return out;
    }

    std::string stepped(const Def &d, const std::string &cur, int dir)
    {
        switch (d.type)
        {
        case Type::Toggle: return cur == "1" ? "0" : "1";
        case Type::Number:
        {
            double v = 0.0;
            parseNumber(cur, v);
            return numberText(std::clamp(v + d.step * (dir < 0 ? -1.0 : 1.0), d.min, d.max), d.step);
        }
        case Type::Choice:
        {
            if (d.options.empty())
                return cur;
            size_t i = 0;
            for (size_t k = 0; k < d.options.size(); ++k)
                if (lower(d.options[k]) == lower(cur))
                    i = k;
            const size_t n = d.options.size();
            return d.options[(i + (dir < 0 ? n - 1 : 1)) % n];
        }
        case Type::Key: return cur;
        }
        return cur;
    }

    std::string displayText(const Def &d, const std::string &value)
    {
        switch (d.type)
        {
        case Type::Toggle: return value == "1" ? "on" : "off";
        case Type::Key: return value.empty() ? "none" : value;
        default: return value;
        }
    }

    std::string valueIn(const std::string &text, const std::string &key, bool *found)
    {
        if (found)
            *found = false;
        std::string value;
        size_t at = 0;
        while (at <= text.size())
        {
            const size_t nl = text.find('\n', at);
            const std::string line = trim(text.substr(at, nl == std::string::npos ? std::string::npos : nl - at));
            at = nl == std::string::npos ? text.size() + 1 : nl + 1;
            std::string k, v;
            if (!line.empty() && line[0] != ';' && line[0] != '#' && line[0] != '[' && sa_util::splitLine(line, k, v) && lower(k) == lower(key))
            {
                value = v;
                if (found)
                    *found = true;
            }
        }
        return value;
    }

    std::string withValue(const std::string &text, const std::string &key, const std::string &value)
    {
        std::string base = text;
        if (base.empty())
            base = "; this mod's settings, written by the game (F5 > Mods > the mod > Settings). One key=value per line.\n";
        return iniWith(base, key, value);
    }

    bool splitIniKey(const std::string &iniKey, std::string &section, std::string &key)
    {
        const size_t c = iniKey.find(':');
        section = c == std::string::npos ? "" : trim(iniKey.substr(0, c));
        key = trim(c == std::string::npos ? iniKey : iniKey.substr(c + 1));
        return !key.empty();
    }

    namespace
    {
        struct Line
        {
            size_t begin, end, next; // [begin, end) the text without the line end, next: the start of the following line
        };
        std::vector<Line> iniLines(const std::string &t)
        {
            std::vector<Line> v;
            size_t at = 0;
            while (at < t.size())
            {
                const size_t nl = t.find('\n', at);
                const size_t next = nl == std::string::npos ? t.size() : nl + 1;
                size_t end = nl == std::string::npos ? t.size() : nl;
                if (end > at && t[end - 1] == '\r')
                    --end;
                v.push_back({at, end, next});
                at = next;
            }
            return v;
        }
    }

    bool iniRead(const std::string &text, const std::string &iniKey, std::string &out)
    {
        std::string wantSec, wantKey;
        if (!splitIniKey(iniKey, wantSec, wantKey))
            return false;
        std::string section;
        bool found = false;
        for (const Line &l : iniLines(text))
        {
            const std::string line = trim(text.substr(l.begin, l.end - l.begin));
            if (line.empty() || line[0] == ';' || line[0] == '#')
                continue;
            if (line.front() == '[' && line.back() == ']')
            {
                section = lower(trim(line.substr(1, line.size() - 2)));
                continue;
            }
            std::string k, v;
            if (section == lower(wantSec) && sa_util::splitLine(line, k, v) && lower(k) == lower(wantKey))
            {
                out = v, found = true; // the last one wins, as an ini reader does
            }
        }
        return found;
    }

    std::string iniWith(const std::string &text, const std::string &iniKey, const std::string &value)
    {
        std::string wantSec, wantKey;
        if (!splitIniKey(iniKey, wantSec, wantKey))
            return text;
        const std::string eol = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
        std::string section;
        size_t lastInSection = std::string::npos; // the end (next) of the last line of the wanted section, to append there
        size_t sectionStart = std::string::npos;  // the line where the wanted section's header stands (next)
        const std::vector<Line> lines = iniLines(text);
        long replaceAt = -1;
        for (size_t i = 0; i < lines.size(); ++i)
        {
            const Line &l = lines[i];
            const std::string line = trim(text.substr(l.begin, l.end - l.begin));
            if (!line.empty() && line.front() == '[' && line.back() == ']')
            {
                section = lower(trim(line.substr(1, line.size() - 2)));
                if (section == lower(wantSec) && sectionStart == std::string::npos)
                    sectionStart = l.next, lastInSection = l.next;
                continue;
            }
            if (section != lower(wantSec))
                continue;
            if (!line.empty())
                lastInSection = l.next;
            std::string k, v;
            if (!line.empty() && line[0] != ';' && line[0] != '#' && sa_util::splitLine(line, k, v) && lower(k) == lower(wantKey))
                replaceAt = static_cast<long>(i);
        }
        if (replaceAt >= 0)
        {
            const Line &l = lines[static_cast<size_t>(replaceAt)];
            const std::string raw = text.substr(l.begin, l.end - l.begin);
            const size_t eq = raw.find('=');
            size_t vstart = eq + 1;
            while (vstart < raw.size() && (raw[vstart] == ' ' || raw[vstart] == '\t'))
                ++vstart;
            return text.substr(0, l.begin) + raw.substr(0, vstart) + value + text.substr(l.end);
        }
        const std::string add = wantKey + "=" + value + eol;
        if (wantSec.empty())
        {
            // a key outside any section goes before the first section header
            for (const Line &l : lines)
            {
                const std::string line = trim(text.substr(l.begin, l.end - l.begin));
                if (!line.empty() && line.front() == '[')
                    return text.substr(0, l.begin) + add + text.substr(l.begin);
            }
            return text + (text.empty() || text.back() == '\n' ? "" : eol) + add;
        }
        if (sectionStart != std::string::npos)
        {
            std::string pre = text.substr(0, lastInSection);
            if (!pre.empty() && pre.back() != '\n')
                pre += eol;
            return pre + add + text.substr(lastInSection);
        }
        return text + (text.empty() || text.back() == '\n' ? "" : eol) + (text.empty() ? "" : eol) + "[" + wantSec + "]" + eol + add;
    }

    bool safeRelative(const std::string &rel)
    {
        if (rel.empty() || rel[0] == '/' || rel[0] == '\\' || (rel.size() > 1 && rel[1] == ':'))
            return false;
        size_t at = 0;
        while (at <= rel.size())
        {
            const size_t sep = rel.find_first_of("/\\", at);
            if (rel.substr(at, sep == std::string::npos ? std::string::npos : sep - at) == "..")
                return false;
            if (sep == std::string::npos)
                break;
            at = sep + 1;
        }
        return true;
    }
}
