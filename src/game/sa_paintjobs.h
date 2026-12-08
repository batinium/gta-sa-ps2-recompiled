// [sa] Paintjobs of PC cars drawn by the host drawer (sa_moddraw.cpp; docs/MODS.md "Paintjobs").
//
// The game's own paintjob (CVehicle::SetRemap, the garage, script command 06ED, the trainer's Tuning > Paintjob) names one of
// the model's remap texture dictionaries (the disc's sultan1.txd .. sultan3.txd, a model holds up to 4). A PC model's body
// material uses a texture whose name starts with "remap" (remapsultanbody256); the PC game swaps it for the texture of the
// remap dictionary. Here the drawer draws a PC car with the PC mod's own paintjob dictionary instead: a PC .txd named
// <car><n>.txd or <car>paintjob<n>.txd (n = 1 for the model's first paintjob), its texture standing in for every "remap"
// texture of the car. Paintjobs the disc's model does not have (sultan4.txd) are host-side only: chosen in the trainer's
// Paintjob page, kept here per vehicle. SA_PAINTJOBS=0: none of it.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

class PS2Runtime;

namespace sa::paintjobs
{
    bool on(); // false with SA_PAINTJOBS=0

    // "sultan4.txd" / "sultanpaintjob4.txd" -> base "sultan", n 4 (1 .. 9). Only the shape of the name; the caller checks that
    // the car exists.
    bool parseName(const std::string &leaf, std::string &base, int &n);

    // The texture of a paintjob dictionary (the names of its textures) that replaces the car's material texture matTex.
    // The material's name must start with "remap". "" when none fits.
    std::string pickTexture(const std::vector<std::string> &dictTextures, const std::string &model, int n, const std::string &matTex);

    // Processing thread: the paintjob of a vehicle, 1 for the first. 0 none. ram: guest RAM.
    int indexOf(const uint8_t *ram, uint32_t veh);

    // Paintjobs added by PC mods beyond the game's: the host's choice for a vehicle (garage / trainer), 0 = the game's
    void setVirtual(uint32_t veh, int model, int n);
    int virtualOf(uint32_t veh, int model);
    // How many paintjobs the PC files of the mods give a vehicle model (the highest n found), for the trainer's list. The
    // drawer tells which car name a model id is when it draws it (learn)
    void learn(int modelId, const std::string &name);
    int extraCount(int modelId);
    void noteFile(const std::string &leaf); // mods scan: a paintjob dictionary was seen (counts for extraCount)
    void resetFiles();

    void install(PS2Runtime &runtime); // the `paintjobs` control command
}
