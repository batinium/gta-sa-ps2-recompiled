// [core] Host::manager of a game whose mods are the mods folder of the mod manager: the launcher's Mods page's own code
// (launcher/model/mods_native.h). Apart from the menu, so a game with another store for its mods does not link the installer.
#pragma once

#include "../../../../launcher/model/mods_native.h"
#include "core/mods/menu/mods_menu.h"

namespace core::modsmenu
{
    inline std::function<Host::Answer(const std::vector<std::string> &)> folderManager(std::filesystem::path modsRoot)
    {
        return [root = std::move(modsRoot)](const std::vector<std::string> &command) {
            const launcher::modsnative::Outcome o = launcher::modsnative::run(root, command);
            return Host::Answer{o.ok, o.json, o.errorMessage.empty() ? o.errorCode : o.errorMessage};
        };
    }
}
