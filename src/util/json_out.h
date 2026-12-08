// [sa] A tiny JSON writer for the device report (device.json, src/debug/device_info.h and the Vulkan RHI's table): objects,
// arrays, strings (escaped), numbers, booleans, hex ids; one element a line, indented, so a tester can read the file as it is.
// Header only, standard library only.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace sa_util
{
    class JsonOut
    {
    public:
        JsonOut() { m_first.push_back(true); }

        JsonOut &object(const char *key = nullptr) { return open(key, '{'); }
        JsonOut &array(const char *key = nullptr) { return open(key, '['); }
        JsonOut &end()
        {
            const char close = m_close.back();
            m_close.pop_back();
            const bool empty = m_first.back();
            m_first.pop_back();
            if (!empty)
                newline(m_first.size() - 1);
            m_out += close;
            return *this;
        }

        JsonOut &str(const char *key, const std::string &v) { return item(key).quoted(v); }
        JsonOut &str(const std::string &v) { return item(nullptr).quoted(v); }
        JsonOut &num(const char *key, double v)
        {
            char b[48];
            std::snprintf(b, sizeof(b), "%.6g", v);
            item(key);
            m_out += b;
            return *this;
        }
        JsonOut &i(const char *key, int64_t v)
        {
            item(key);
            m_out += std::to_string(v);
            return *this;
        }
        JsonOut &u(const char *key, uint64_t v)
        {
            item(key);
            m_out += std::to_string(v);
            return *this;
        }
        JsonOut &b(const char *key, bool v)
        {
            item(key);
            m_out += v ? "true" : "false";
            return *this;
        }
        // "0x5143" (an id people look up by its hex form), as a string
        JsonOut &hex(const char *key, uint64_t v, int digits = 4)
        {
            char b2[32];
            std::snprintf(b2, sizeof(b2), "0x%0*llX", digits, static_cast<unsigned long long>(v));
            return str(key, b2);
        }
        JsonOut &null(const char *key)
        {
            item(key);
            m_out += "null";
            return *this;
        }
        // a value that is JSON already (another JsonOut's text)
        JsonOut &raw(const char *key, const std::string &json)
        {
            item(key);
            m_out += json;
            return *this;
        }

        const std::string &text() const { return m_out; }

        static std::string escape(const std::string &s)
        {
            std::string o;
            for (unsigned char c : s)
            {
                switch (c)
                {
                case '"': o += "\\\""; break;
                case '\\': o += "\\\\"; break;
                case '\n': o += "\\n"; break;
                case '\r': o += "\\r"; break;
                case '\t': o += "\\t"; break;
                default:
                    if (c < 0x20)
                    {
                        char b[8];
                        std::snprintf(b, sizeof(b), "\\u%04x", c);
                        o += b;
                    }
                    else
                        o += static_cast<char>(c);
                }
            }
            return o;
        }

    private:
        JsonOut &open(const char *key, char c)
        {
            item(key);
            m_out += c;
            m_close.push_back(c == '{' ? '}' : ']');
            m_first.push_back(true);
            return *this;
        }
        JsonOut &item(const char *key)
        {
            if (!m_first.back())
                m_out += ',';
            if (!m_out.empty())
                newline(m_first.size() - 1);
            m_first.back() = false;
            if (key)
            {
                m_out += '"';
                m_out += escape(key);
                m_out += "\": ";
            }
            return *this;
        }
        JsonOut &quoted(const std::string &v)
        {
            m_out += '"';
            m_out += escape(v);
            m_out += '"';
            return *this;
        }
        void newline(size_t depth)
        {
            m_out += '\n';
            m_out.append(depth * 2, ' ');
        }

        std::string m_out;
        std::vector<bool> m_first;
        std::vector<char> m_close;
    };
}
