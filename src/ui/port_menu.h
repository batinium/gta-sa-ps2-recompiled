// [shared] Default desktop menu host. Include in exactly one translation
// unit of a title that does not already implement ui::host. Attach before
// runtime initialization, register the rows, add title controls, then install.
#pragma once

#include "core/display/picture_rows.h"
#include "core/input/prompt_device.h"
#include "platform/input_router.h"
#include "runtime/gs/gs_hw.h"
#include "runtime/ps2_audio_out.h"
#include "runtime/ps2_control.h"
#include "ui/menu_fit.h"
#include "ui/menu_host.h"
#include "ui/menu_settings.h"
#include "ui/pad_nav.h"
#include "ui/port_pages.h"
#include "ui/toast.h"
#include "util/settings_rows.h"

#include <filesystem>

namespace ui::port
{
    inline Pages pages;
    inline std::string muteKey;
    inline void (*updatePictures)() = nullptr;

    inline bool pressedShortcut(const char *name)
    {
        const int key = settings::value(name);
        return ps2control::keyPressed(key) || (!ps2control::hiddenMode() && platform::keyPressed(key));
    }

    template<class Runtime>
    void attachMenus(Runtime &runtime, void (*pictures)() = nullptr)
    {
        updatePictures = pictures;
        runtime.setDebugUiCallbacks([](Runtime &, void *) {}, [](Runtime &, void *) {
            core::prompts::frame();
            if (updatePictures)
                updatePictures();
            const bool open = settingsMenuOpen();
            drawSettingsMenu();
            // The ordinary settings handler ignores hidden windows.
            if (!open && ps2control::hiddenMode() &&
                (input::takeRequest(input::Request::SettingsMenu) || pressedShortcut("controls.menu_key")))
                openSettingsMenu("");
            ps2control::setGameInputBlocked(settingsMenuBlocksInput());
            toast::draw();
        }, nullptr, nullptr);
    }

    // A port that offers a mute shortcut provides its registered layout key.
    inline void registerMenuRows(std::string mute = {})
    {
        core::prompts::registerSettings();
        ui::menusettings::registerSize("Change the size of both menus.");
        ui::menusettings::registerKeys();
        ui::menufit::registerSettings(false);
        ui::padnav::registerSettings();
        const settings::Rows sound{"Audio", "Sound"};
        auto level = sound.spec("audio.volume", "Volume", "Adjust the volume of all game sounds.", settings::Type::Integer, 100);
        level.min = 0;
        level.max = 100;
        level.format = "%d%%";
        level.onChange = [](int percent) { ps2AudioSetVolume(percent / 100.0f, 1.0f); };
        settings::add(level);
        sound.choice("audio.output", "Speakers", "Use stereo, mix both channels into mono or swap the left and right channels.",
                     {{"Stereo", 0}, {"Mono", 1}, {"Swap left and right", 2}}, 0, {}, ps2AudioSetOutputMode);
        muteKey = std::move(mute);
        if (!muteKey.empty())
            sound.toggle(muteKey, "Mute audio", "Silence the game.", ps2AudioMuted(), {},
                         [](int on) { ps2AudioSetMuted(on != 0); });
        const settings::Rows screen{"Display", "Window"};
        settings::add(core::display::rows::vsync(screen, 0));
#if defined(__APPLE__)
        core::display::rows::macColour(screen);
#endif
        const settings::Rows effects{"Graphics", "Effects"};
        core::display::rows::crtFilter(effects);
        settings::add(core::display::rows::dithering(effects));
        const settings::Rows quality{"Graphics", "Quality and speed"};
        quality.choice("display.scale", "Internal resolution", "Higher resolutions sharpen the picture and require more graphics memory.",
                       {{"1x (original)", 1}, {"2x", 2}, {"3x", 3}, {"4x", 4}, {"6x", 6}, {"8x", 8}, {"Match window", 0}},
                       1, "PS2X_HW_SCALE", gsHwSetInternalScale);
        quality.choice("display.msaa", "Anti-aliasing (MSAA)", "Smooth the edges of 3D objects.",
                       {{"Off", 1}, {"2x", 2}, {"4x", 4}, {"8x", 8}}, 1, "PS2X_HW_MSAA", gsHwSetMsaa);
        settings::add(core::display::rows::textureDetail(quality));
    }

    inline void install(const std::filesystem::path &settingsFile, std::vector<Page> tabs = {}, Fill counters = nullptr)
    {
        settings::load(settingsFile);
        if (ps2control::hiddenMode())
            settings::keepFile();
        settings::applyAll();
        overlay::install();
        padnav::install();
        installSettingsMenuCommand();
        pages.configure(std::move(tabs), counters);
        overlay::declare({"trainer", [] { return pages.isOpen(); }, [] { tabmenu::nav().openAt("performance"); },
                          [] { pages.close(); }, nullptr});
        ps2control::addCommand("trainer", [](const std::string &args, ps2control::Reply reply) {
            reply(tabmenu::runControlVerb(pages, args));
        });
    }
}

namespace ui::host
{
    // dup-ok: menu_host.h requires these host functions for a port without a custom overlay.
    void say(const std::string &text) { toast::show(text); }
    bool othersOpen() { return port::pages.isOpen(); }
    bool typing() { return false; }
    // dup-ok: these menu_host.h callbacks implement the single-screen desktop session.
    bool onSecondScreen() { return false; }
    void returnToTab(const std::string &tab) { tabmenu::nav().openAt(tab); }
    const char *exitHelp(bool) { return "Close the game. Unsaved progress will be lost."; }
    // dup-ok: menu_host.h requires this host to supply its own session keys.
    std::vector<const settings::Spec *> sessionRows()
    {
        if (!port::muteKey.empty())
            if (const auto *row = settings::byKey(port::muteKey))
                return {row};
        return {};
    }
    // dup-ok: menu_host.h asks the active host to draw its registered F5 pages.
    void drawOthers()
    {
        tabmenu::keys().begin(padnav::menuBits(padnav::tracker().now));
        if (!settingsMenuWaitingForKey() &&
            (input::takeRequest(input::Request::Trainer) || port::pressedShortcut("controls.trainer_key")))
            port::pages.toggleTrainer();
        tabmenu::follow(port::pages);
        if (port::pages.isOpen() && !pagesCovered())
            tabmenu::frame(port::pages);
    }
}
