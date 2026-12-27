// [sa] See sa_portkeys.h.
#include "game/sa_portkeys.h"

#include "core/input/tool_keys.h"
#include "ui/ask_card.h"
#include "game/sa_quicksave.h"
#include "platform/platform.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "util/settings_rows.h"


namespace gtasa::portkeys
{
    using namespace core::toolkeys;

    namespace
    {
        // the keys of every tool that has one (any thread: the settings are atomics behind settings::value)
        size_t toolKeys(int (&out)[kToolCount])
        {
            size_t n = 0;
            for (int i = 0; i < kToolCount; ++i)
                if (const int k = toolKey(static_cast<Tool>(i)); k > 0)
                    out[n++] = k;
            return n;
        }
    }

    bool hiddenFromMods(int k)
    {
        if (portKey(k, settings::value("controls.menu_key"), settings::value("controls.trainer_key")) || quicksave::ownsKey(k) || ui::askcard::takesKey(k) ||
            (k > 0 && k == settings::value("controls.map_key")))
            return true;
        int keys[kToolCount];
        const size_t n = toolKeys(keys);
        return swallowedForMods(toolMode(), chord(), mods(), k, keys, n);
    }

    bool isPortSetting(const std::string &settingKey)
    {
        if (settingKey == "controls.menu_key" || settingKey == "controls.trainer_key" || settingKey == "controls.quicksave_key" || settingKey == "controls.quickload_key" || settingKey == "controls.map_key")
            return true;
        for (int i = 0; i < kToolCount; ++i)
            if (settingKey == toolInfo(static_cast<Tool>(i)).setting)
                return true;
        return false;
    }

    std::vector<Reserved> reservedKeys()
    {
        int keys[kToolCount];
        for (int i = 0; i < kToolCount; ++i)
            keys[i] = toolKey(static_cast<Tool>(i));
        return reservedKeysFrom([](const char *setting, int) { return settings::value(setting); }, toolMode(), keys, quicksave::inUse()); // [sa] one list for the game and the launcher
    }

    void registerSettings()
    {
        const settings::Rows menus{"Keyboard & mouse", "Menus"};
        menus.menuKey("controls.map_key", TR_NOOP("Map"), TR_NOOP("Opens the pause menu's map and closes it again."), platform::KEY_M);
    }
}
