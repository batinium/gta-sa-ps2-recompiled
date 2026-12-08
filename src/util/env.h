// Environment switches: THE place that reads and parses an environment variable (docs/HELPERS.md).
// Do not write one more `const char *e = std::getenv(..); return !(e && e[0] == '0');` in a feature file: call one of
// these (tools/check_duplicates.py rule dup-env-helper fails on a new copy). Header-only standard C++: the game, the
// launcher and the headless tests include it (`#include "util/env.h"`). tests/env_switch checks every rule below.
//
// The rules differ on purpose; pick the one the switch has always had (an existing switch never changes its rule):
//   defaultOn(n)       on unless the value starts with '0' (SA_X=0 disables; unset, "" and anything else keep it on)
//   off(n)             the value starts with '0' (= !defaultOn)
//   nonZero(n)         set, not empty, and the first character is not '0' (default off; "1", "2", "yes" enable)
//   is1(n)             the value starts with '1' (default off; only SA_X=1 enables, "2" / "yes" do not)
//   flag(n, def)       not empty: first character != '0'; unset or "": def  (flag(n, true) == defaultOn,
//                      flag(n, false) == nonZero)
//   flagExact(n, def)  not empty: the whole value != "0" ("00" and "0x" are ON here); unset or "": def
//   opt / optExact     the same two rules, std::nullopt when unset or "" (the caller's fallback is a setting)
//   equalsAny(n, {..}) not empty: whether the value is one of the words (exact, case-sensitive); else nullopt
//   inList(n, item)    the value is a comma list ("a,b,c") that holds item exactly
//   isSet(n)           set at all, even to "" (PS2X_RHI_STATS= counts)
//   intOr / int64Or / ulongOr / intClamped   not empty: atoi / atoll / strtoul(10) (clamped to [lo, hi]); else def
//   doubleOr(n, def)   not empty: atof; else def        optInt / optDouble   the same, std::nullopt when unset or ""
//   firstIs(n, c)      set and the first character is c (is1 == firstIs(n, '1'); SA_WATER_NATIVE=2, SA_X=-1)
//   optSet(n)          set at all, even to "": the first character is not '0' ("" is on); unset: nullopt
// "Set at all, even to an empty value" rules: `if (e) g = e[0] != '0';` is optSet; `if (e) g = e[0] == '1' / atoi(e) /
// atof(e);` are isSet(n) plus is1(n) / intOr(n, 0) / doubleOr(n, 0.0), which give exactly that for a set value, ""
// included (atoi("") and atof("") are 0).
//   rawValue / nonEmpty / strOr / firstNonEmpty   the text itself (paths, names, file toggles)
#pragma once

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <string>

namespace sa_env
{
    // the value, or nullptr when unset (std::getenv)
    inline const char *rawValue(const char *name) { return std::getenv(name); }

    // the value when set and not empty, else nullptr
    inline const char *nonEmpty(const char *name)
    {
        const char *v = std::getenv(name);
        return v && *v ? v : nullptr;
    }

    // set at all (an empty value counts)
    inline bool isSet(const char *name) { return std::getenv(name) != nullptr; }

    // set and not empty
    inline bool isNonEmpty(const char *name) { return nonEmpty(name) != nullptr; }

    // the value as a string, def when unset (an empty value is returned as "")
    inline std::string strOr(const char *name, const std::string &def = std::string())
    {
        const char *v = std::getenv(name);
        return v ? std::string(v) : def;
    }

    // the first of the names whose value is not empty, else ""
    inline std::string firstNonEmpty(std::initializer_list<const char *> names)
    {
        for (const char *n : names)
            if (n)
                if (const char *v = nonEmpty(n))
                    return v;
        return {};
    }

    // not empty: the first character is not '0'; unset or "": nullopt
    inline std::optional<bool> opt(const char *name)
    {
        if (const char *v = nonEmpty(name))
            return v[0] != '0';
        return std::nullopt;
    }

    // not empty: the whole value is not "0"; unset or "": nullopt
    inline std::optional<bool> optExact(const char *name)
    {
        if (const char *v = nonEmpty(name))
            return std::strcmp(v, "0") != 0;
        return std::nullopt;
    }

    // set at all, even to "": the first character is not '0' ("" is on); unset: nullopt (the caller keeps its value)
    inline std::optional<bool> optSet(const char *name)
    {
        if (const char *v = std::getenv(name))
            return v[0] != '0';
        return std::nullopt;
    }

    // env switch with a default: first character '0' = off, anything else = on, unset or "" = def
    inline bool flag(const char *name, bool def) { return opt(name).value_or(def); }

    // env switch with a default, whole-value rule: exactly "0" = off, anything else = on, unset or "" = def
    inline bool flagExact(const char *name, bool def) { return optExact(name).value_or(def); }

    // default-on switch: SA_X=0 (any value starting with '0') disables
    inline bool defaultOn(const char *name) { return flag(name, true); }

    // the switch was set to 0 (any value starting with '0'); = !defaultOn(name)
    inline bool off(const char *name) { return !defaultOn(name); }

    // default-off switch: any non-empty value not starting with '0' enables
    inline bool nonZero(const char *name) { return flag(name, false); }

    // default-off switch: only a value starting with '1' enables
    inline bool is1(const char *name)
    {
        const char *v = std::getenv(name);
        return v && v[0] == '1';
    }

    // not empty: whether the value is exactly one of the words; unset or "": nullopt
    inline std::optional<bool> equalsAny(const char *name, std::initializer_list<const char *> words)
    {
        const char *v = nonEmpty(name);
        if (!v)
            return std::nullopt;
        for (const char *w : words)
            if (std::strcmp(v, w) == 0)
                return true;
        return false;
    }

    // the value is a comma list that holds item (",a,b," contains ",item,")
    inline bool inList(const char *name, const char *item)
    {
        const char *v = nonEmpty(name);
        if (!v)
            return false;
        const std::string s = std::string(",") + v + ",";
        return s.find(std::string(",") + item + ",") != std::string::npos;
    }

    // integer switch: not empty: std::atoi(value); unset or "": def
    inline int intOr(const char *name, int def)
    {
        const char *v = nonEmpty(name);
        return v ? std::atoi(v) : def;
    }

    // integer switch clamped to [lo, hi] when set; unset or "": def (returned as is, not clamped)
    inline int intClamped(const char *name, int def, int lo, int hi)
    {
        const char *v = nonEmpty(name);
        return v ? std::clamp(std::atoi(v), lo, hi) : def;
    }

    // 64-bit integer switch: not empty: std::atoll(value); unset or "": def
    inline long long int64Or(const char *name, long long def)
    {
        const char *v = nonEmpty(name);
        return v ? std::atoll(v) : def;
    }

    // integer switch: not empty: std::atoi(value); unset or "": nullopt (the caller keeps its value / clamps it itself)
    inline std::optional<int> optInt(const char *name)
    {
        if (const char *v = nonEmpty(name))
            return std::atoi(v);
        return std::nullopt;
    }

    // number switch: not empty: std::atof(value); unset or "": def
    inline double doubleOr(const char *name, double def)
    {
        const char *v = nonEmpty(name);
        return v ? std::atof(v) : def;
    }

    // number switch: not empty: std::atof(value); unset or "": nullopt
    inline std::optional<double> optDouble(const char *name)
    {
        if (const char *v = nonEmpty(name))
            return std::atof(v);
        return std::nullopt;
    }

    // the value is set and its first character is c (firstIs(n, '1') == is1(n))
    inline bool firstIs(const char *name, char c)
    {
        const char *v = std::getenv(name);
        return v && v[0] == c;
    }

    // unsigned switch: not empty: std::strtoul(value, 10); unset or "": def
    inline unsigned long ulongOr(const char *name, unsigned long def)
    {
        const char *v = nonEmpty(name);
        return v ? std::strtoul(v, nullptr, 10) : def;
    }
}
