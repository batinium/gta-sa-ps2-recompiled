// See touch_json.h.
#include "platform/touch/touch_json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace touch::json
{
    const Value *Value::find(const std::string &key) const
    {
        if (type != Type::Object)
            return nullptr;
        for (const auto &kv : obj)
            if (kv.first == key)
                return &kv.second;
        return nullptr;
    }

    double Value::number(const std::string &key, double fallback) const
    {
        const Value *v = find(key);
        return v && v->type == Type::Number ? v->num : fallback;
    }

    std::string Value::string(const std::string &key, const std::string &fallback) const
    {
        const Value *v = find(key);
        return v && v->type == Type::String ? v->str : fallback;
    }

    bool Value::boolean(const std::string &key, bool fallback) const
    {
        const Value *v = find(key);
        return v && v->type == Type::Bool ? v->b : fallback;
    }

    Value Value::makeNumber(double v)
    {
        Value r;
        r.type = Type::Number;
        r.num = v;
        return r;
    }
    Value Value::makeString(std::string s)
    {
        Value r;
        r.type = Type::String;
        r.str = std::move(s);
        return r;
    }
    Value Value::makeBool(bool v)
    {
        Value r;
        r.type = Type::Bool;
        r.b = v;
        return r;
    }
    Value Value::makeArray()
    {
        Value r;
        r.type = Type::Array;
        return r;
    }
    Value Value::makeObject()
    {
        Value r;
        r.type = Type::Object;
        return r;
    }

    Value &Value::set(const std::string &key, Value v)
    {
        type = Type::Object;
        for (auto &kv : obj)
            if (kv.first == key)
                return kv.second = std::move(v);
        obj.push_back({key, std::move(v)});
        return obj.back().second;
    }

    namespace
    {
        struct Parser
        {
            const std::string &s;
            size_t i = 0;
            std::string error;

            int line() const
            {
                int n = 1;
                for (size_t k = 0; k < i && k < s.size(); ++k)
                    n += s[k] == '\n';
                return n;
            }

            bool fail(const char *what)
            {
                if (error.empty())
                    error = "line " + std::to_string(line()) + ": " + what;
                return false;
            }

            void ws()
            {
                while (i < s.size())
                {
                    const char c = s[i];
                    if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
                        ++i;
                    else if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') // a // comment to the end of the line
                        while (i < s.size() && s[i] != '\n')
                            ++i;
                    else
                        break;
                }
            }

            bool literal(const char *word)
            {
                size_t k = 0;
                for (; word[k]; ++k)
                    if (i + k >= s.size() || s[i + k] != word[k])
                        return false;
                i += k;
                return true;
            }

            bool string(std::string &out)
            {
                if (s[i] != '"')
                    return fail("expected a string");
                ++i;
                while (i < s.size() && s[i] != '"')
                {
                    char c = s[i++];
                    if (c == '\\' && i < s.size())
                    {
                        const char e = s[i++];
                        switch (e)
                        {
                        case 'n': c = '\n'; break;
                        case 't': c = '\t'; break;
                        case 'r': c = '\r'; break;
                        case 'b': c = '\b'; break;
                        case 'f': c = '\f'; break;
                        case 'u':
                        {
                            if (i + 4 > s.size())
                                return fail("bad \\u escape");
                            const unsigned cp = static_cast<unsigned>(std::strtoul(s.substr(i, 4).c_str(), nullptr, 16));
                            i += 4;
                            if (cp < 0x80)
                                out += static_cast<char>(cp);
                            else if (cp < 0x800)
                            {
                                out += static_cast<char>(0xC0 | cp >> 6);
                                out += static_cast<char>(0x80 | (cp & 0x3F));
                            }
                            else
                            {
                                out += static_cast<char>(0xE0 | cp >> 12);
                                out += static_cast<char>(0x80 | (cp >> 6 & 0x3F));
                                out += static_cast<char>(0x80 | (cp & 0x3F));
                            }
                            continue;
                        }
                        default: c = e; break;
                        }
                    }
                    out += c;
                }
                if (i >= s.size())
                    return fail("unterminated string");
                ++i;
                return true;
            }

            bool value(Value &v, int depth)
            {
                if (depth > 64)
                    return fail("nested too deep");
                ws();
                if (i >= s.size())
                    return fail("unexpected end");
                const char c = s[i];
                if (c == '{')
                {
                    v.type = Value::Type::Object;
                    ++i;
                    ws();
                    if (i < s.size() && s[i] == '}')
                        return ++i, true;
                    for (;;)
                    {
                        ws();
                        std::string key;
                        if (i >= s.size() || !string(key))
                            return fail("expected a key");
                        ws();
                        if (i >= s.size() || s[i] != ':')
                            return fail("expected ':'");
                        ++i;
                        Value member;
                        if (!value(member, depth + 1))
                            return false;
                        v.obj.push_back({std::move(key), std::move(member)});
                        ws();
                        if (i < s.size() && s[i] == ',')
                        {
                            ++i;
                            continue;
                        }
                        if (i < s.size() && s[i] == '}')
                            return ++i, true;
                        return fail("expected ',' or '}'");
                    }
                }
                if (c == '[')
                {
                    v.type = Value::Type::Array;
                    ++i;
                    ws();
                    if (i < s.size() && s[i] == ']')
                        return ++i, true;
                    for (;;)
                    {
                        Value item;
                        if (!value(item, depth + 1))
                            return false;
                        v.arr.push_back(std::move(item));
                        ws();
                        if (i < s.size() && s[i] == ',')
                        {
                            ++i;
                            continue;
                        }
                        if (i < s.size() && s[i] == ']')
                            return ++i, true;
                        return fail("expected ',' or ']'");
                    }
                }
                if (c == '"')
                {
                    v.type = Value::Type::String;
                    return string(v.str);
                }
                if (literal("true"))
                    return v.type = Value::Type::Bool, v.b = true, true;
                if (literal("false"))
                    return v.type = Value::Type::Bool, v.b = false, true;
                if (literal("null"))
                    return v.type = Value::Type::Null, true;
                if (c == '-' || (c >= '0' && c <= '9'))
                {
                    const char *start = s.c_str() + i;
                    char *end = nullptr;
                    v.type = Value::Type::Number;
                    v.num = std::strtod(start, &end);
                    if (end == start)
                        return fail("bad number");
                    i += static_cast<size_t>(end - start);
                    return true;
                }
                return fail("unexpected character");
            }
        };

        void escape(std::string &out, const std::string &s)
        {
            out += '"';
            for (char c : s)
            {
                switch (c)
                {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\t': out += "\\t"; break;
                case '\r': out += "\\r"; break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20)
                    {
                        char b[8];
                        std::snprintf(b, sizeof b, "\\u%04x", c);
                        out += b;
                    }
                    else
                        out += c;
                }
            }
            out += '"';
        }

        void writeValue(std::string &out, const Value &v, int indent)
        {
            const std::string pad(static_cast<size_t>(indent) * 2, ' '), padIn(static_cast<size_t>(indent + 1) * 2, ' ');
            switch (v.type)
            {
            case Value::Type::Null: out += "null"; break;
            case Value::Type::Bool: out += v.b ? "true" : "false"; break;
            case Value::Type::Number:
            {
                char b[32];
                if (std::fabs(v.num - std::round(v.num)) < 1e-9 && std::fabs(v.num) < 1e15)
                    std::snprintf(b, sizeof b, "%.0f", v.num);
                else
                    std::snprintf(b, sizeof b, "%.4g", v.num);
                out += b;
                break;
            }
            case Value::Type::String: escape(out, v.str); break;
            case Value::Type::Array:
            {
                bool flat = true; // numbers and strings on one line
                for (const Value &e : v.arr)
                    flat = flat && (e.type == Value::Type::Number || e.type == Value::Type::String);
                out += '[';
                for (size_t k = 0; k < v.arr.size(); ++k)
                {
                    out += k ? (flat ? ", " : ",\n") : (flat ? "" : "\n");
                    if (!flat)
                        out += padIn;
                    writeValue(out, v.arr[k], indent + 1);
                }
                if (!flat && !v.arr.empty())
                    out += "\n" + pad;
                out += ']';
                break;
            }
            case Value::Type::Object:
            {
                out += '{';
                for (size_t k = 0; k < v.obj.size(); ++k)
                {
                    out += k ? ",\n" : "\n";
                    out += padIn;
                    escape(out, v.obj[k].first);
                    out += ": ";
                    writeValue(out, v.obj[k].second, indent + 1);
                }
                if (!v.obj.empty())
                    out += "\n" + pad;
                out += '}';
                break;
            }
            }
        }
    }

    bool parse(const std::string &text, Value &out, std::string &error)
    {
        Parser p{text};
        out = Value{};
        if (!p.value(out, 0))
        {
            error = p.error;
            return false;
        }
        p.ws();
        if (p.i != text.size())
        {
            p.fail("text after the value");
            error = p.error;
            return false;
        }
        return true;
    }

    std::string write(const Value &v)
    {
        std::string out;
        writeValue(out, v, 0);
        out += '\n';
        return out;
    }
}
