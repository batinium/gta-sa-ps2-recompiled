// Pictures in place of a PS2 game's textures, by name: a game that keeps its textures in RenderWare dictionaries (.txd) says where those
// are and which pictures its mods bring. The game never sees them: the renderer knows a texture by the content of its upload
// (gsHwSetTextureReplacements), and an index of the disc's dictionaries, made at the start on a thread of its own, says which name that is.
// A picture is read when its texture is drawn for the first time; the game's own is there until then. What was not drawn for a while goes
// again when the device's memory gets tight. San Andreas has a loader of its own, older and with that game's special cases
// (src/game/sa_texmod.h).
//
// Not replaced: textures the game draws itself, and pictures without a see-through spot where the disc's texture has some.
#pragma once

#include "core/rw/teximage.h"
#include "runtime/gs/gs_hw.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace core::texswap
{
    struct Picture
    {
        std::string dictionary, name; // lower case, without ".txd"; no dictionary: every texture of that name
        std::string from;             // the mod and file, for the log
        std::function<bool(rw::teximage::Image &out, std::string &why)> read; // on the thread of this module
        bool elsewhere = false;       // also for a texture of that name in a dictionary that has no picture for it
    };
    struct Game
    {
        const char *tag; // its log lines start with "[tag]"
        std::function<std::vector<Picture>()> pictures; // later ones win
        std::function<void(const std::function<void(const std::string &dictionary, const std::vector<uint8_t> &bytes)> &)> dictionaries; // of the disc
        // A dictionary's variant ("w": the winter's), "" for the plain one: a texture whose own dictionary has no picture takes one of the
        // same variant from `elsewhere`, or stays the disc's own. Not set: any (the last)
        std::function<std::string(const std::string &dictionary)> variant = nullptr;
        // How the pictures are read (gsHwSetReplacementAnisotropy): anisotropic filtering with up to this many samples over their own mip
        // chain, the level by their own size, so a large picture stays sharp on the ground and on walls seen at an angle. 0: plain trilinear
        int anisotropy = 16;
    };
    // A game that replaces textures of its own (button pictures) hands them in here, not to the renderer: there is one table for both.
    // Its numbers (GSHwTexReplacement::id)
    // stay below kOwnIds and the low part of its keys below 2^40. Any thread; works without install().
    constexpr uint32_t kOwnIds = 0x10000u;
    // modsFirst: where a mod brings a picture for the same texture, the mod's is drawn; else the game's own.
    // The game's pictures must then name their palette (GSHwTexReplacement::clutHash): one without goes before a mod's that names one.
    void setOwn(std::shared_ptr<const GSHwTexReplaceTable> table, bool modsFirst = false);
    // The mods' table of a game with a loader of its own (San Andreas), instead of install(); its numbers and keys must not meet setOwn's.
    void setMods(std::shared_ptr<const GSHwTexReplaceTable> table);
    // Once, when mods bring pictures. Both functions are called on the module's thread. Control command: `textures`, `textures on|off`.
    void install(Game game);
}
