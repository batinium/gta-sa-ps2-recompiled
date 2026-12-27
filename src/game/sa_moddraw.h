// [sa] Host-side model drawer for PC-format mod models (docs/MODS.md "PC-format models"). SA_MODDRAW=0: off (PC files are
// then refused as before).
//
// A mod's PC .dff / .txd for a gta3.img entry (cadrona.dff) is never given to the game: the game keeps loading, animating,
// colliding and damaging the disc's console model. The drawer recognises that model's meshes in the VIF1 chain when the
// game draws them and draws the PC atomic of the same frame name instead, with the game's own transform of that atomic:
//   - the chain walk: every DMA CALL whose target is one of the console model's pre-instanced mesh packets (recognised by
//     content: tag codes + the first vertex data, against the disc's .dff) is replaced by a MARK and its packet skipped,
//     so the console mesh is never drawn (ps2_chain_observer.h);
//   - the MARK, in stream order, where the mesh would have been drawn: the VU1 data memory holds the atomic's matrix, the
//     lights and the mesh's material colour; once the atomic's meshes are through, the PC atomic is drawn as native lit
//     draws (GSNativeDraw::VcsLit) with host textures from the PC .txd (gsHwRegisterHostTexture).
// So each part follows the game: doors / bonnet / boot open, wheels steer / spin / bounce, damaged parts switch to their
// _dam atomic, parts knocked off keep their PC mesh, the LOD (chassis_vlo) comes when the game draws it. Car colours: a PC
// material carrying one of the standard colour tags gets the colour the game gave the console material with the same tag.
// A console part the PC file lacks (no frame of its name) is drawn by the game as before (logged once).
#pragma once

class PS2Runtime;

namespace sa::moddraw
{
    // before the mods folder is first scanned: registers the drawer for PC-format .dff / .txd in the mod manager's file type
    // table (sa_mod_formats.h), so a PC file that parses counts as loaded by the host (one that does not stays refused)
    void registerFormats();
    // after gtasa::mods::install: loads the PC models the mods folder holds and, when there are any, installs the chain hooks
    void install(PS2Runtime &runtime);
    // [sa] PCLOOK: Graphics > Advanced > Car mods look (graphics.car_mods_look: PC / Console)
    void registerSettings();
    // game thread: the game has drawn a frame and is about to move on (CTimer::Update)
    void frameDrawn();
    // game thread: a chain entered the game's DMA queue (its first tag). What the drawer needs to know of the game is noted now
    void chainQueued(unsigned int firstTag);
    // the processing thread, at every MSCAL the HLE hooks see: draws an atomic still waiting for its last mesh
    void flushPending();
    // any thread: a PC car model (by the game's model key) that is loaded and has rear lamps of its own; the game's rear
    // coronas of such a car are not drawn (the model's lit lamps and glow are the lamps)
    bool ownsRearLamps(unsigned int modelKey);
}
