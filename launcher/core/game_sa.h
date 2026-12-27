// What the launcher knows about San Andreas (core/game.h, which includes this file).
#pragma once

#include "disc/sa_disc_id.h"
#include "util/sa_game_info.h" // San Andreas' descriptor (core/game_info.h)

namespace core
{
    inline constexpr Title kTitles[] = {
        {gtasa::kGameInfo.id, "San Andreas", "sa", "GTA: San Andreas", "v1.03", gtasa::disc::kElfName, gtasa::disc::kElfSha1, gtasa::disc::kTitle,
         "san andreas", TR_NOOP("No San Andreas .iso found yet."), "Grand Theft Auto - San Andreas (USA).iso", "SA_ISO"}};
    inline constexpr Game kGame = {
        .id = gtasa::kGameInfo.id, .eyebrow = "GRAND THEFT AUTO", .name = "GTA San Andreas Recompiled",
        .owned = "Grand Theft Auto", .settingsKey = "F2", .settingsFile = gtasa::kGameInfo.settingsFile,
        .isoFile = gtasa::kGameInfo.settingsFile, .skipMoviesEnv = "SA_SKIP_MOVIES", .dataFolder = nullptr,
        .dataEnv = nullptr, .brandFont = true, .namesOtherDiscs = true,
        .modCatalogue = true, .cleoFilter = true, .catalogueUrl = "https://batinium.github.io/gta-sa-ps2-recompiled/catalogue.json",
        .achievementsHash = "fe8b1b6c64c24e7eaaef6de8af1aeb9e", .iosShell = true, .transitionToLibrary = true}; // dataFolder / dataEnv null: its data is in the data home (src/util/sa_home.h), not a folder of the game's own
}
