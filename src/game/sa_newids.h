// [sa] New models from mods (docs/MODS_IDS.md): models with names the disc does not have.
//
// A mod brings new models in two ways; all of them go into ONE archive, MODELS/MODADD.IMG (the game's archive table has 8 entries,
// the disc uses 6), loaded through an `IMG MODELS\MODADD.IMG` line the mods layer adds to gta.dat:
//   - an archive of its own (models/myths.img): its .dff / .txd entries (its own gta.dat IMG line is dropped);
//   - loose .dff / .txd files whose names its IDE lines use, or skinned ped models (special characters, loaded by name with
//     script command 023C).
// The game reads such an archive's directory at boot: a .dff with an IDE line gets that model's streaming entry, an unknown .dff
// goes to the "extra objects" directory that CStreaming::RequestSpecialModel searches by name (special characters, cutscene
// objects), a .txd gets a texture dictionary slot.
// That extra directory holds 390 entries on the PS2 and the disc already fills it (77 gta3.img + 316 CUTSCENE.IMG names): one
// more model pushed the last cutscene objects out and the intro cutscene stopped with "Error reading the disc". The directory is
// made bigger here (SA_NEWIDS_EXTRA_DIR=390 = the PS2's size).
//
// A PC-format model cannot be read by the game: the archive gets a console stand-in (a disc model of the same kind, a donor),
// and the host model drawer (sa_moddraw.h) draws the PC model wherever the game draws the stand-in. Each stand-in is tagged
// (a NOP VIF code in every mesh packet carries a hash of the new name) so the drawer can tell it from its donor.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PS2Runtime;

namespace gtasa::newids
{
    bool enabled(); // SA_NEWIDS=0: off (new names stay "matches no file of the disc", as before)

    // ---- archives ----
    struct ImgItem
    {
        std::string name; // as in the directory (case kept)
        uint32_t offset = 0, sectors = 0;
    };
    // VER2 directory of an archive file's bytes (false: not a VER2 archive)
    bool readImgDirectory(const std::vector<uint8_t> &img, std::vector<ImgItem> &out);
    struct BuildItem
    {
        std::string name;
        std::shared_ptr<const std::vector<uint8_t>> bytes;
    };
    // a VER2 archive with these entries in this order (each up to 4095 sectors, names up to 23 characters)
    std::vector<uint8_t> buildImg(const std::vector<BuildItem> &items);

    // ---- models ----
    bool isSkinnedDff(const std::vector<uint8_t> &dff); // a skin plugin in the file (a ped)
    uint32_t nameTag(const std::string &lowerName);     // 24 bits, never 0
    // Tags every mesh packet of a console model (its first NOP VIF code becomes a NOP carrying `tag`). Returns the packets
    // tagged; a packet without a NOP VIF code stays as it is (the drawer may then mistake the donor for the stand-in).
    size_t tagStandIn(std::vector<uint8_t> &ps2Dff, uint32_t tag);

    // ---- what the scan made (the mods layer fills it at every scan; `newids` reports it) ----
    struct NewModel
    {
        std::string name;    // lowercase, without extension
        std::string archive; // MODELS/MODADD.IMG
        std::string mod;
        std::string kind;    // "ped", "vehicle", "object", "texture"
        std::string donor;   // the disc model the console stand-in is a copy of ("" = the mod's file is console format)
        bool pc = false;     // drawn by the host drawer
        bool hasTxd = false;
        int ideId = -1;      // the id its IDE line has (after a remap), -1 none
        int pcId = -1;       // the id the mod's IDE line asked for, if it was remapped
        int virtualId = -1;  // trainer id of a ped without an IDE line (spawned through a special-character slot)
        bool hasCol = false; // [sa] a new object a collision file of the mods has an entry for (its model info gets an empty collision model, see sa_newids.cpp)
        int donorId = -1;    // [sa] a new vehicle: the disc vehicle (model id) whose stand-in, audio and kill-stat slot it uses
    };
    void publish(std::vector<NewModel> models, std::vector<std::string> notes);
    std::vector<NewModel> models();
    // [sa] new vehicles: how many the enlarged vehicle model store takes beyond the disc's 212 (596 total >= 500 target; SA_NEWIDS_CARS_MAX lowers it)
    constexpr int kMaxNewVehicles = 384; // was 128; the model ids a mod set can still get are few hundred in all (394 free on the disc + wide ids)
    // [sa] new peds: how many the enlarged ped model store takes beyond the disc's 278 (342 total >= 300 target; SA_NEWIDS_PEDS_MAX lowers it)
    constexpr int kMaxNewPeds = 64;
    // [sa] How full the enlarged model stores are (limits command, F2 Game > Limits): entries handed out / entries the block holds
    // (0 with SA_NEWIDS_CARS=0 / SA_MAPMODS_OBJECTS=0 / SA_NEWIDS_PEDS=0) / models refused for lack of room. Any thread.
    struct StoreUse
    {
        int used = 0, cap = 0, refused = 0;
    };
    StoreUse vehicleStoreUse();
    StoreUse objectStoreUse();
    StoreUse pedStoreUse();
    // the disc vehicle a new vehicle id stands in for (-1: not a new vehicle); game thread, no lock
    int vehicleDonor(int modelId);
    // the ped a trainer id >= kFirstVirtualPed names ("" = none)
    constexpr int kFirstVirtualPed = 20000;
    std::string virtualPedName(int id);

    // Main thread, before the game runs: the bigger extra-objects directory and the `newids` control command.
    void install(PS2Runtime &runtime);
}
