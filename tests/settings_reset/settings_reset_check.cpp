// Exercise shared registry writes and resets without a game or a player's settings file.
#include "settings/settings.h"

#include <cstdio>
#include <filesystem>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    const std::filesystem::path ini = argv[1];
    const bool enabled = std::string(argv[2]) == "enabled";
    std::vector<int> events;
    settings::Spec row;
    row.key = "test.bound";
    row.onChange = [&](int v) { events.push_back(v); };
    settings::add(row);
    row = {};
    row.key = "test.plain";
    row.defaultValue = 1;
    settings::add(row);
    row = {};
    row.key = "test.override";
    row.env = "PS2X_RESET_TEST_OVERRIDE";
    settings::add(row);
    row = {};
    row.key = "test.invalid";
    row.defaultValue = 2; // not a valid toggle value: set() must refuse it
    settings::add(row);

    settings::setResetHandler("test.bound", [&] { events.push_back(10 + settings::value("test.bound")); });
    int unexpected = 0;
    for (const char *key : {"test.override", "test.invalid", "test.missing"})
        settings::setResetHandler(key, [&] { ++unexpected; });
    settings::keepFile();
    settings::load(ini);

    // Reset must clear an external override even if the registry already holds its default.
    settings::reset("test.bound");
    CHECK((events == (enabled ? std::vector<int>{10} : std::vector<int>{})));
    events.clear();

    CHECK(settings::set("test.bound", 1));
    settings::reset("test.bound");
    CHECK(settings::value("test.bound") == 0);
    CHECK((events == (enabled ? std::vector<int>{1, 0, 10} : std::vector<int>{1, 0})));
    events.clear();

    CHECK(settings::set("test.plain", 0));
    settings::reset("test.plain");
    CHECK(settings::value("test.plain") == 1);
    CHECK(settings::overridden("test.override"));
    settings::reset("test.override");
    settings::reset("test.invalid");
    settings::reset("test.missing");
    CHECK(unexpected == 0);
    int derived = 0;
    settings::Spec choice;
    choice.key = "test.derived";
    choice.type = settings::Type::Key;
    choice.optional = true;
    choice.derived = [&] { return derived; };
    choice.onChange = [&](int v) { derived = v; events.push_back(v); };
    settings::add(choice);
    settings::Spec unrelated = choice;
    unrelated.key = "test.unrelated";
    unrelated.onChange = [&](int) { ++unexpected; };
    settings::add(unrelated);

    CHECK(settings::set(choice.key, 0));
    CHECK(events.empty());

    settings::setWriteOnEqual(choice.key);
    CHECK(settings::set(choice.key, 0));
    CHECK(settings::set(choice.key, 18));
    CHECK(settings::set(choice.key, 18));
    CHECK(!settings::set(choice.key, 512));
    CHECK((events == std::vector<int>{0, 18, 18}));
    CHECK(settings::set(unrelated.key, 18));
    CHECK(unexpected == 0);

    settings::setWriteOnEqual(choice.key, false);
    CHECK(settings::set(choice.key, 18));
    CHECK(settings::set(choice.key, 2));
    CHECK((events == std::vector<int>{0, 18, 18, 2}));
    events.clear();

    settings::setWriteOnEqual(choice.key);
    settings::add(choice); // registering the key again begins a new row lifetime
    CHECK(settings::set(choice.key, 2));
    CHECK(events.empty());

    settings::setWriteOnEqual("test.bound");
    CHECK(settings::set("test.bound", 0));
    CHECK(events.empty());
    CHECK(!std::filesystem::exists(ini));
    return failures ? 1 : 0;
}
