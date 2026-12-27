// [sa] Texture mods (docs/MODS.md "Textures"): textures of the game's texture dictionaries replaced by name, for every
// texture the game uploads - world, vehicles, peds, effects, HUD - not only the models the host drawer draws.
//
// The game never sees the replacement. Its texture dictionaries stay the disc's: each texture's pixels travel to the GS as
// the GIF image payload stored in the dictionary, and the renderer keys a texture made from such an intact upload by the
// upload's content hash. An index of the disc's dictionaries (every .txd in gta3.img and the loose ones, built on a worker
// the first time a texture mod is there) maps those hashes to (dictionary, texture name); the mods give the replacements:
//   - a loose image (.png / .dds / .tga) named after a texture (`vehiclegeneric256.png`) replaces that texture in every
//     dictionary; inside a folder named after a dictionary (`infernus.txd/infernus92body256.png`) only in that one;
//   - a PC-format .txd named after a disc dictionary (`vehicle.txd`) replaces the textures of the same names in it (unless
//     a PC .dff of the same name is there too: the host drawer draws that model with it).
// A replacement is decoded on the worker when a draw first uses its texture (the game's texture is drawn until then), with
// its mip chain, alpha scaled to the PS2's 0..128, and handed to the renderer (gsHwSetTextureReplacements). `mods reload`
// (and the mod manager) rebuild the table: changed files are decoded again, removed ones go back to the game's texture.
// Never replaced: textures the CPU writes (number plates), render targets, uploads the game splits or patches.
// A loose image with no see-through pixel is refused for a disc texture that is partly see-through (a picture sharing a
// texture's name, not a replacement: SA_TEXMOD_ALPHA_CHECK=0 takes it anyway).
// SA_TEXMOD=0: off (loose images are listed as before, nothing is indexed). Control command `texmod`.
#pragma once

#include "core/rw/rwpc.h"

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace gtasa::mods
{
    class ModDisc;
}

namespace sa::texmod
{
    // Textures of a console dictionary of the disc (an archive entry, "taxi.txd", or a loose file, "MODELS/GENERIC/VEHICLE.TXD") by their
    // lower-case names (none given: all), decoded; false: none of them
    bool discTextures(const gtasa::mods::ModDisc &disc, const std::string &txd, const std::set<std::string> &names, std::vector<core::rw::pc::Texture> &out);

    // A mod's loose pictures (paths inside it, lower case) whose name no texture of the game has, so they replace nothing: empty until the
    // table is ready. tableGeneration() changes with the table. Any thread.
    std::set<std::string> spareImages(const std::string &mod);
    uint64_t tableGeneration();
    // before the mods folder is first scanned: loose images become texture mods in the mod loader's file table
    void registerSettings(); // [sa] Gameplay > Mods: mods.fonts
    void registerFormats();
    // after gtasa::mods::install: the worker, the renderer hook and the `texmod` control command
    void install();
}
