// A small JSON reader / writer for the touch layout schema and the player's layout file (touch_layout.h): objects keep
// their key order, numbers are doubles. No dependencies, so the desktop check (tests/touch) builds it alone.
#pragma once

#include <string>
#include <vector>

namespace touch::json
{
    struct Member;

    struct Value
    {
        enum class Type
        {
            Null,
            Bool,
            Number,
            String,
            Array,
            Object,
        };
        Type type = Type::Null;
        bool b = false;
        double num = 0.0;
        std::string str;
        std::vector<Value> arr;
        std::vector<Member> obj;

        bool isNull() const { return type == Type::Null; }
        bool isNumber() const { return type == Type::Number; }
        bool isString() const { return type == Type::String; }
        bool isArray() const { return type == Type::Array; }
        bool isObject() const { return type == Type::Object; }
        // The member `key` of an object, or null.
        const Value *find(const std::string &key) const;
        double number(const std::string &key, double fallback) const;
        std::string string(const std::string &key, const std::string &fallback = "") const;
        bool boolean(const std::string &key, bool fallback) const;

        static Value makeNumber(double v);
        static Value makeString(std::string s);
        static Value makeBool(bool v);
        static Value makeArray();
        static Value makeObject();
        Value &set(const std::string &key, Value v); // object: replaces or appends
    };

    // One key of an object. Not a std::pair: libstdc++ needs a pair's types complete, and Value is not inside itself.
    struct Member
    {
        std::string first;
        Value second;
    };

    // False with `error` set ("line 3: expected ':'") on malformed text.
    bool parse(const std::string &text, Value &out, std::string &error);
    // Two-space indented, keys in their order.
    std::string write(const Value &v);
}
