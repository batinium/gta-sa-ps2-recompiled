// Stand-ins for the device, renderer and windows. Use the production navigation and artwork.
#include "core/input/desktop_keys.h"
#include "core/input/prompt_textures.h"
#include "ui/port_pages.h"
#include "ui/port_display.h"

#include <cassert>
#include <cstdio>
#include <map>
#include <set>

namespace
{
    bool settingsOpen, overlayOnScreen, locked;
    int closedCount, pressed, uploads, publications;
    std::map<uint64_t, std::vector<uint32_t>> textures;
    std::shared_ptr<const GSHwTexReplaceTable> replacements;
}

namespace ps2control
{
    // dup-ok: injected input for the mapper without a live runtime.
    bool keyDown(int key) { return pressed == key; }
    bool gameInputBlocked() { return locked; }
}
namespace platform
{
    // dup-ok: stable test labels independent of keyboard layout.
    const char *keyName(int key, bool)
    {
        static std::string label;
        label = std::to_string(key);
        return label.c_str();
    }
}
namespace ps2perf
{
    bool overlayOn() { return overlayOnScreen; }
    void setOverlay(bool on) { overlayOnScreen = on; }
}
namespace ui
{
    // dup-ok: headless stand-ins for the three settings window calls.
    void openSettingsMenu(const std::string &) { settingsOpen = true; }
    void closeSettingsMenu() { settingsOpen = false; }
    bool settingsMenuOpen() { return settingsOpen; }
    // dup-ok: count overlay releases without a window.
    namespace overlay { void closed() { ++closedCount; } }
    namespace tabmenu
    {
        // dup-ok: stand-ins for the two globals normally supplied by the ImGui tab menu.
        unified::Nav &nav() { static unified::Nav nav; return nav; }
        void closed() { nav().close(); }
    }
}

void gsHwSetTextureReplacements(std::shared_ptr<const GSHwTexReplaceTable> table)
{
    ++publications;
    replacements = std::move(table);
}

void gsHwRegisterHostTexture(uint64_t key, uint32_t width, uint32_t height, std::shared_ptr<const std::vector<uint32_t>> pixels)
{
    ++uploads;
    assert(width == 64 && height == 64 && pixels->size() == 4096);
    unsigned drawn = 0;
    for (auto p : *pixels)
    {
        assert((p >> 24) <= 128);
        drawn += !!(p >> 24);
    }
    assert(drawn > 20);
    if (textures.count(key))
        assert(textures.at(key) == *pixels);
    textures[key] = *pixels;
}

static void defaultAndCustomTabs()
{
    ui::port::Pages model;
    ui::port::Rows rows;
    model.configure({}, nullptr);
    assert(ui::unified::tabs().size() == 2);
    model.toggleTrainer();
    assert(model.isOpen() && model.pageKey() == "performance");
    model.rows(rows);
    assert(rows.size() == 1 && !rows.front().on);
    rows.front().enter();
    model.rows(rows);
    assert(rows.front().on && overlayOnScreen);
    model.link("settings");
    assert(settingsOpen && !model.isOpen() && closedCount == 1);
    model.toggleTrainer();
    assert(!settingsOpen && model.isOpen());
    model.toggleTrainer();
    assert(!model.isOpen() && closedCount == 2);

    const auto addInfo = [](ui::port::Rows &out) {
        ui::tabmenu::Row row;
        row.kind = ui::tabmenu::Row::Info;
        row.label = "Sample";
        out.push_back(row);
    };
    model.configure({{"sample", "Sample", "A title page", addInfo}}, addInfo);
    assert(ui::unified::tabs().size() == 3);
    ui::tabmenu::nav().openAt("performance");
    model.rows(rows);
    assert(rows.size() == 2);
    ui::tabmenu::nav().openAt("sample");
    model.rows(rows);
    assert(rows.size() == 1 && rows.front().label == "Sample");
    model.close();
}

static void resetRates()
{
    for (int rate = -1; rate <= 1000; ++rate)
    {
        if (rate > 0 && rate < 60)
            continue;
        const auto choices = ui::port::frameLimitChoices(rate);
        if (!rate)
        {
            assert(choices.empty());
            continue;
        }
        assert(!choices.empty() && choices.back().value == -1);
        int last = 0, found = 0;
        for (const auto &choice : choices)
        {
            assert(choice.value == -1 || choice.value > last);
            assert(choice.label == (choice.value == -1 ? "Uncapped" : std::to_string(choice.value) + " FPS"));
            last = choice.value;
            found += choice.value == rate;
        }
        assert(found == 1);
    }
}

static void keyboardBindings()
{
    using namespace core::prompts;
    using namespace core::desktopkeys;
    using namespace platform;
    const Index expected[] = {Cross, Circle, Square, Triangle, Up, Down, DLeft, DRight,
                              L1, L2, L3, R1, R2, R3, Start, Select};
    static_assert(std::size(expected) == int(Button::Select) + 1);
    std::set<int> seen;
    for (int i = 0; i <= int(Button::Select); ++i)
    {
        auto button = Button(i);
        const auto mask = bindings[expected[i]].mask;
        assert(seen.insert(mask).second);
        for (auto &b : bindings)
        {
            if (b.mask != mask)
                continue;
            assert(boundKeyName(button, bindings) == std::to_string(b.initial));
            b.current = KEY_K;
            assert(boundKeyName(button, bindings) == std::to_string(KEY_K));
            b.current = 0;
            assert(boundKeyName(button, bindings).empty());
            b.current = b.initial;
        }
    }
    auto press = [](int code) {
        pressed = code;
        uint16_t pad = 0xffff;
        float x = 0, y = 0, r = 0, t = 0;
        mapDesktopPad(pad, x, y, r, t);
        return uint16_t(~pad);
    };
    const int secondary[] = {KEY_RIGHT_SHIFT, KEY_RIGHT_CONTROL, KEY_KP_ENTER, KEY_RIGHT_ALT};
    const int index[] = {Cross, Circle, Start, Triangle};
    for (int i = 0; i < 4; ++i)
    {
        auto &b = bindings[index[i]];
        if (i == 3)
            b.current = KEY_LEFT_ALT;
        assert(press(secondary[i]) == b.mask);
        bindings[Square].current = secondary[i];
        assert(press(secondary[i]) == bindings[Square].mask);
        bindings[Square].current = bindings[Square].initial;
        b.current = b.initial;
    }
    locked = true;
    assert(!press(KEY_LEFT_SHIFT));
    locked = false;
}

static void promptTextureCoverage()
{
    using namespace core::prompts;
    using namespace core::desktopkeys;
    const auto key = [](Button b) { return boundKey(b, bindings); };
    Button action = Button::Cross;
    const auto resolve = [&](int token) -> std::optional<Button> {
        if (token == 1)
            return action;
        return {};
    };
    assert(actionGlyph(0, Device::Xbox, resolve, key).empty());
    assert(actionGlyph(1, Device::Touch, resolve, key).empty());
    assert(actionGlyph(1, Device::Xbox, resolve, key) == "pad:xbox:south");
    assert(actionGlyph(1, Device::Nintendo, resolve, key, true) == "small:nintendo:south");
    action = Button::Triangle;
    assert(actionGlyph(1, Device::PlayStation, resolve, key) == "pad:ps:north");
    assert(actionGlyph(1, Device::Keyboard, resolve, key) == "keys:" + std::to_string(bindings[Triangle].initial));

    static constexpr Texture entries[] = {{1, 0, Picture::Inset, Button::Cross},
                                          {2, 4, Picture::Vertical}, {3, 0, Picture::Horizontal},
                                          {4, 0, Picture::Arrows}, {1, 5, Picture::Single, Button::Triangle}};
    TexturePrompts cache(entries);
    for (auto device : {Device::Keyboard, Device::Xbox, Device::Nintendo, Device::PlayStation})
    {
        cache.update(device, key);
        assert(replacements && replacements->byUpload.size() == 4);
        auto &one = replacements->byUpload.at(1);
        assert(one.size() == 2 && one.front().clutHash == 5 && one.back().clutHash == 0);
        for (const auto &kv : replacements->byUpload)
            for (const auto &entry : kv.second)
                assert(textures.count(entry.fullKey) == 1);
        cache.update(device, key);
    }
    assert(uploads == 20 && publications == 4 && textures.size() == 20);
    bindings[Cross].current = 0;
    bindings[Up].current = 0;
    cache.update(Device::PlayStation, key);
    assert(uploads == 20 && publications == 4);
    cache.update(Device::Keyboard, key);
    assert(textures.size() == 23);
    cache.update(Device::Touch, key);
    assert(!replacements);
    cache.update(Device::Keyboard, key);
    assert(replacements && textures.size() == 23);
}

int main()
{
    defaultAndCustomTabs();
    resetRates();
    keyboardBindings();
    promptTextureCoverage();
    std::puts("Default and title F5, F2 handoff, frame limits, 16 buttons, shortcut overrides, token resolution, 23 glyph textures and fallback passed");
}
