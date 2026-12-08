// Desktop check for src/util/env.h: every rule against the open-coded parser it replaced (2026-11-28 stage 1 of the
// duplicate cleanup), for unset, "" and a set of awkward values. Driven by tools/env_switch_check.py; exit 0 = all equal.
#include "util/env.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>

static int g_fail = 0, g_checks = 0;

static void check(bool ok, const char *rule, const char *value, int line)
{
    ++g_checks;
    if (!ok)
    {
        std::fprintf(stderr, "FAIL line %d: %s with %s%s%s\n", line, rule, value ? "\"" : "", value ? value : "unset", value ? "\"" : "");
        ++g_fail;
    }
}
#define CHECK(rule, expr) check((expr), rule, v, __LINE__)

static void setCheckVar(const char *v)
{
#if defined(_WIN32)
    _putenv_s("SA_ENVCHECK", v ? v : "");
#else
    if (v)
        setenv("SA_ENVCHECK", v, 1);
    else
        unsetenv("SA_ENVCHECK");
#endif
}

int main()
{
    const char *values[] = {nullptr, "", "0", "1", "2", "00", "0x", "01", "10", "false", "off", "no", " 0", "0 ", "legacy",
                            "ps2", "stick", "yes", "-1", "42", "abc", "a,b", "x,item,y", "item", "4294967296", "1e3", "-", "-1.5", "2.5", "0.004", "3"};
    const char *n = "SA_ENVCHECK";
    for (const char *v : values)
    {
#if defined(_WIN32)
        if (v && !*v)
            continue; // Windows cannot hold an empty variable: "" unsets it
#endif
        setCheckVar(v);
        const char *e = std::getenv(n);
        // the open-coded forms the migration replaced, one per rule
        CHECK("defaultOn", sa_env::defaultOn(n) == !(e && e[0] == '0'));
        CHECK("off", sa_env::off(n) == (e && e[0] == '0'));
        CHECK("nonZero", sa_env::nonZero(n) == (e && e[0] && e[0] != '0'));
        CHECK("nonZero (*e form)", sa_env::nonZero(n) == (e && *e && *e != '0'));
        CHECK("is1", sa_env::is1(n) == (e && e[0] == '1'));
        for (bool fb : {false, true})
        {
            CHECK("flag", sa_env::flag(n, fb) == (e && *e ? e[0] != '0' : fb));
            CHECK("flagExact", sa_env::flagExact(n, fb) == (e && *e ? std::strcmp(e, "0") != 0 : fb));
        }
        CHECK("flagExact string form", sa_env::flagExact(n, false) == (e && *e && std::string(e) != "0"));
        CHECK("opt", sa_env::opt(n).has_value() == (e && *e) && (!(e && *e) || *sa_env::opt(n) == (e[0] != '0')));
        CHECK("optExact", sa_env::optExact(n).has_value() == (e && *e) &&
                              (!(e && *e) || *sa_env::optExact(n) == (std::strcmp(e, "0") != 0)));
        {
            const bool old = (e && *e) ? (std::strcmp(e, "legacy") == 0 || std::strcmp(e, "ps2") == 0 || std::strcmp(e, "1") == 0) : false;
            const auto now = sa_env::equalsAny(n, {"legacy", "ps2", "1"});
            CHECK("equalsAny", now.has_value() == (e && *e) && now.value_or(false) == old);
        }
        {
            bool old = false;
            if (e && *e)
            {
                const std::string s = std::string(",") + e + ",";
                old = s.find(std::string(",") + "item" + ",") != std::string::npos;
            }
            CHECK("inList", sa_env::inList(n, "item") == old);
        }
        CHECK("isSet", sa_env::isSet(n) == (e != nullptr));
        CHECK("isNonEmpty", sa_env::isNonEmpty(n) == (e && *e));
        CHECK("intOr", sa_env::intOr(n, 7) == (e && *e ? std::atoi(e) : 7));
        CHECK("intClamped", sa_env::intClamped(n, 500, 10, 200) == (e && *e ? std::max(10, std::min(200, std::atoi(e))) : 500));
        CHECK("int64Or", sa_env::int64Or(n, 5 * 1024) == (e && *e ? std::atoll(e) : 5 * 1024));
        CHECK("ulongOr", sa_env::ulongOr(n, 11000u) == (e && *e ? std::strtoul(e, nullptr, 10) : 11000u));
        CHECK("optInt", sa_env::optInt(n).has_value() == (e && *e) && (!(e && *e) || *sa_env::optInt(n) == std::atoi(e)));
        CHECK("doubleOr", sa_env::doubleOr(n, 0.004) == (e && *e ? std::atof(e) : 0.004));
        CHECK("optDouble", sa_env::optDouble(n).has_value() == (e && *e) && (!(e && *e) || *sa_env::optDouble(n) == std::atof(e)));
        for (char c : {'0', '1', '2', '-'})
            CHECK("firstIs", sa_env::firstIs(n, c) == (e && e[0] == c));
        CHECK("firstIs '1' == is1", sa_env::firstIs(n, '1') == sa_env::is1(n));
        // stage 1b: "set at all, even to an empty value" forms (`if (e) g = e[0] != '0' / atoi(e) / atof(e)`) == isSet + the rule
        CHECK("isSet + defaultOn", (sa_env::isSet(n) ? std::optional<bool>(sa_env::defaultOn(n)) : std::nullopt) ==
                                       (e ? std::optional<bool>(e[0] != '0') : std::nullopt));
        CHECK("optSet", sa_env::optSet(n) == (e ? std::optional<bool>(e[0] != '0') : std::nullopt));
        CHECK("isSet + is1", (sa_env::isSet(n) ? std::optional<bool>(sa_env::is1(n)) : std::nullopt) ==
                                 (e ? std::optional<bool>(e[0] == '1') : std::nullopt));
        CHECK("isSet + intOr", (sa_env::isSet(n) ? sa_env::intOr(n, 0) : 50) == (e ? std::atoi(e) : 50));
        CHECK("isSet + doubleOr", (sa_env::isSet(n) ? sa_env::doubleOr(n, 0.0) : 0.004) == (e ? std::atof(e) : 0.004));
        CHECK("isSet + int64Or", (sa_env::isSet(n) ? sa_env::int64Or(n, 0) : 7) == (e ? std::atoll(e) : 7));
        // stage 1b: more open-coded forms, each against the rule it became
        CHECK("!e || e[0] != '0'", sa_env::defaultOn(n) == (!e || e[0] != '0'));
        CHECK("!e || e[0] != '1'", !sa_env::is1(n) == (!e || e[0] != '1'));
        CHECK("exact 0 (e[1] form)", sa_env::flagExact(n, true) == !(e && e[0] == '0' && e[1] == '\0'));
        CHECK("exact 0 (strcmp == 0 form)", !sa_env::flagExact(n, true) == (e && *e && std::strcmp(e, "0") == 0));
        CHECK("e && e[0] (non-empty)", sa_env::isNonEmpty(n) == (e && e[0]));
        CHECK("e && atoi(e) > 0", (sa_env::intOr(n, 0) > 0) == (e && std::atoi(e) > 0));
        CHECK("e && atof(e) > 1", (sa_env::doubleOr(n, 0.0) > 1.0) == (e && std::atof(e) > 1.0));
        CHECK("e && atof(e) > 0", (sa_env::doubleOr(n, 0.0) > 0.0) == (e && std::atof(e) > 0));
        CHECK("e && atoll(e) > 0", (sa_env::int64Or(n, 0) > 0) == (e && std::atoll(e) > 0));
        CHECK("e && *e == '0'", sa_env::off(n) == (e && *e == '0'));
        CHECK("legacy word", sa_env::equalsAny(n, {"legacy"}).value_or(false) == (e && !std::strcmp(e, "legacy")));
        CHECK("strOr", sa_env::strOr(n) == (e ? std::string(e) : std::string()));
        CHECK("rawValue", sa_env::rawValue(n) == e);
        CHECK("nonEmpty", sa_env::nonEmpty(n) == (e && *e ? e : nullptr));
        CHECK("firstNonEmpty", sa_env::firstNonEmpty({"SA_ENVCHECK_UNSET_A", n}) == (e && *e ? std::string(e) : std::string()));
    }
    std::printf("env_switch_check: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
