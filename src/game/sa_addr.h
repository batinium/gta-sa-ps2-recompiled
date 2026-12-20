// [sa] Game addresses and struct offsets of SLUS_209.46 (the console build), one line each with its source.
// Rules: docs/HELPERS.md ("How to add a game address"). Look an address up with tools/guestfn.py before
// adding it; tables the build relocates come ONLY from sa_wideids.h.
#pragma once

#include <cstdint>

namespace gtasa::addr
{
    // CCamera (TheCamera) is at 0x6FE530.
    // m_mCameraMatrix: right, forward, up, position (0x10 apart; the position is at +0x30). guestfn.py 0x6FEEB0: named
    // kCamMatrix in 7 source files, in .data / .bss.
    constexpr uint32_t kCameraMatrix = 0x006FEEB0u;
    // CTimer::ms_fTimeStep (float, 1.0 = 20 ms). guestfn.py 0x66BA30: VERIFIED in this project (sa_cleo_memshim.cpp, PC 0xB7CB5C).
    constexpr uint32_t kTimerTimeStep = 0x0066BA30u;
    // TheCamera + 0xD4: a float the SA_CAMFEEL_LOG diagnostic prints as "zoom". guestfn.py 0x6FE604: no source names it and
    // guestfield.py camera 0xD4 is unknown, so the meaning is not documented; used for that log line only.
    constexpr uint32_t kCameraZoomLogged = 0x006FE604u;
    // The follow-ped camera's collision step, called at the end of CCam::Process_FollowPed 0x207ED0 with a1 = Source
    // (CCam +0x19C), a2 = Target. guestfn.py 0x225AD0: function start, 0x225AD0 .. 0x226160, callers in 5 functions.
    constexpr uint32_t kFnCamFollowCollision = 0x00225AD0u;

    // ==== [cleanup7] trainer / script / CLEO / tuning / text / timing group (moved here from those files; values unchanged) ====
    // ---- script engine ----
    constexpr uint32_t kFnProcessOneCommand = 0x001FA870u; // CRunningScript::ProcessOneCommand(script) -> int8 (0 continue, !0 yield). guestfn: function start; FOUND (research doc)
    constexpr uint32_t kFnScriptCmdGroup0 = 0x001FAF00u; // script command handler group 0 (ids 0-99): (script, id). guestfn: function start; VERIFIED (handler group entries)
    constexpr uint32_t kFnScriptCmdGroup2 = 0x001FE500u; // script command handler group 2 (ids 200-299). guestfn: function start; named in src only (sa_trainer_quest.inc)
    constexpr uint32_t kScriptSpace = 0x006B1FF0u; // CTheScripts::ScriptSpace: the main.scm image, its global variables first. guestfn: .data / .bss; VERIFIED
    // [sa] sa_timing_scripts.cpp (disassembly 2026-12-16)
    constexpr uint32_t kFnScriptsProcess = 0x001F9DD0u; // CTheScripts::Process(): clears the script sprites / texts, then every script. guestfn: function start
    constexpr uint32_t kFnScriptProcess = 0x001FA720u; // CRunningScript::Process(script) -> 0, only called by the one above. guestfn: function start
    constexpr uint32_t kScriptTexts = 0x0066B524u; // u8 $gp+0x434: a script draws its own texts / sprites (2), just stopped (1: one more clearing), 0 no
    constexpr uint32_t kFailMission = 0x0066B564u; // u8 $gp+0x474: CTheScripts::FailCurrentMission, frames left
    constexpr uint32_t kMissionLocals = 0x006F3AC0u; // the local variables of the mission script (others: in the script, +0x3C)
    constexpr uint32_t kSlideObjectRa = 0x00311B20u, kRotateObjectRa = 0x003112A8u; // 034E / 034D after their object lookup (0x1FFB30), before they read the speeds
    constexpr uint32_t kActiveScripts = 0x0066B508u; // CTheScripts::pActiveScripts ($gp+0x418): head of the active script list (next at +0). guestfn: .data / .bss; VERIFIED
    constexpr uint32_t kOnMissionOfsVar = 0x0066B510u; // $gp+0x420: byte offset of the ONMISSION variable inside ScriptSpace. guestfn: .data / .bss; named in src only (sa_trainer_quest.inc)
    namespace freeroam // sa_net_freeroam.cpp
    {
        // CTheScripts::StartTestScript(): the first thread of main.scm, at kScriptSpace. guestfn: function start; disassembly 2026-12-15 (called
        // by the two new-game paths 0x242B90 and 0x242C80, never for a save)
        constexpr uint32_t kFnStartMainScript = 0x001FA340u;
        constexpr uint16_t kOpSetCharCoordinates = 0x00A1u;
    }
    // ---- pools, player, world state ----
    constexpr uint32_t kPlayerMoney = 0x007096B4u; // CWorld::Players[0].m_nMoney. guestfn: .data / .bss; VERIFIED / CONFIRMED
    constexpr uint32_t kPlayerDisplayMoney = 0x007096B8u; // CWorld::Players[0] displayed money (the next word after m_nMoney). guestfn: .data / .bss; named in src only (sa_trainer.cpp)
    constexpr uint32_t kClockSeconds = 0x0066B7B4u; // CClock::ms_nGameClockSeconds. guestfn: .data / .bss; VERIFIED / CONFIRMED
    constexpr uint32_t kOldWeather = 0x0066BD24u; // CWeather::OldWeatherType (int16). guestfn: .data / .bss; VERIFIED / CONFIRMED
    constexpr uint32_t kNewWeather = 0x0066BD28u; // CWeather::NewWeatherType (int16). guestfn: .data / .bss; VERIFIED / CONFIRMED
    constexpr uint32_t kForcedWeather = 0x0066BD2Cu; // CWeather::ForcedWeatherType (int16). guestfn: .data / .bss; VERIFIED / CONFIRMED
    constexpr uint32_t kWeatherInList = 0x0066BD34u; // CWeather::WeatherTypeInList (u32, the forecast position). guestfn: .data / .bss; named in src only (sa_trainer_world.cpp)
    constexpr uint32_t kWeatherWind = 0x0066BD64u; // CWeather::Wind ($gp+0xC74, float). guestfn: .data / .bss; named in src only (sa_timing_sky.cpp)
    constexpr uint32_t kFadeValue = 0x0066B1FCu; // CDraw::FadeValue. guestfn: .data / .bss; named in src only (sa_trainer_world.cpp)
    constexpr uint32_t kPrefsLanguage = 0x006FF9CCu; // FrontEndMenuManager.m_nPrefsLanguage: 0 American, 1 French, 2 German, 3 Italian, 4 Spanish. guestfn: .data / .bss; named in src only (sa_textmod.cpp)
    constexpr uint32_t kRadarTrace = 0x00701F00u; // CRadar::ms_RadarTrace (175 tRadarTrace of 0x28 bytes): found by ADD_SPRITE_BLIP_FOR_COORD + a RAM search. guestfn: .data / .bss; named in src only (sa_trainer_player.inc)
    constexpr uint32_t kCheatTable = 0x0064A4D0u; // CCheat's function table: 92 pointers, void (). guestfn: .data / .bss; named in src only (sa_trainer.cpp)
    constexpr uint32_t kFrontendAudioEntity = 0x00899D34u; // the frontend audio entity the pause menu's sounds go to (first argument of kFnFrontendAudioEvent). guestfn: .data / .bss; named in src only (sa_trainer.cpp)
    // ---- trainer: guest functions ----
    constexpr uint32_t kFnCheatPadPoll = 0x0059CF70u; // CCheat's pad poll (reads the pad history for the cheat codes): once per game frame; the trainer's frame hook. guestfn: function start; named in src only
    constexpr uint32_t kTrainerReturnPad = 0x0059EB78u; // inside fn_0059EB70 (+0x8): the address a guest function the trainer called returns to (registered as a host function). guestfn: NOT a function start, inside fn_0059EB70. Also sa_population's host calls (cleanup F1: its world::kReturnPad copy removed)
    constexpr uint32_t kFnForbiddenTerritories = 0x002A2C30u; // (bool at once): four stars in a city that stat 181 has not opened. guestfn: function start; disassembly 2026-12-16 (calls 0x1A5A00 with 4)
    constexpr uint32_t kFnSetWantedLevel = 0x001A5A40u; // (ped, level). guestfn: function start; CONFIRMED (SetWantedLevel)
    constexpr uint32_t kFnGiveWeapon = 0x00199050u; // CPed::GiveWeapon(ped, type, ammo, flag): does not equip. guestfn: function start; named in src only
    constexpr uint32_t kFnSetCurrentWeapon = 0x001993B0u; // CPed::SetCurrentWeapon(ped, weaponType): sets the slot, swaps the held model. guestfn: function start; named in src only
    constexpr uint32_t kFnPedTeleport = 0x0019CB20u; // CPed::Teleport(ped, CVector *). guestfn: function start; CONFIRMED
    constexpr uint32_t kFnLoadScene = 0x002C41A0u; // CStreaming::LoadScene(CVector *). guestfn: function start; CONFIRMED
    constexpr uint32_t kFnRemoveBuildingsNotInArea = 0x002C4D20u; // CStreaming::RemoveBuildingsNotInArea(area). guestfn: function start; named in src only
    constexpr uint32_t kFnForceWeatherNow = 0x002BDE50u; // CWeather::ForceWeatherNow(type). guestfn: function start; CONFIRMED
    // ---- heat haze (sa_heat_haze.cpp; disassembly of CWeather::Update 0x2BC4F0 and CPostEffects::Render 0x513B10, 2026-12-03) ----
    constexpr uint32_t kFnHeatHazeFX = 0x00516D80u; // CPostEffects::HeatHazeFX(float intensity $f12, bool maskMode $a0), void; called only from 0x513B10 (4 sites). guestfn: function start; unnamed there, identified by its 120-square loop and CWeather::HeatHaze argument
    constexpr uint32_t kWeatherHeatHaze = 0x0066BD7Cu; // CWeather::HeatHaze ($gp+0xC8C, float 0..1): fade x weather share, set in CWeather::Update at 0x2BD300. guestfn: .data / .bss; this change
    constexpr uint32_t kHeatHazeFxType = 0x0066C728u; // CPostEffects::m_HeatHazeFXType ($gp+0x1638, int, bss 0 = 120 squares 47 -> 50 px, FIX 80/2). guestfn: .data / .bss; read by HeatHazeFXInit 0x516AA0
    // ---- glow and grain (sa_screenfx.cpp; disassembly of CPostEffects::Render 0x513B10, 2026-12-12) ----
    constexpr uint32_t kFnRadiosity = 0x00517A90u; // CPostEffects::Radiosity(limit $a0, filterPasses $a1, renderPasses $a2, intensity $a3), void. guestfn: function start; unnamed there, identified by the defaults Render passes (2, 1, 35), its half / quarter size copies, and by switching it off
    constexpr uint32_t kGlowRaLimits = 0x005158A8u; // its return address when Render draws the glow with the time cycle's limit (flag 0x66C748, set to 1 by the init overlay at 0x895070). same
    constexpr uint32_t kGlowRaFixed = 0x005158C4u; // ... with the fixed limit 220. The third call (0x5155B0) is the darkness effect. same
    constexpr uint32_t kFnGrain = 0x0051A7E0u; // CPostEffects::Grain(strength $a0, newNoise $a1), void. guestfn: function start; unnamed there, identified by its loop that writes 4096 random alphas into the 64x64 raster at 0x66C708
    constexpr uint32_t kGrainRaRain = 0x005159F0u; // its return address for the rain (strength kRainGrain / 4). same
    constexpr uint32_t kGrainRaAlways = 0x00515A08u; // ... for the flag 0x66C70C, which nothing sets. The night (0x515828) and thermal goggles (0x515870) are the other two. same
    constexpr uint32_t kRainGrain = 0x0066C77Cu; // CPostEffects' rain grain strength (int, moves 1 a frame towards 128 * CWeather::Rain). same
    constexpr uint32_t kNightVisionOn = 0x0066C714u; // CPostEffects::m_bNightVision (byte), set by script and by the goggles at 0x198C44. same
    constexpr uint32_t kThermalVisionOn = 0x0066C71Cu; // CPostEffects::m_bInfraredVision (byte), 0x198B78. same
    constexpr uint32_t kFnVehicleCheat = 0x0059E480u; // the vehicle cheat (modelId) -> CVehicle * (0 when it did not spawn). guestfn: function start; named in src only
    constexpr uint32_t kFnRequestModel = 0x002C1420u; // CStreaming::RequestModel(model, flags). guestfn: function start; named in src only
    constexpr uint32_t kFnLoadAllRequestedModels = 0x002C3D10u; // CStreaming::LoadAllRequestedModels(bool): loads everything requested, synchronously. guestfn: function start; named in src only
    constexpr uint32_t kFnRemoveModel = 0x002C1840u; // CStreaming::RemoveModel(model). guestfn: function start; inferred (a patched PC address inside it carries this name)
    constexpr uint32_t kFnRequestSpecialModel = 0x002C7EB0u; // CStreaming::RequestSpecialModel(slot model, name, flags) (script command 023C). guestfn: function start; named in src only
    constexpr uint32_t kFnAddPed = 0x001ABD60u; // CPopulation::AddPed(pedType, model, CVector *, makeWander) -> CPed *. guestfn: function start; named in src only
    constexpr uint32_t kFnSetPedInAsDriver = 0x00438A10u; // CTaskSimpleCarSetPedInAsDriver::ProcessPed(task, ped); task +0x10 vehicle, +0x18 warp. guestfn: function start; named in src only
    // CVehicle flag byte +0x432: bit 0x02 clear = seating the player reports car theft (ProcessPed 0x438C90..0x438CD0: tests the
    // bit, else sets it and reports crime 6 through 0x22D1B0). Disassembly 2026-12-19.
    constexpr uint32_t kVehFlags432 = 0x432u, kVehFlag432Taken = 0x02u;
    constexpr uint32_t kFnWorldRemove = 0x0027DF60u; // CWorld::Remove(CEntity *). guestfn: function start; CONFIRMED
    constexpr uint32_t kFnScriptPadState = 0x0030A910u; // CRunningScript::GetPadState(script, pad, button). guestfn: function start; called by 00E1 / 00E2 only, disassembly 2026-12-13
    constexpr uint32_t kFnFrameForAllObjects = 0x0033F018u; // RwFrameForAllObjects(frame, callback, data): object list at frame +0x90. guestfn: function start; disassembly 2026-12-13
    constexpr uint32_t kFnWorldAdd = 0x0027DEA0u; // CWorld::Add(CEntity *). guestfn: function start; CONFIRMED
    constexpr uint32_t kFnFrontendAudioEvent = 0x00559D50u; // the frontend audio event (entity, event, ...) the pause menu calls. guestfn: function start; named in src only (sa_trainer.cpp)
    constexpr uint32_t kFnFrontendAudioThunk = 0x00580D70u; // a 16-byte thunk that tail-calls kFnFrontendAudioEvent (119 call sites). guestfn: function start; no source names it (callee 0x559D50 [tail])
    constexpr uint32_t kFnCameraFade = 0x0021F170u; // the camera fade step the screen-fade switch hooks (CCamera fade). guestfn: function start; named in src only (sa_trainer_world.cpp)
    constexpr uint32_t kCheatFnLimit = 0x00600000u; // upper bound of a function pointer the cheat table check accepts (above the game's code). Not an object: a range limit, named by what the code does
    // ---- tuning garage ----
    constexpr uint32_t kFnAddVehicleUpgrade = 0x00176E40u; // CVehicle::AddVehicleUpgrade(veh, model) -> replaced part (-1). guestfn: function start; named in src only
    constexpr uint32_t kFnRemoveVehicleUpgrade = 0x00177080u; // CVehicle::RemoveVehicleUpgrade(veh, model). guestfn: function start; named in src only
    constexpr uint32_t kFnGetFrameFromId = 0x0028B2D0u; // CClumpModelInfo::GetFrameFromId(clump, node id) -> RwFrame * or 0. guestfn: function start; named in src only
    constexpr uint32_t kFnRequestVehicleUpgrade = 0x002C1D10u; // CStreaming::RequestVehicleUpgrade(model, flags): the linked part too. guestfn: function start; named in src only
    constexpr uint32_t kFnHasVehicleUpgradeLoaded = 0x002C1D80u; // CStreaming::HasVehicleUpgradeLoaded(model). guestfn: function start; named in src only
    constexpr uint32_t kFnSetRemap = 0x00167CE0u; // CVehicle::SetRemap(veh, index): -1 removes the paintjob. guestfn: function start; named in src only
    constexpr uint32_t kFnSetNitro = 0x00159A80u; // CAutomobile nitro (veh, charges): the nitro parts call it. guestfn: function start; named in src only
    // ---- text ----
    constexpr uint32_t kFnTextGet = 0x0018ED90u; // CText::Get(this = TheText, key). guestfn: function start; CONFIRMED
    // ---- CTimer and timing ----
    constexpr uint32_t kTimerTimeMsNonClipped = 0x0066BA1Cu; // CTimer::m_snTimeInMillisecondsNonClipped. guestfn: .data / .bss; named in src only (sa_timing.cpp)
    constexpr uint32_t kTimerTimeScale = 0x0066BA28u; // CTimer::ms_fTimeScale. guestfn: .data / .bss; CONFIRMED
    constexpr uint32_t kTimerTimeStepNonClipped = 0x0066BA34u; // CTimer::ms_fTimeStepNonClipped. guestfn: .data / .bss; named in src only (sa_timing.cpp)
    constexpr uint32_t kTimerCodePause = 0x0066BA40u; // CTimer::m_CodePause (byte the step floor skips on). guestfn: .data / .bss; named in src only (sa_timing.cpp)
    constexpr uint32_t kStepPauseByte = 0x0066C014u; // a third pause byte the step floor skips on. guestfn: .data / .bss; named in src only (sa_timing.cpp)
    constexpr uint32_t kTimerAnimMoveByte = 0x0066BA44u; // byte $gp+0x954 cleared by CTimer::Initialise, read only by the ped's animation movement 0x193210. guestfn: .data / .bss; named in src only (sa_timing.cpp)
    constexpr uint32_t kTimerPrevTicks = 0x0066BA58u; // u64: CTimer's ticks of the last Update. guestfn: .data / .bss; named in src only (sa_timing.cpp)
    constexpr uint32_t kTimerTicksPerMs = 0x0066BA6Cu; // u32 ticks per ms (147456, set by CTimer::Initialise 0x27B3C0). guestfn: .data / .bss; named in src only (sa_timing.cpp)
    constexpr uint32_t kFnTimerUpdate = 0x0027B450u; // CTimer::Update. guestfn: function start; named in src only
    constexpr uint32_t kFnTimerStep = 0x0027B5C0u; // CTimer's step from the frame's ticks ($f12 = ticks * scale). guestfn: function start; named in src only
    constexpr uint32_t kFnTimerTicks = 0x0027B3B0u; // CTimer's tick source (pointer at 0x66BA68): j 0x546A08. guestfn: function start (16 bytes); named in src only
    constexpr uint32_t kFnTicksSinceUpdate = 0x0027B850u; // 0x546A08() - CTimer's last ticks, as s32. guestfn: function start; named in src only
    constexpr uint32_t kFnHudDraw = 0x002AFFA0u; // the HUD's draw (called from 0x246F60). guestfn: function start; named in src only
    constexpr uint32_t kFnSwimResistance = 0x004699D0u; // the swim task's velocity step (task, ped). guestfn: function start; named in src only (sa_timing.cpp)
    constexpr uint32_t kFnCutsceneObjectControl = 0x00890310u; // CCutsceneObject::ProcessControl in the CUTSCENE.NM overlay (vtable 0x663010 slot +0x30). guestfn: past the ELF's code (overlay code, loaded at run time); named in src only
    constexpr uint32_t kFlipVBlanks = 0x006678CCu; // byte $gp-0x3824: VBlanks between two flips. guestfn: .data / .bss; named in src only (sa_timing.cpp)
    constexpr uint32_t kFlipPending = 0x0066C17Fu; // byte $gp+0x108F: the DMA queue stopped at a flip. guestfn: .data / .bss; named in src only (sa_timing.cpp)
    constexpr uint32_t kFlipsQueued = 0x0066C17Eu; // byte $gp+0x108E: the flips in the DMA queue it has not come to yet (0x34E1E0 counts up where a frame ends, 0x34D028 down at the flip). Disassembly and a live check 2026-12-17
    constexpr uint32_t kFnSetFlipVBlanks = 0x0034F8F8u; // (n): `sb a0, -0x3824(gp)`, called once with 2. guestfn: function start (8 bytes); named in src only
    constexpr uint32_t kFnFlipHandler = 0x0034D598u; // INTC cause 2 (VBlank start) handler: takes the pending flip. guestfn: function start; named in src only
    constexpr uint32_t kFnDmaQueue = 0x0034D028u; // DMA queue processor (stops at a flip entry). guestfn: function start; named in src only
    // inside kFnDmaQueue (RenderWare's DMA kick, sa_timing.cpp "DMA polls"): the loads / stores of its hardware polls
    constexpr uint32_t kPcDmaIdleVif1Stat = 0x0034D20Cu; // idle wait before a kick: lw VIF1_STAT (& 0x1F000003: FQC, VPS). guestfn: inside 0x34D028; named in src only
    constexpr uint32_t kPcDmaIdleGifStat = 0x0034D230u; // the same loop: lw GIF_STAT (& 0xC00: APATH). guestfn: inside 0x34D028; named in src only
    constexpr uint32_t kPcDmaM3pGifStat = 0x0034D258u; // after MSKPATH3 went into the VIF1 FIFO: lw GIF_STAT (& 2: M3P). guestfn: inside 0x34D028; named in src only
    constexpr uint32_t kPcDmaM3pGifStat2 = 0x0034D270u; // its retry loop. guestfn: inside 0x34D028; named in src only
    constexpr uint32_t kPcDmaImtGifMode = 0x0034D290u; // sw 4 -> GIF_MODE (IMT) before the GIF channel kick. guestfn: inside 0x34D028; named in src only
    constexpr uint32_t kPcDmaFqcGifStat = 0x0034D2B8u; // after the GIF channel kick: lw GIF_STAT (& 0x1F000000: FQC). guestfn: inside 0x34D028; named in src only
    constexpr uint32_t kPcDmaFqcGifStat2 = 0x0034D2D8u; // its retry loop. guestfn: inside 0x34D028; named in src only
    constexpr uint32_t kPcDmaEndVif1Stat = 0x0034D35Cu; // idle wait at the queue's end: lw VIF1_STAT. guestfn: inside 0x34D028; named in src only
    constexpr uint32_t kPcDmaEndGifStat = 0x0034D380u; // the same loop: lw GIF_STAT. guestfn: inside 0x34D028; named in src only
    constexpr uint32_t kPcDmaEndGifMode = 0x0034D3A0u; // sw 0 -> GIF_MODE after the end wait. guestfn: inside 0x34D028; named in src only
    // RenderWare's Sky driver, called through the device table at 0x600C98 only ($a1 the raster). guestfn: function starts; disassembly 2026-12-18
    constexpr uint32_t kFnRasterLock = 0x00356790u, kFnRasterUnlock = 0x00357040u; // (pixels **, raster, mode: 1 write, 2 read) / (_, raster): both may reorder the pixels in place
    constexpr uint32_t kFnPaletteLock = 0x0035B240u, kFnPaletteUnlock = 0x0035B2F8u; // the same for the palette
    constexpr uint32_t kRasterLockFlags = 0x22u; // RwRaster's byte: 2 read, 4 written; palette 8 read, 0x10 written. Set when a lock is done, cleared by its unlock. same
    constexpr uint32_t kPcDmaKickGif = 0x0034D2A8u; // sw 0x104 -> D2_CHCR: the GIF channel's texture chain, kicked just before kPcDmaKickChain2. guestfn: inside 0x34D028; named in src only
    constexpr uint32_t kPcDmaKickChain2 = 0x0034D2FCu; // sw 0x145 -> D1_CHCR: the VIF1 chain kicked with a texture chain. guestfn: inside 0x34D028; named in src only
    constexpr uint32_t kPcDmaKickChain = 0x0034D428u; // sw 0x145 -> D1_CHCR: a VIF1 chain alone. guestfn: inside 0x34D028; named in src only
    constexpr uint32_t kDmaQueueRead = 0x0066C1E8u, kDmaQueueWrite = 0x0066C1ECu; // $gp+0x10F8, +0x10FC: RenderWare's DMA queue, 8 bytes an entry (kind, address). guestfn: .data / .bss; named in src only (sa_timing.cpp)
    constexpr uint32_t kPacketHalf = 0x0066C1B4u; // byte $gp+0x10C4: the packet buffer half being filled (0x34DC80 swaps it once the other one is sent). guestfn: .data / .bss; named in src only (sa_timing.cpp)
    constexpr uint32_t kFnPacketFlush = 0x0034DC80u; // packet buffer flush: waits until the other buffer is sent. guestfn: function start; named in src only
    constexpr uint32_t kFnApplyMoveForce = 0x0024C580u; // CPhysical::ApplyMoveForce(this, CVector *force). guestfn: function start; named in src only
    constexpr uint32_t kFnApplyTurnForce = 0x0024C650u; // CPhysical::ApplyTurnForce(this, force *, point *). guestfn: function start; named in src only
    constexpr uint32_t kFnApplyForceAtPoint = 0x0024C7C0u; // a force at a point (this, force *, point *, turn). guestfn: function start; named in src only (sa_timing.cpp)
    constexpr uint32_t kFnPowf = 0x0053B368u; // powf(f12, f13) (j 0x537468). guestfn: function start (24 bytes); named in src only
    constexpr uint32_t kFnWheelForces = 0x00169010u; // the vehicle wheel force step the SA_TIMING wheel diagnostic hooks. guestfn: function start; not named by any source: named by what the code does
    constexpr uint32_t kFnAnimUpdate = 0x00102930u; // the animation update the SA_ANIMTRACE diagnostic hooks. guestfn: function start; not named by any source: named by what the code does
    constexpr uint32_t kFnDriveAccel = 0x00166730u; // CTransmission::CalculateDriveAcceleration. guestfn: function start; named in src only (sa_timing_physics.cpp)
    constexpr uint32_t kDriveInertiaSmooth = 0x00664DC4u; // float 0.85 ($gp-0x632C): the drive acceleration's per-frame smoothing. guestfn: .data / .bss; named in src only
    constexpr uint32_t kDriveCheatMul1 = 0x00664DD0u; // the drive acceleration's first handling-cheat factor ($gp-0x6320). guestfn: .data / .bss; named in src only
    constexpr uint32_t kDriveCheatMul2 = 0x00664DD4u; // its second handling-cheat factor ($gp-0x631C). guestfn: .data / .bss; named in src only
    constexpr uint32_t kDriveResult = 0x0066B2FCu; // $gp+0x20C: the acceleration CalculateDriveAcceleration returns. guestfn: .data / .bss; named in src only
    constexpr uint32_t kJumpLaunchRa = 0x004C6BACu; // return address of the ApplyMoveForce call in the jump launch. guestfn: inside fn_004C6A80 (+0x12C)
    constexpr uint32_t kBoatLiftRa = 0x00171F1Cu; // CBoat::ProcessControl 0x171840: the planing lift's call. guestfn: inside fn_00171840 (+0x6DC)
    constexpr uint32_t kBoatLiftLimitK = 0x00663690u; // float 0.008 ($gp-0x7A60): the planing lift's limit factor. guestfn: .data / .bss; named in src only
    constexpr uint32_t kBoatWaterRa = 0x00149B9Cu; // the powf call in 0x1497B0 (boat water resistance). guestfn: inside fn_001497B0 (+0x3EC)
    constexpr uint32_t kBoatWater2Ra = 0x00324BDCu; // the powf call in 0x324A80 (the same with f20). guestfn: inside fn_00324A80 (+0x15C)
    constexpr uint32_t kCarWaterRa = 0x002B7018u; // the powf call in 0x2B5100 (car water resistance). guestfn: inside fn_002B5100 (+0x1F18)
    constexpr uint32_t kBikeLeanRa = 0x003287B0u; // the bike lean step in 0x325200. guestfn: inside fn_00325200 (+0x35B0)
    constexpr uint32_t kTurnForceRa = 0x00172B3Cu; // the ApplyTurnForce call in 0x171840 (force x max(step, 0.5)). guestfn: inside fn_00171840 (+0x12FC)
    constexpr uint32_t kCarBurnoutTurnRa = 0x0015CEBCu; // the ApplyTurnForce call of a car's burnout (no step in it). guestfn: inside fn_0015CCC0 (+0x1FC); disassembly 2026-12-16
    constexpr uint32_t kFnBikeWheelForces = 0x00169940u; // the same as kFnWheelForces for bikes (3 calls in 0x325200). guestfn: function start; disassembly 2026-12-16
    constexpr uint32_t kFnAirResistance = 0x0024DD30u; // (physical): the frame's air resistance; turn speed x 0.99 per call when +0x98 <= 0.1. guestfn: function start; no source names it
    constexpr uint32_t kFnFlyingControl = 0x0016C9F0u; // CVehicle::FlyingControl (vehicle, kind of flight): lift, thrust, steering of planes and helicopters. Source: disassembly, the powf calls of a flying toy (live 2026-12-17)
    constexpr uint32_t kWheelLockedSpeed = 0x0066384Cu; // float 0.005 ($gp-0x78A4): a wheel braked past its grip and rolling faster than this is sliding (0x1693C8, bikes 0x169DAC). guestfn: .data / .bss; read from the ELF
    constexpr uint32_t kFnBikeControl = 0x00325200u; // CBike::ProcessControl (a0 bike), the bicycles' 0x3DAF60 calls it too; with no gas it stands still below 0.005 on every axis (0x329110). guestfn: function start; disassembly 2026-12-17
    constexpr uint32_t kFnVehicleTimers = 0x0016ADA0u; // (vehicle): its timers; the last call of 0x325200 before that test that always runs. guestfn: function start; disassembly 2026-12-17
    constexpr uint32_t kBikeTimersRa = 0x00328B38u; // return address of that call. guestfn: inside fn_00325200 (+0x3938)
    constexpr uint32_t kRollingFriction = 0x0068ABF4u; // float, the handling manager's +4: a wheel that rolls freely loses about this / mass a frame (0x1692C8, bikes 0x169C78). guestfn: .bss; read from the disassembly, only those two functions read it
    constexpr uint32_t kBunnyHopRa = 0x003DD13Cu; // return address of the ApplyMoveForce call in the bicycles' hop 0x3DD010. guestfn: inside fn_003DD010 (+0x12C)
    constexpr uint32_t kWheelSlipSpeed = 0x0066389Cu; // float 0.15 ($gp-0x7854): above this rolling speed a driven car wheel spins only at twice the push (0x169408). guestfn: .data / .bss; read from the ELF
    constexpr uint32_t kCarSpeedStoreRa = 0x0030F8A0u; // the StoreParameters call of script command 02E3 GET_CAR_SPEED. guestfn: inside fn_0030DE40 (+0x1A60); disassembly 2026-12-16
    constexpr uint32_t kFnGunMoveCommand = 0x00405910u; // the use-gun task's move command (task, CVector2D *target): +0x14 / +0x18 move toward the target by 0.07 x step, +0x0A = 1. guestfn: function start (leaf, 5 callers); not named by any source: disassembly (2026-11-29)
    constexpr uint32_t kFnGunSetMoveAnim = 0x00406500u; // the use-gun task's move anims (task, ped): |x| + |y| of the command below kGunMoveThreshold = stand, command zeroed. guestfn: function start (caller 0x404720); disassembly + SA_FNTRACE (2026-11-29)
    constexpr uint32_t kGunMoveThreshold = 0x0066354Cu; // float 0.1 ($gp-0x7BA4), read by kFnGunSetMoveAnim at 0x40666C (and 22 other sites). guestfn: .data / .bss; read from the ELF
    constexpr uint32_t kFnCloudsUpdate = 0x002EC130u; // CClouds::Update. guestfn: function start; named in src only (sa_timing_sky.cpp)
    constexpr uint32_t kCloudRotation = 0x0066BFCCu; // CClouds::CloudRotation ($gp+0xEDC, float). guestfn: .data / .bss; named in src only
    constexpr uint32_t kCloudIndividualRotation = 0x0066BFD0u; // CClouds::IndividualRotation ($gp+0xEE0, u32). guestfn: .data / .bss; named in src only
    constexpr uint32_t kFnRand = 0x00550248u; // rand(). guestfn: function start (104 bytes); named in src only (sa_timing_sky.cpp)
    constexpr uint32_t kStarRandRa = 0x002ECCF4u; // the rand call for the 11 stars' brightness. guestfn: inside fn_002EC240 (+0xAB4)
    constexpr uint32_t kBigStarRandRa = 0x002ECE38u; // the rand call for the bright star. guestfn: inside fn_002EC240 (+0xBF8)
    constexpr uint32_t kIdleCamObj = 0x006FF2C0u; // the idle camera object (CIdleCam). guestfn: .data / .bss; named in src only (sa_timing_idlecam.cpp)
    constexpr uint32_t kFnIdleCamFrames = 0x00207B90u; // the idle camera's idle-frame counter step. guestfn: function start; named in src only
    constexpr uint32_t kFnIdleCamLineOfSight = 0x00206C90u; // the idle camera's line-of-sight test. guestfn: function start; named in src only
    constexpr uint32_t kFnCamShake = 0x002281D0u; // the camera shake step the idle camera runs. guestfn: function start; named in src only
    constexpr uint32_t kFnPlayerEngineSound = 0x00570740u; // the engine sound of the player's car / bike (audio entity, params). guestfn: function start; named in src only (sa_timing_engine.cpp)
    constexpr uint32_t kFnRadarBlip = 0x002689C0u;         // one blip of the radar or the map (index, ..); the runway's moving light too. Disassembly; sa_timing_radar.cpp
    constexpr uint32_t kRunwayLight = 0x0066B970u;         // the runway light's state ($gp + 0x880 .. 0x897): the place along the runway (s16 at +4), the time of its last step (+0x14). Disassembly
    constexpr uint32_t kFnOtherEngineSound = 0x005703E0u;  // the same for all other cars / bikes. guestfn: function start; named in src only
    constexpr uint32_t kIdleCamActiveWord = 0x0084062Cu; // a word whose bit 0 the `idlecam` status line prints as active=. guestfn: .data / .bss; not named by any source: named by what the code does
    // [sa] SCRIPTCAM60 (sa_timing_scriptcam.cpp): CCamera's timed script lerps, each `if (float(now) <= end) apply((float(now) -
    // start) / (end - start))` with start / end floats in TheCamera. guestfn: function starts (game/sa/functions.csv), all called
    // from 0x227560 (CCamera::Process 0x21C990); unnamed before. Disassembly 2026-12-06; the fields from a live diff of TheCamera
    // before / after `native 0936` / `0920` (start = float(now) at the call, end = start + duration).
    constexpr uint32_t kFnCamVecTrackProcess = 0x00226BA0u; // vector track (0920 point-at move): start +0xC68, end +0xC6C, apply 0x226DD0
    constexpr uint32_t kFnCamVecMoveProcess = 0x00226C30u;  // vector move (0936 position move): start +0xCC8, end +0xCCC, apply 0x226F30
    constexpr uint32_t kFnCamFovLerpProcess = 0x00226CC0u;  // FOV lerp (set up by 0x226AA0): start +0xCA0, end +0xCA4, apply 0x227150
    constexpr uint32_t kFnCamLerp4Process = 0x00226D40u;    // the fourth timed lerp (set up by 0x226AF0, values +0xCB8 / +0xCBC): start +0xCB0, end +0xCB4
    // ==== [cleanup7] end ====
    // ---- cleanup4 block (debug / input files: sa_aimbar, sa_bugshot, sa_camtrace, sa_controls, sa_dbgoverlay, sa_diag,
    // sa_glyphs, sa_jitterrec, sa_photo, src/debug). Values copied unchanged from those files; each looked up with
    // tools/guestfn.py (2026-11-28). ----
    // The lowest guest address the host's RAM readers accept (below it: the EE kernel area, never game data).
    constexpr uint32_t kGuestRamLow = 0x00100000u;
    // $gp of the game (startup: lui a0, 0x67; addiu a0, a0, -0x4F10). CONFIRMED SA_TEXT_PROMPTS_ADDRESSES.md:37; named kGp in 4 files.
    // Several globals are written as kGp +/- an offset (CDraw aspect +0xFC, CStreaming bytes -0x42E8 / +0xD1C).
    constexpr uint32_t kGp = 0x0066B0F0u;
    constexpr uint32_t kCutsceneLoadStatus = kGp + 0xF80u; // 0 none, 2 a cutscene is loaded (CUTSCENE.NM is the overlay). disassembly 0x27DD9C, 0x304838
    // The entity pools: CPool* at $gp + off (+0 elements, +4 flag bytes with bit 7 = free, +8 size). The element size of the
    // building and the dummy pool is 0x38 (56) bytes, NOT 64: read live (vtable pattern of the elements at a 56-byte step, ~10100
    // used of 16000 buildings); sa_rwcheck, sa_lodlights, sa_lodcheck and sa_foliage index them with this one constant.
    constexpr uint32_t kPoolVehicle = kGp + 0x82Cu, kPoolBuilding = kGp + 0x830u, kPoolObject = kGp + 0x834u, kPoolDummy = kGp + 0x838u;
    constexpr uint32_t kBuildingElementSize = 0x38u; // buildings and dummies
    constexpr uint32_t kVehicleElementSize = 0xA80u, kObjectElementSize = 0x19Cu;
    // CDraw's aspect ratio (float, $gp + 0xFC). Named kDrawAspect in sa_aimbar / sa_dbgoverlay ("CDraw's aspect ratio").
    constexpr uint32_t kDrawAspect = kGp + 0xFCu;
    // CWorld::Players[0].m_pPed (CPlayerInfo array, stride 0x1BC): the player's CPed *, null while loading. CONFIRMED
    // SA_TRAINER_ADDRESSES.md:27-28, VERIFIED sa_cleo_memshim.cpp (PC 0xB7CD98).
    constexpr uint32_t kPlayersPed = 0x007095D0u;
    // CPlayerInfo::m_pRemoteVehicle: the remote-controlled vehicle the player steers (the toys of Zero's missions), 0 without one. Source: live
    // 2026-12-17 (0 before GIVE_REMOTE_CONTROLLED_MODEL_TO_PLAYER, the new plane's pointer after it).
    constexpr uint32_t kPlayerRemoteVeh = kPlayersPed + 0xACu;
    // Who made a person / a vehicle, u8: 1 the game for the streets, 2 a script; a vehicle also 3: a parked one. Source: live 2026-12-16 (a car and a person of a
    // script before and after MARK_..._AS_NO_LONGER_NEEDED: 2, then 1; the traffic: 1).
    constexpr uint32_t kPedMadeBy = 0x4BCu, kVehMadeBy = 0x4ACu;
    // CPlayerInfo: for how many ms the player's vehicle has been in the air; the game pays for a stunt by it. Source: live 2026-12-16 (runtime observation, car
    // held 25 m up): counts ms, 0 as soon as it stands.
    constexpr uint32_t kPlayerAirMs = kPlayersPed + 0x12Cu;
    // float[3], where that flight began; the way from there to the landing is what it pays for. Source: live 2026-12-16 (RAM searched for the place of a car that was
    // moved twice while in the air). float[3] before it: where the vehicle is now.
    constexpr uint32_t kPlayerAirFrom = 0x006B3460u;
    // TheCamera (CCamera). CONFIRMED SA_CAMERA_AIM_ADDRESSES.md:17 (CCamera::Process is passed a0 = this).
    constexpr uint32_t kTheCamera = 0x006FE530u;
    // TheCamera.LODDistMultiplier (float). guestfn.py: named kLodDistMult in sa_camtrace / sa_drawdist / sa_foliage.
    constexpr uint32_t kLodDistMult = 0x006FE620u;
    // CPools::ms_p*Pool (CPool *: objects +0, flags +4, size +8). CONFIRMED SA_TRAINER_ADDRESSES.md:261-265 ($gp + 0x828 ..).
    constexpr uint32_t kPedPoolPtr = 0x0066B918u, kVehPoolPtr = 0x0066B91Cu, kBldPoolPtr = 0x0066B920u, kObjPoolPtr = 0x0066B924u,
                       kDummyPoolPtr = 0x0066B928u;
    // CPed::m_pTargetedObject on the console: the CEntity the player's aim locked on, 0 = free aim. guestfield.py ped 0x75C
    // (kPedLockTarget in sa_aimbar / sa_controls / sa_trainer_world, live-checked there).
    constexpr uint32_t kPedLockTarget = 0x75Cu;
    // [sa] CARS9: the vehicle pool's entry size; CEntity +0x18 its RwObject (a vehicle's RpClump), +0x22 its model index (u16).
    // Stride and +0x18: sa_rwcheck.cpp kPools / its CEntity notes (read from the EE code and a live game); +0x22: guestfield.
    constexpr uint32_t kVehPoolStride = 0xA80u, kEntRwObject = 0x18u, kEntModelIndex = 0x22u;
    // [sa] Lua vehicle.colours: CVehicle m_nPrimaryColor (u8, +0x43C) and m_nSecondaryColor (+0x43D); guestfield vehicle 0x43C, memshim table (VERIFIED).
    constexpr uint32_t kVehColours = 0x43Cu;
    // [sa] CARS9: RenderWare 3 RwFrame as the PS2 build lays it out (RpClump +4: its root frame): +0x10 the modelling matrix
    // (RwMatrix: right +0, flags +0xC, up +0x10, at +0x20, pos +0x30), +0x50 the LTM (same layout), +0x98 first child, +0x9C
    // next sibling. Checked live 2026-11-29 (voodoo stand-in: the modelling positions read back as the DFF's frame list).
    constexpr uint32_t kClumpFrame = 0x4u, kFrameModelling = 0x10u, kFrameLtm = 0x50u, kFrameChild = 0x98u, kFrameNext = 0x9Cu;
    // A person's bones: the first atomic (its RpClump's list at +8, the link inside the atomic at +0x40) holds its RpHAnimHierarchy at the
    // offset in kHAnimInSkin: +4 how many nodes, +8 their matrices (world, 0x40 bytes each, position +0x30), +0x10 their ids (16 bytes each).
    // Until the person is drawn they are the last drawn frame's. Disassembly 2026-12-17 of CPed::GetBonePosition 0x19DEB0, 0x110C80,
    // 0x3746B0, 0x39E528; kBoneHead: checked live.
    constexpr uint32_t kClumpAtomics = 0x8u, kAtomicLink = 0x40u, kHAnimInSkin = 0x006010C4u, kBoneHead = 5u;
    constexpr uint32_t kRwMatrixIdentityFlag = 0x00020000u; // rwMATRIXINTERNALIDENTITY in RwMatrix.flags (+0xC)
    // [sa] FIX2: RwFrame +0xA0 its root frame, +0xB8 the node-name plugin's name (char[24], NUL-terminated: the DFF's frame name).
    // Checked live 2026-11-29 (buffalo's model clump read back "buffalo", "wheel_rf_dummy", "chassis_dummy" there).
    constexpr uint32_t kFrameName = 0xB8u, kFrameNameLen = 24u;
    // [sa] CARS9 frame fix eviction: CBaseModelInfo +8 its reference count (u16; the vehicles of it hold one each: trainer
    // modreload, sa_drawdist's held-model report), +0x1C a vehicle's RpClump (sa_moddraw guestStateOf). CStreamingInfo (12 bytes per
    // id, table in sa_wideids.h): byte +6 = load state (low 3 bits, 1 = loaded) | flags (0xF8: game / mission / keep; sa_drawdist).
    constexpr uint32_t kMiRefs = 0x8u, kMiVehClump = 0x1Cu, kStreamInfoStride = 12u, kStreamInfoState = 6u;
    // CGame::currArea: the interior id (0 = outside). guestfn.py: named kCurrArea = CGame::currArea in 5 files (no research row).
    constexpr uint32_t kCurrArea = 0x0066B868u;
    // CTimeCycle's extra colour set (the scripts switch it on inside many interiors: a second colour set blended over the weather's).
    // kExtraColourOn ($gp+0x904, word, 1 = on) and kExtraColourInter ($gp+0x908, float 0..1, the blend); 0x27AD90 (stop, a0 = 0: both
    // cleared at once) and 0x27AD30 (start) are the two functions that write them. Read in CTimeCycle::Update (0x2781E0) at 0x279F2C;
    // checked live 2026-12-12: both on / 1.0 in the start save's house (area 9) and still after a trainer jump outside.
    constexpr uint32_t kExtraColourOn = 0x0066B9F4u, kExtraColourInter = 0x0066B9F8u;
    // CClock::ms_nGameClockHours / Minutes (bytes). CONFIRMED SA_TRAINER_ADDRESSES.md:79-80.
    constexpr uint32_t kClockHours = 0x0066B7ACu, kClockMinutes = 0x0066B7B0u;
    // CTimer::m_snTimeInMilliseconds. VERIFIED SA_SCRIPT_ENGINE_ADDRESSES.md:26 ($gp + 0x924).
    constexpr uint32_t kTimerMs = 0x0066BA14u;
    // CTimer::m_FrameCounter. VERIFIED sa_cleo_memshim.cpp:93 (PC 0xB7CB4C).
    constexpr uint32_t kFrameCounter = 0x0066BA38u;
    // The front end / pause menu is up (byte, 0 -> 1 when the pause menu opens). guestfn.py: kMenuActive in sa_controls /
    // sa_mapmenu (sa_timing calls it kUserPause).
    constexpr uint32_t kMenuActive = 0x0066BA3Cu;
    constexpr uint32_t kMenuPage = 0x006FFAB1u; // FrontEndMenuManager's page (a byte): 5 Map (the pause menu opens on it), 0 Stats. Live check, menu tabs
    // CRenderer::ms_fFarClipPlane (float) and the visible entity / LOD list counts. guestfn.py: named in sa_camtrace,
    // sa_drawdist, sa_limits, sa_foliage.
    constexpr uint32_t kFarClipPlane = 0x0066B99Cu, kNumVisible = 0x0066B9A0u, kNumVisibleLods = 0x0066B9A4u;
    // CPad::Pads[0].DisablePlayerControls (byte, pad +0x6E). guestfn.py: kPad0DisableControls in sa_controls.cpp.
    constexpr uint32_t kPad0DisableControls = 0x00700BAEu;
    // CHud's help box text (256 bytes; an empty string: no box). Source: CHud::DrawHelpMessage.
    constexpr uint32_t kHelpMessage = 0x007C2F90u;
    // [sa] STEADYCAM: CPad::Pads[0] and its right stick / L2 / R2 words (SA_CAMERA_AIM_ADDRESSES.md 4.1; the offsets from a
    // live peek 2026-12-07, tools/steadycam_check.py: the button table in 4.2 of that note is wrong for L2 / R2).
    constexpr uint32_t kPad0 = 0x00700B40u;
    constexpr uint32_t kPadRightStickX = 0x04u, kPadRightStickY = 0x06u, kPadL2 = 0x0Au, kPadR2 = 0x0Eu;
    // TheCamera.m_fCamShakeForce (float): CCamera::Process adds rand() x (force - age) to the camera position
    // (disassembly 0x21DD68..0x21DE74).
    constexpr uint32_t kCamShakeForce = 0x12Cu;
    // [sa] AIMRELEASE: TheCamera byte: a follow camera that starts over keeps its angles instead of going behind the player.
    // Cleared at the start of every CCamera::CamControl (0x214F08), read by Process_FollowPed 0x207ED0 / the vehicle camera 0x209C90.
    constexpr uint32_t kCamKeepAngles = 0x28u;
    // The CCheat byte "full weapon aiming while driving", and CTaskSimpleGangDriveBy's vtable. guestfn.py: sa_controls.cpp
    // (docs/PS2RECOMP_PATCHES.md drive-by row).
    constexpr uint32_t kDriveByCheat = 0x0088D749u, kDriveByVtbl = 0x0065EC20u;
    constexpr uint32_t kUseGunVtbl = 0x0065EE40u; // the task of a person on foot who holds a gun up or fires it (seen live in CPedIntelligence's sixth slot)
    // CTaskSimpleGangDriveBy::MakeAbortable(task, ped, priority, event): vtable +0x20; blends task +0x2C (the arm animation)
    // out and sets +8 (finished). guestfn: function start; read from the vtable and the disassembly, live check 2026-12-08
    constexpr uint32_t kFnDriveByMakeAbortable = 0x00410260u;
    // Functions (guestfn.py: function starts in game/sa/functions.csv).
    constexpr uint32_t kFnCameraProcess = 0x0021C780u;  // CCamera::Process (SA_CAMERA_AIM_ADDRESSES.md: called from the main loop)
    constexpr uint32_t kFnCamProcess = 0x00201AC0u;     // CCam::Process (named in sa_controls / sa_trainer)
    constexpr uint32_t kFnFindLockOn = 0x001A4260u;     // the player's lock-on target search (sa_controls.cpp A2/C3)
    constexpr uint32_t kFnFindNextLockOn = 0x001A4E30u; // the next lock-on target (sa_controls.cpp A2/C3)
    constexpr uint32_t kFnFontPrintString = 0x002A6E20u;   // CFont::PrintString(x, y, text). CONFIRMED SA_TEXT_PROMPTS_ADDRESSES.md:21
    constexpr uint32_t kFnFontGetNumberLines = 0x002A6FD0u; // CFont::GetNumberLines(x, y, text) (sa_glyphs.cpp)
    constexpr uint32_t kFnFontProcessString = 0x002A6FF0u;  // the CFont line processor (print, text in a1, x, y) (sa_glyphs.cpp)
    constexpr uint32_t kFnFontGetTextRect = 0x002A7720u;    // CFont::GetTextRect(rect *, x, y, text in a1) (sa_glyphs.cpp)
    constexpr uint32_t kFontScaleX = 0x007C2314u; // CFont's details of the text drawn next: colour at 0x7C2310, then the scale (x, y). guestfn: .data / .bss; disassembly 2026-12-16 (0x2A66A0)
    constexpr uint32_t kFnFontGetStringWidth = 0x002A78A0u; // CFont::GetStringWidth. CONFIRMED SA_TEXT_PROMPTS_ADDRESSES.md:22
    // Who prints what (sa_hudscript.cpp). Source of all: disassembly 2026-12-16; function starts by guestfn.
    constexpr uint32_t kFnFontPrintLine = 0x002A66A0u;   // CFont's one line (start, end, x $f12, y $f13, space $f14), called by the line processor
    constexpr uint32_t kRaFontLineWrapped = 0x002A734Cu; // ... its return address there: a line that was wrapped
    constexpr uint32_t kRaFontLineLast = 0x002A7534u;    // ... and the string's last line
    constexpr uint32_t kFontJustify = 0x007C2328u;       // byte; the next two also
    constexpr uint32_t kFontCentre = 0x007C2329u;
    constexpr uint32_t kFontRightJustify = 0x007C232Au;
    constexpr uint32_t kFontWrapX = 0x007C2338u;         // float: where a left-aligned line wraps
    constexpr uint32_t kRaScriptTextPrint = 0x002AED4Cu; // return address of PrintString in the draw of the script's 96 texts (0x2AEB60)
    constexpr uint32_t kFnScriptMenuDraw = 0x0052CE00u;  // the script's menus (CREATE_MENU), drawn from 0x52C3F0(-99)
    constexpr uint32_t kScriptMenuDrawEnd = 0x0052E220u;
    constexpr uint32_t kFnCountersDraw = 0x002AD960u;    // the mission's timer and its four counters, called by the HUD's draw
    constexpr uint32_t kCountersDrawEnd = 0x002ADE60u;
    constexpr uint32_t kFnDrawBar = 0x002B0B00u;         // a progress bar (x $f12, y $f13, percent $f14, width $a0, height $a1)
    constexpr uint32_t kFnDrawScriptSprites = 0x001F87D0u; // the script's sprites and rectangles ($a0: before the fade or after it)
    constexpr uint32_t kScriptSprites = 0x006FADE0u;       // their table: type u32, when u8 @4, left, top, right, bottom, angle (floats) @8
    constexpr uint32_t kScriptSpriteSize = 0x3Cu, kScriptSpriteCount = 128u;
    // ---- end cleanup4 block ----
    // CPhysical proof bits (byte +0x42 of a ped / vehicle / object; the PC layout's physicalFlags bits 18-23): bullet 0x04, fire
    // 0x08, collision 0x10, melee 0x20, explosion 0x80. Live check 2026-11-29: the script command 02AB SET_CHAR_PROOFS
    // player 1 1 1 1 1 changed only this byte of CJ (0x00 -> 0xBC) and 0 0 0 0 0 put it back (sa_trainer.cpp god mode).
    constexpr uint32_t kPhysProofs = 0x42u;
    constexpr uint8_t kPhysProofsAll = 0xBCu;
    // The two kills the proofs do not stop (2026-11-29, SA_WATCH on CJ's health = 0 with SA_WATCH_STACK, then disassembly):
    // the event handler's response to event type 35 (the death event a vehicle blowing up gives each occupant): (response
    // state: +0 the ped, event, ..): health = 0, then the die task (or, on a bike / quad, 0x3F8AB0). guestfn: function start,
    // one caller (0x3EF450, the event response switch: jump table 0x650DF0 entry 35)
    constexpr uint32_t kFnDeathEventResponse = 0x003F9EE0u;
    // CEventGroup::Add (group = the ped's intelligence +0x68, event, flag): 219 call sites. guestfn: function start
    constexpr uint32_t kFnEventGroupAdd = 0x003ED7C0u;
    // return address of the Add in SET_CHAR_HEALTH (0223) with 0: script command group 5 (0x30BEA0) makes a die task, wraps
    // it in a script command event (0x3E8FE0) and adds it to the ped's events at 0x30C8E8. guestfn: inside fn_0030BEA0
    constexpr uint32_t kSetHealthZeroAddRa = 0x0030C8F0u;
    constexpr uint32_t kPedIntelligence = 0x4B4u, kIntelEventGroup = 0x68u; // CPed -> CPedIntelligence *, its CEventGroup
    // [sa] CARS10: CStreaming::ms_streamingBufferSize ($gp + 0xD54). The streaming init (ovl_fileload 0x8943F4..0x894434) rounds the
    // biggest archive directory entry (sectors) up to even, allocates that many sectors (0x894414, -> $gp + 0xD58) and stores HALF of
    // it here (two channel buffers; one entry bigger than a half takes both).
    constexpr uint32_t kStreamingBufferHalf = kGp + 0xD54u;
    // [sa] missingfile: the RenderWare CD file layer (the rwfopen / rwfexist / rwfread ... table that fn_00112E50 installs at
    // RwOsGetFileInterface() 0x825074; read from the disassembly with tools/eedis.py, 2026-11-29).
    namespace cdfile
    {
        // the CD file open (name) -> file or 0 (0 only when its free list is empty). Builds the path (fn_00112390: kCdRoot +
        // name, upper case and '/' -> '\' back to a ':', then ";1"), looks it up in kCdKnownFiles, else searches the disc
        // (sceCdDiskReady, sceCdSearchFile layer 0 / 1, printf "Cannot find %s on CD", DelayThread 1 s) for ever. guestfn:
        // function start, one caller (0x1125F0, the table's rwfopen, which returns its value as is)
        constexpr uint32_t kFnOpen = 0x00112450u;
        constexpr uint32_t kRoot = 0x00679520u;         // the CD root string (fn_00112380 strcpy's it; bss)
        constexpr uint32_t kVersion = kGp - 0x6598u;    // ";1" (fn_00112390's last strcat, 0x664B58 in .data)
        constexpr uint32_t kKnownFiles = 0x00679560u;   // {CKeyGen key of the path, lsn, size} x 0x118, filled by fn_001122E0
        constexpr uint32_t kKnownCount = kGp + 0xECu;   // their count
        // CTxdStore::LoadTxd(slot, file name): do RwStreamOpen(rwSTREAMFILENAME, rwSTREAMREAD, name) while (it is 0); then
        // LoadTxd(slot, stream) 0x301020, RwStreamClose; returns the bool (0 after the loop when the stream is 0). guestfn:
        // function start; callers: CLEO / scm LOAD_TXD_DICTIONARY, the loaders in ovl_init / ovl_fileload
        constexpr uint32_t kFnTxdLoadByName = 0x00300F90u;
    }
} // namespace gtasa::addr

// ==== [cleanup5 world-render] the world / render files' addresses (stage 4, 2026-11-28) ==========================
// Moved from sa_drawdist / sa_limits / sa_lodlights / sa_population / sa_popspawn / sa_foliage / sa_overrides .cpp with
// their names and values unchanged; every value looked up with tools/guestfn.py (no WRONG / STALE value; each kFn* a
// function start). A file reads its own namespace with `using namespace ::gtasa::addr::worldrender::<file>` (which brings `world`).
namespace gtasa::addr::worldrender // (one namespace for the block: `using namespace gtasa::addr` elsewhere does not see drawdist / limits ...)
{
    // SLUS_209.46 globals used by several of these files (same name and value in each file before)
    namespace world
    {
        using ::gtasa::addr::kCameraMatrix;
        constexpr uint32_t kGp = 0x0066B0F0u;           // $gp, the small-data base (guestfn.py: CONFIRMED, set in crt0)
        constexpr uint32_t kCamMatrix = kCameraMatrix;  // TheCamera's matrix: right, forward, up, position (16 bytes each)
        constexpr uint32_t kTimeStep = kTimerTimeStep;  // CTimer::ms_fTimeStep (1.0 = 20 ms; 1.6667 = one PS2 frame at 30 fps)
        constexpr uint32_t kPlayerPed = 0x007095D0u;    // CWorld::Players[0].m_pPed (guestfn.py: CONFIRMED)
        constexpr uint32_t kLodDistMult = 0x006FE620u;  // TheCamera.LODDistMultiplier (float)
        constexpr uint32_t kGenDist = 0x006FE624u;      // TheCamera.GenerationDistMultiplier (float)
        constexpr uint32_t kFarClipPlane = 0x0066B99Cu; // CRenderer::ms_fFarClipPlane (float)
        // the renderer's visible entity list counts (lists at wideids::kVisList / kLodList, 0x703BC0 / 0x704B80 originally)
        constexpr uint32_t kNumVisible = 0x0066B9A0u, kNumVisibleLods = 0x0066B9A4u;
        constexpr uint32_t kMainHeap = 0x0066CC80u;  // CMemoryHeap: +0 start, +4 end, +0x18 first free, +0x20 free list end
        constexpr uint32_t kSmallHeap = 0x0066CCD0u; // small blocks (<= 0x800), 2.3 MB inside the main heap
        constexpr uint32_t kRwInstances = 0x007FE970u; // CStreaming::ms_rwObjectInstances (CLinkList<CEntity*>)
        // (cleanup F1) the return pad of host -> guest calls is ::gtasa::addr::kTrainerReturnPad (one name per address)
    }
    namespace drawdist // was in sa_drawdist.cpp
    {
        using namespace world;
        constexpr uint32_t kFnConstructRenderList = 0x0026F490u;
        constexpr uint32_t kFnAddEntityToRenderList = 0x00271130u;
        constexpr uint32_t kFnAddToLodRenderList = 0x00273CF0u;
        constexpr uint32_t kFnSetFarClipPlane = 0x0033DC08u; // RwCameraSetFarClipPlane(camera, far)
        constexpr uint32_t kFnHeapFreeCore = 0x0010D2C0u; // CMemoryHeap free (heap, payload): coalesce + sorted free-list insert
        constexpr uint32_t kFnHeapAlloc = 0x0010CED0u; // CMemoryHeap try-allocate (heap, size): payload or 0
        constexpr uint32_t kFnStreamRead = 0x00300050u; // CDSTREAM client read(channel, dest, lsn, size): the IOP fills dest
        constexpr uint32_t kFnMoveMemory = 0x00100FD0u; // CMemoryMgr::MoveMemory(ptr): the exhausted handler's compaction call
        // [sa] FREEZE: the allocators' lock pair (eedis 2026-11-29: `j WaitSema` / `j SignalSema`, a0 = *(gp+0xA4), the heap semaphore;
        // guestfn: called from the 14 CMemoryMgr functions 0x1005E0..0x101BE0, e.g. free 0x1018E0 and MoveMemory 0x100FD0)
        constexpr uint32_t kFnHeapLock = 0x00100230u;
        constexpr uint32_t kFnHeapUnlock = 0x00100240u;
        constexpr uint32_t kGpHeapSemaOffset = 0xA4u; // the heap semaphore's id at gp+0xA4 (`lw $a0, 0xa4($gp)` before each lock call)
        constexpr uint32_t kMainHeapObj = kMainHeap, kSmallHeapObj = kSmallHeap; // the CMemoryHeap objects (sa_limits' names in world)
        constexpr uint32_t kRaTimeCycleFarClip = 0x00246840u; // its call with the time cycle's far clip (render loop)
        constexpr uint32_t kFnDeleteBehindCamera = 0x002C5C20u; // CStreaming::DeleteRwObjectsBehindCamera(size)
        constexpr uint32_t kFnRemoveLeastUsed = 0x002C5260u; // CStreaming::RemoveLeastUsedModel(flags): true if one went
        constexpr uint32_t kFnMakeSpaceFor = 0x002C5670u; // CStreaming::MakeSpaceFor(size)
        // the heap-exhausted handler's calls from the allocators (CMemoryMgr malloc / operator new variants 0x1005E0..0x101A00,
        // e.g. 0x101788 in 0x101700) when the heap is full: return addresses below this
        constexpr uint32_t kAllocatorCodeEnd = 0x00102000u;
        constexpr uint32_t kFnHeapExhausted = 0x00244530u; // what the allocators call after 10 tries that freed too little
        using ::gtasa::addr::kFnRequestModel; // CStreaming::RequestModel(id, flags) (cleanup F1: one name per address)
        using ::gtasa::addr::kFnRemoveModel;  // CStreaming::RemoveModel(id)
        constexpr uint32_t kLodDistScale = 0x0066659Cu; // CRenderer::ms_lodDistScale (float)
        constexpr uint32_t kNumInvisible = 0x0066B9A8u; // list at wideids::kInvList (0x705C40 original, bounded 149 -> 300)
        constexpr uint32_t kLodListPtr = 0x0066B9BCu; // next free {entity, distance} in the scratchpad/relocated LOD list
        constexpr uint32_t kMemUsed = 0x0066BE0Cu; // CStreaming::ms_memoryUsed
        constexpr uint32_t kMemAvailable = 0x00666E08u; // CStreaming::ms_memoryAvailable
        // CStreaming loaded list: pointers to its two sentinel CStreamingInfo nodes (walked prev from the end by RemoveLeastUsedModel
        // 0x2C5260 and RemoveReferencedTxds 0x2C6E60: `lw 0xD08/0xD0C($gp)`, disassembly; +0 next / +2 prev are s16 ids)
        constexpr uint32_t kLoadedListStart = kGp + 0xD08u, kLoadedListEnd = kGp + 0xD0Cu;
        constexpr uint32_t kFnColStoreRemoveCol = 0x0039F3F0u; // CColStore::RemoveCol(slot): its only caller is CStreaming::RemoveModel 0x2C1840 (guestfn; disassembly)
        constexpr uint32_t kFnColRemoveVolumes = 0x0012C2C0u; // CColModel::RemoveCollisionVolumes(col): frees +0x2C, clears it (disassembly; RemoveCol's callee)
        constexpr uint32_t kFnColFileParse2 = 0x003C7B20u, kFnColFileParse1 = 0x003C7D70u; // LoadCollisionModel of a COL2 ($a2 = CColModel) / COL1 ($a1) entry (disassembly; guestfn)
        constexpr uint32_t kRaColFileParse2 = 0x003C7A88u, kRaColFileParse1 = 0x003C7AA0u; // their return addresses in CFileLoader::LoadCollisionFile 0x3C78A0 (disassembly)
        constexpr uint32_t kColPoolPtr = kGp + 0x1224u; // CColStore pool: +0 objects (0x2C B: +0x22/+0x24 s16 model id range), +4 flags; CColStore::RemoveCol 0x39F3F0
        constexpr uint32_t kTxdPoolPtr = kGp + 0xF64u; // CTxdStore pool: +0 objects (12 B: refs s16 at +4), +4 flags (0x80 free); CTxdStore::GetNumRefs 0x301600
        constexpr uint32_t kFnLinkListInit = 0x00292980u; // CLinkList<AlphaObjectInfo>::Init(list, n): new[] of n 20-byte links
        constexpr uint32_t kFnLinkListInsert = 0x00292B10u; // InsertSorted(list, info): NULL when the free list is empty
        constexpr uint32_t kAlphaEntityList = 0x007B76E0u; // CVisibilityPlugins::m_alphaEntityList (200 in the game)
        constexpr uint32_t kAlphaUnderwaterList = 0x007B7740u; // m_alphaUnderwaterEntityList (100)
        constexpr uint32_t kAlphaList3 = 0x007B77A0u; // third CVisibilityPlugins alpha list (50)
        constexpr uint32_t kFnOperatorNewArray = 0x00101A00u;
        constexpr uint32_t kRaRwInstancesNew = 0x00895F40u; // CLinkList<CEntity*>::Init (0x895F10, ovl_fileload) -> new[]
    }
    namespace limits // was in sa_limits.cpp
    {
        using namespace world;
        constexpr uint32_t kFnMalloc = 0x0054D7E0u; // newlib malloc
        // CPlaceable's matrix links (issue 49), read in InitMatrixArray and the two allocators: a free and a "may be taken back"
        // list, each a head and a tail link (+0x44 previous, +0x48 next)
        constexpr uint32_t kFnInitMatrixArray = 0x0025FE20u;
        constexpr uint32_t kFnRemoveMatrix = 0x002601B0u; // CPlaceable::RemoveMatrix
        constexpr uint32_t kMatrixFreeHead = 0x007019F0u;
        constexpr uint32_t kFnHeapInit = 0x0010CD50u; // CMemoryHeap::Init(heap, ptr, size, small)
        // return addresses of the entry info node's operator new (0x232E30) in its only two callers, CPhysical::Add (0x24BB00) and
        // RemoveAndAdd (0x24BEC0): guestfn's callers and the generated code (issue 49)
        constexpr uint32_t kRaPhysicalAdd = 0x0024BCC0u, kRaPhysicalRemoveAndAdd = 0x0024C154u;
        // CReferences: who points at which entity, so that the pointers are cleared when it is deleted. Read in the disassembly and checked in
        // the memory of games that had stopped (2026-12-16): 2250 places of 8 bytes {next, address of the pointer}
        constexpr uint32_t kFnVehKindNew = 0x002901D0u; // CPool<CVehicleStructure>::New (pool at $gp + 0x9C4, 0x440 bytes each), called by CVehicleModelInfo::SetClump 0x28D3D0 only; made with 20 places by ovl_fileload 0x894BE4
        constexpr uint32_t kFnRefsInit = 0x002EB760u;  // CReferences::Init: links the places into the free list
        constexpr uint32_t kRefsFree = kGp + 0xECCu;   // the free list's first; 0: 0x2EB8E0 (RegisterReference) returns without a word
        constexpr uint32_t kRefsPlaces = 2250u, kRefBytes = 8u;
        constexpr uint32_t kRaHeapMalloc = 0x00100288u; // the two calls in CMemoryMgr::Init (0x100250)
        constexpr uint32_t kRaHeapInit = 0x001002A0u;
        constexpr uint32_t kPs2HeapSize = 0x01755700u; // 0x2000000 - 0x8AA900
        constexpr uint32_t kFnIsPedPointerValid = 0x0019CD00u;
        constexpr uint32_t kFnFindPlayerPed = 0x00264040u;
        constexpr uint32_t kFnAddTxdSlot = 0x00300D50u; // CTxdStore::AddTxdSlot(name)
        constexpr uint32_t kFnRemoveTxd = 0x003013C0u; // CTxdStore::RemoveTxd(slot)
        constexpr uint32_t kRaRemoveHalfTxd = 0x002C1BDCu; // RemoveModel: RemoveTxd of a dictionary of which only the first half is read
        constexpr uint32_t kFnTexDictForAll = 0x00346750u; // RwTexDictionaryForAllTextures(dict, callback, data)
        constexpr uint32_t kFnIplFilePatches = 0x0058C800u; // [sa] MODELS/CINFO.BIN's patches for the text IPL just read (entity list)
        constexpr uint32_t kFnIplArrayNew = 0x004DD2B0u; // [sa] IplEntityIndexArrays: a new array for (count) entities -> its index
        constexpr uint32_t kFnIplArrayGet = 0x004DD300u; // [sa] index -> array
        constexpr uint32_t kIplFileNumber = kGp + 0x1978u, kIplArrayCount = kGp + 0x14BCu; // [sa] running number of the text IPL file; entity arrays made so far
        constexpr uint32_t kIplArrays = 0x00858410u; // [sa] u32[40], other data right behind it
        constexpr uint32_t kFnLinkListForAll = 0x003790D8u; // [sa] RpClumpForAllAtomics-style walk: head a0, first node at a0+8, node = object + 0x40, callback a1(object, a2)
        constexpr uint32_t kInstances = kRwInstances; // CStreaming::ms_rwObjectInstances (CLinkList<CEntity*>)
        constexpr uint32_t kKeyGenTable = 0x00626330u; // CKeyGen's CRC table (256 u32)
    }
    namespace lodlights // was in sa_lodlights.cpp
    {
        using namespace world;
        constexpr uint32_t kFnRegister = 0x002993F0u; // CCoronas::RegisterCorona
        constexpr uint32_t kFnRender = 0x00297040u; // CCoronas::Render
        constexpr uint32_t kFnUpdate = 0x00296ED0u; // CCoronas::Update (fades, frees)
        constexpr uint32_t kFnReflections = 0x00297E00u; // CCoronas::RenderReflections
        constexpr uint32_t kFnSunRender = 0x002983F0u; // sun / headlight line drawing (reads the table)
        constexpr uint32_t kFnUpdateCoors = 0x00299AE0u; // CCoronas::UpdateCoronaCoors
        constexpr uint32_t kFnCoronaPair = 0x00299C30u; // registers / reads entries (two RegisterCorona calls)
        constexpr uint32_t kFnInit = 0x00299270u; // CCoronas::Init
        constexpr uint32_t kFnCoronaUpdateOne = 0x002969B0u; // CRegisteredCorona::Update(entry)
        constexpr uint32_t kFnProcessLights = 0x0029A040u; // CEntity::ProcessLightsForEntity(entity)
        constexpr uint32_t kFnVehPreRender = 0x00167E00u; // vehicle PreRender (lights, 2dfx)
        constexpr uint32_t kCoronas = 0x007BFAB0u;
        constexpr uint32_t kCoronaTex = 0x007BFA80u; // coronastar
        constexpr uint32_t kEffectStore = 0x007A6E70u;
        constexpr uint32_t kCamMatrixPtr = 0x006FE544u, kCamPos = 0x006FE534u; // TheCamera's matrix / placement
    }
    namespace population // was in sa_population.cpp
    {
        using namespace world;
        constexpr uint32_t kFnPopulationUpdate = 0x001A84E0u; // CPopulation::Update (spawn ring)
        constexpr uint32_t kFnManagePed = 0x001A8CF0u; // per-ped removal distance check
        constexpr uint32_t kFnAddToPopulation = 0x001AA4A0u; // CPopulation::AddToPopulation(min, max, minClose, maxClose)
        constexpr uint32_t kFnGenerateOneCar = 0x001C0640u; // CCarCtrl::GenerateOneRandomCar
        constexpr uint32_t kFnRemoveVehicle = 0x001C5D80u; // CCarCtrl::PossiblyRemoveVehicle(vehicle)
        constexpr uint32_t kFnVisCamera = 0x00291D80u; // CVisibilityPlugins::SetRenderWareCamera (LOD / fade distances)
        constexpr uint32_t kFnCarGenRange = 0x00296080u; // parked car generator range check
        constexpr uint32_t kFnRemovePed = 0x001AC590u; // CPopulation::RemovePed(ped)
        constexpr uint32_t kFnIsOnScreen = 0x00231500u; // CEntity::GetIsOnScreen(entity)
        using ::gtasa::addr::kFnWorldRemove; // CWorld::Remove(entity) (debug: who removes vehicles, `popwatch who`)
        constexpr uint32_t kPedDensity = 0x006650ACu; // CPopulation::PedDensityMultiplier (float)
        constexpr uint32_t kMaxPeds = 0x006650B4u; // CPopulation::MaxNumberOfPedsInUse (int, 25)
        constexpr uint32_t kMaxPedsInt = 0x006650B8u; // ... in interiors (40)
        constexpr uint32_t kCarDensity = 0x00665134u; // CCarCtrl::CarDensityMultiplier (float)
        constexpr uint32_t kMaxCars = 0x00665138u; // CCarCtrl::MaxNumberOfCarsInUse (int, 12)
        // [sa] A traffic car's autopilot (CVehicle + 0x398): +0xC the time it entered its current path curve (ms, CTimer), +0x10 the
        // time it spends on it. fn_001B6760(autopilot, f12) puts a car on its next curve and ends with entered = (int)((float)now -
        // fraction * time on curve) (0x1B6B38); GenerateOneRandomCar does the same for a new car at 0x1C33E0 (vehicle +0x3A4 / +0x3A8).
        // Source: disassembly 2026-11-29 (both read 0x924($gp) = kTimerMs, the curve position is (now - entered) / time, unsigned).
        // Callers of 0x1B6760: 0x1C65A0, 0x1C7610, 0x1CC710. guestfn: function start, no name before this.
        constexpr uint32_t kFnCarCurveSetup = 0x001B6760u;
        constexpr uint32_t kVehAutopilotEntered = 0x3A4u, kAutopilotEntered = 0xCu;
    }
    namespace popspawn // was in sa_popspawn.cpp
    {
        using namespace world;
        constexpr uint32_t kSiteCarSpawn = 0x001C3DD8u; // return address (jal at 0x1C3DD0 + delay slot) of the GetIsOnScreen call in GenerateOneRandomCar
        constexpr uint32_t kSiteCarRemove = 0x001C5ED0u; // ... in PossiblyRemoveVehicle (validation only: the call is skipped while the car is in view)
        constexpr uint32_t kSitePedRemove = 0x001A9098u; // ... in ManagePed: off screen = the ped is removed now, on screen = it is flagged
        // CWorld::GetIsLineOfSightClear(&from, &to, buildings, vehicles, peds, objects, dummies, seeThrough, [sp+0] cameraIgnore) -> 1 clear.
        // Source: disassembly 2026-11-29 - bumps ms_nCurrentScanCode ($gp+0x9BC), sector = floor(x / 50 + 60); 111 call sites (the idle
        // camera's test 0x206C90 calls it with 1,0,0,1,0,0 / 1). guestfn: function start, no name before this.
        constexpr uint32_t kFnLineOfSightClear = 0x0027DFE0u;
    }
    namespace foliage // was in sa_foliage.cpp
    {
        using namespace world;
        constexpr uint32_t kFnSetupVisibility = 0x00271260u; // CRenderer::SetupEntityVisibility(entity, float *distance)
        constexpr uint32_t kCameraPos = 0x00703B80u; // CRenderer::ms_vecCameraPosition: read by SetupEntityVisibility for D
        constexpr uint32_t kFarClip = kFarClipPlane; // CRenderer::ms_fFarClipPlane
        // [sa] far foliage scan. Source: disassembly 2026-11-29 (FOLIAGE_REPORT.md); guestfn: 0x270A00 function start, no name before.
        // CRenderer::ScanWorld (called once from ConstructRenderList 0x26F490): two CWorldScan::ScanWorld (0x593400) calls, the world
        // sectors (50 units) up to 300 (lui 0x4396 at 0x270C48: far corners x 300 / far plane) with ScanSectorList_Sub 0x2725E0, the LOD
        // sectors (200 units) up to the far plane with 0x272B60.
        constexpr uint32_t kFnScanWorld = 0x00270A00u;
        // The world sectors are physguard::kWorldSectors (0x709970, CWorld::ms_aSectors[120][120], 8 bytes: buildings (single-link list)
        // +0, dummies (double-link list) +4; node: entity +0, next +4; index y * 120 + x, x = floor(px / 50 + 60): ScanSectorList_Sub
        // 0x272780 - 0x2727A8, lui 0x71 / addiu -0x6690). Checked live 2026-11-29 (the wrong 0x70F970 gave entities 3000 units away).
        constexpr uint32_t kScanCode = kGp + 0x9BCu;          // CWorld::ms_nCurrentScanCode (u16); the entity's copy is at +0x2C
        constexpr uint32_t kStreamingDisabled = kGp + 0xCF4u; // u8: ScanSectorList_Sub requests no model while set (0x272898)
        constexpr uint32_t kNoRequestFlag = kGp + 0x8C4u;     // u8: ... nor while this is set (0x2728B4)
        constexpr uint32_t kPriorityFlag = kGp + 0x8C0u, kPriorityCount = kGp + 0xD18u; // u8 / s32: far requests wait while both are set (0x272920)
        constexpr uint32_t kRwCamViewWindow = 0x68u, kRwCamFarPlane = 0x84u; // RwCamera fields ScanWorld reads (0x270A40, 0x270A48)
        using drawdist::kFnAddEntityToRenderList; // (entity, f12 distance): what ScanSectorList_Sub does with a visible entity
        using drawdist::kAlphaEntityList;
        // the transparent-list fade draw (issue #58): the draw callback stored in every alpha-list node. It computes the
        // fade alpha from the node's distance (f12) and the model's draw distance (CBaseModelInfo +0x18) times the
        // camera LODDistMultiplier (0x292334..0x2923d0), then applies it to the atomics (0x290C30). Hooked by
        // alphaDrawHook in sa_foliage.cpp to use the same LODDistMultiplier as the foliage visibility wrapper.
        constexpr uint32_t kFnAlphaDraw = 0x002922B0u; // (entity, f12 distance): the fade alpha of one alpha-list entity
        using population::kFnIsOnScreen;
        using ::gtasa::addr::kFnRequestModel;
        constexpr uint32_t kFnPlantQueue = 0x0048C790u; // queues one location triangle's descriptor (0x54 bytes, plant count u16 at +0x26) for the VU1
        constexpr uint32_t kFnPlantUpdate = 0x004890B0u, kFnPlantStale = 0x0048A5A0u, kFnPlantAdd = 0x0048A7D0u, kFnSphere = 0x0012C4C0u;
        constexpr uint32_t kPlantAddR2 = 0x00667F44u, kPlantFreeHead = 0x0066C428u, kPlantListHeads = 0x008406C0u;
        constexpr uint32_t kSphereRetAddr = 0x0048A500u; // $ra of the jal 0x12C4C0 at 0x48A4F8 (delay slot at 0x48A4FC)
        constexpr uint32_t kPlantPoolBase = 0x008406D0u, kPlantPoolCount = 256u, kPlantTriSize = 0x54u;
        constexpr uint32_t kPlantEntCache = 0x0066C430u; // $gp + 0x1340: list of cached entities: entity +0, location triangle per collision triangle (array) +4, count u16 +8, next +0xC
        constexpr uint32_t kPlantSurfTab = 0x00847A60u, kPlantSurfCount = 0xB2u; // 0x48DB40: surface id -> plant properties (0 = the surface grows nothing)
        constexpr uint32_t kFnPlantRelease = 0x0048B520u; // one location triangle back to the free list (0x48AD80 unlink by +0x50 / +0x4C), its list from the surface (0x48DB40 -> u16) or 0x8406CC; ELF disassembly 2026-11-29
        constexpr uint32_t kFnPlantRender = 0x00489380u;  // CPlantMgr render: walks the 4 lists at kPlantListHeads by +0x4C (sole caller 0x246BA0); ELF disassembly 2026-11-29
    }
    namespace overrides // was in sa_overrides.cpp
    {
        using namespace world;
        constexpr uint32_t kAfterSetupHeap = 0x00545B18u; // _InitSys
        constexpr uint32_t kEndOfHeap = 0x0053B780u; // EndOfHeap (syscall 62)
        constexpr uint32_t kCdReadDvdDualInfo = 0x0051DAF8u; // sceCdReadDvdDualInfo(int *on_dual, u32 *layer1_start)
        constexpr uint32_t kLoadOverlay = 0x003C6990u; // LoadOverlay(const char *name, void *addr)
        constexpr uint32_t kPlayBootMovies = 0x002458A0u; // loads mpeg.nm and plays vcntsc.pss + open1.pss
        constexpr uint32_t kRotateThreadReadyQueue = 0x0053B650u;
        constexpr uint32_t kMovieIdleCall = 0x0089A828u; // jal RotateThreadReadyQueue
        constexpr uint32_t kMovieIdleReturn = 0x0089A830u; // b . - 8 (back to the call)
        constexpr uint32_t kMovieReadLoopReturn = 0x0089A1A8u, kMovieDrainReturn = 0x0089A2C8u;
        constexpr uint32_t kMovieYieldCall = 0x0089A360u; // j RotateThreadReadyQueue (a0 = 2)
        // mpeg.nm's read loop (0x89A090, disassembly tools/eedis.py build/overlays_recomp/mpeg.elf): the yield in its flush
        // wait (videoDecFlush 0x89C230 until it took the end code), and its exit after the end wait (display off 0x899E50,
        // sound stop, return 1; the caller 0x899FE0 then ends the decoder threads, 0x89A710). The end wait leaves for the
        // exit when the decoder state (player struct + kMovieDecoderState, 0x89C1C0) is 3, which the decoder thread writes last.
        constexpr uint32_t kMovieFlushReturn = 0x0089A2A0u, kMovieExitPath = 0x0089A2F0u;
        constexpr uint32_t kMovieDecoderState = 0xA8u; // an OFFSET into the player's mpeg struct, not a guest address
        // newlib functions the host replaces (guestfn.py: each a function start; names from game/sa/sa.toml where it has one,
        // else from the replacement's comment)
        using ::gtasa::addr::kFnRand;                      // rand (sa.toml; cleanup F1: one name per address)
        constexpr uint32_t kFnAtof = 0x0054A340u;          // atof (replaced by saAtof)
        constexpr uint32_t kFnStrtod = 0x00552F30u;        // strtod (saStrtod)
        constexpr uint32_t kFnStrtodf = 0x00552F58u;       // strtodf (sa.toml): saStrtod returns a float when entered here
        constexpr uint32_t kFnStrtodR = 0x00552018u;       // _strtod_r (sa.toml)
        constexpr uint32_t kFnAtan2 = 0x0053B2F0u;         // atan2 (tail-jumps to __ieee754_atan2)
        constexpr uint32_t kFnIeee754Atan2 = 0x00535AE0u;  // __ieee754_atan2 (sa.toml)
        constexpr uint32_t kFnSin = 0x0053A968u;           // sin (sa.toml)
        constexpr uint32_t kFnCos = 0x0053A380u;           // cos (sa.toml)
        constexpr uint32_t kFnFabs = 0x0053A4A8u;          // fabs (sa.toml)
        constexpr uint32_t kFnFloor = 0x0053A4E0u;         // floor (sa.toml)
        constexpr uint32_t kFnAcos = 0x0053B2D8u;          // acos (the guest-vs-host check calls the guest one)
        // the word saRand reads newlib's struct _reent pointer from (the rand state is at +0xB0 of it). guestfn.py: in a gap
        // of the function map (.data); no source names it: named by what the code does
        constexpr uint32_t kRandReentPtr = 0x0062AE88u;
        constexpr uint32_t kElfEntry = 0x00100008u;        // crt0, the ELF entry (guestfn.py: function 0x100008..0x100218)
        // the door-anim start of the simple car task type 0x32E (vtable 0x660630, ctor 0x4395B0 (task, vehicle, door, ...), made by
        // the enter-car complex task 0x42CD00; ProcessPed 0x4397F0 is its only caller): (task, ped). Picks anim 0x180/0x181 for
        // door (task +0x18) 8..11 in 0x439C90, else leaves the anim id unset, then BlendAnimation 0x108020. guestfn: function
        // start, no source names it; ALLOCBISECT disassembly
        constexpr uint32_t kFnCarDoorTaskStartAnim = 0x00439D40u;
    }
    namespace moddraw // was in sa_moddraw.cpp
    {
        using namespace world;
        // CVehicleModelInfo's vtable: a model info is a vehicle's when its first word is this (guestfn.py: .data; only
        // sa_moddraw names it)
        constexpr uint32_t kVehInfoVtbl = 0x0065C310u;
        constexpr uint32_t kFrameCounter = 0x0066BA38u; // CTimer::m_FrameCounter (guestfn.py: VERIFIED, PC 0xB7CB4C)
    }
} // namespace gtasa::addr::worldrender
// ==== [cleanup5 world-render] end =================================================================================

// ==== [cleanupF1] more world / render / vehicle files (follow-up pass, 2026-11-29) ================================
// Moved from the named .cpp with their names and values unchanged; each looked up with tools/guestfn.py (no WRONG /
// STALE value). Shared values use the names above (a file says `using ::gtasa::addr::kX`); a file reads its own block with
// `using namespace ::gtasa::addr::worldrender::<file>`.
namespace gtasa::addr::worldrender
{
    namespace physguard // was in sa_physguard.cpp
    {
        constexpr uint32_t kWorldSectors = 0x00709970u, kRepeatSectors = 0x00725B70u; // diagnostics (`physguard scan`). guestfn: .data / .bss
        constexpr uint32_t kFnCheckCollision = 0x0024F110u; // the collision check the guard wraps. guestfn: function start (18 call sites)
    }
    namespace spawnguard // sa_spawnguard.cpp (2026-12-03, disassembly of AddToPopulation 0x1AA948 and AddPed 0x1ABD90)
    {
        // int, -1 from the ELF and from CPopulation::Initialise (0x1A848C) / mission cleanup (0x1F582C) / gang wars (0x2D1xxx);
        // AddToPopulation (0x1AA948) uses it as the new ped's type when it is > 0 (the PC game's m_AllRandomPedsThisType).
        // guestfn: .data / .bss, $gp - 0x6040
        constexpr uint32_t kAllRandomPedsType = 0x006650B0u;
        // AddPed's switch on the ped type: `pedType - 4 < 28` through the jump table 0x64BDC0; types 0..3, 21 and 32+ land on
        // 0x1AC100, which makes no ped and goes on with $s3 = whatever the caller left there. guestfn: inside fn_001ABD60
        constexpr uint32_t kAddPedNoPed = 0x001AC100u;
        // the active task of a ped's task list (a0 = the intelligence's task manager + 4), 0: none. guestfn: function start, disassembly 2026-12-14
        constexpr uint32_t kFnActiveTask = 0x0045FA90u;
        // a wandering ped looking for somebody to talk to (fn_00458900) asks each neighbour's task, skips a 0, then calls the
        // task's method +0x18 without a check. guestfn: the return address of that first question
        constexpr uint32_t kRaChatNeighbourTask = 0x00458A54u, kTaskTypeMethod = 0x18u;
        // the same five task slots read for their last sub-task: takes the first non-zero one and tail-calls 0x461CF0, which
        // calls the task's method +0x10 (the sub-task) down the chain. guestfn: function start, disassembly 2026-12-19
        constexpr uint32_t kFnSimplestActiveTask = 0x0045FAE0u, kTaskSubTaskMethod = 0x10u, kTaskSlots = 5u;
        // the slot list starts 4 bytes into CPedIntelligence (callers pass intelligence + 4); +0 of that is its CPed *
        constexpr uint32_t kIntelTaskSlots = 4u;
    }
    namespace display // was in sa_display.cpp
    {
        constexpr uint32_t kFnCalcAspect = 0x001130D0u;   // CDraw::CalculateAspectRatio. guestfn: function start
        constexpr uint32_t kFnCameraSize = 0x00111F50u;   // CameraSize(RwCamera *, RwRect *, float viewWindow, float aspect). guestfn: function start
        constexpr uint32_t kFnDerived = 0x0021EDB0u;      // CCamera::CalculateDerivedValues(bool mirrored). guestfn: function start
        constexpr uint32_t kDrawFov = 0x00664B80u;        // CDraw's FOV in degrees ($gp - 0x6570). guestfn: .data / .bss
        constexpr uint32_t kDegToRad = 0x00663B88u;       // the factor CalculateDerivedValues turns it into radians with ($gp - 0x7568). guestfn: .data / .bss
        // CameraSize's callers that pass CDraw's FOV and aspect (return addresses): DoRWStuffStartOfFrame and its variants.
        // guestfn: inside fn_00245F00 (+0xA0) and fn_00246610 (+0x29C / +0x31C / +0x41C)
        constexpr uint32_t kRaFrameStart[4] = {0x00245FA0u, 0x002468ACu, 0x0024692Cu, 0x00246A2Cu};
    }
    namespace skysprites // was in sa_skysprites.cpp
    {
        constexpr uint32_t kFnSprite = 0x0011DA20u; // the sprite draw CClouds::Render calls for the sky discs. guestfn: function start
        // returns into CClouds::Render after its three calls (jal at 0x2EC6F4 / 0x2EC920 / 0x2ECAA4, +8). guestfn: inside fn_002EC240
        constexpr uint32_t kRaDiscs[3] = {0x002EC6FCu, 0x002EC928u, 0x002ECAACu};
    }
    namespace timecyc // was in sa_timecyc.cpp
    {
        constexpr uint32_t kFnTimeCycleUpdate = 0x002781E0u; // CTimeCycle::Update. guestfn: function start
        constexpr uint32_t kBase = 0x007067C0u, kEnd = 0x00706860u; // the current colour set (words). guestfn: .data / .bss
    }
    namespace wholemap // sa_net_map.cpp: disassembly 2026-12-15 (guestfn.py knew none of them)
    {
        // gives four stars in a part of the map the story has not opened (a0: again at once); reads stat 181 and the two areas below, writes
        // nothing else. Called every 32nd frame and by CGameLogic
        constexpr uint32_t kFnClosedPolice = 0x002A2C30u;
        constexpr uint32_t kStatMapOpen = 0x008020D0u + 4u * 181u; // the whole-number stats, as 0x2D2980 reads them
        constexpr uint32_t kClosedAtOne = 0x007C1A90u, kClosedAtZero = 0x007C1A20u; // corners: x, y, z each; closed while the stat is at most 1 / 0
        constexpr int kClosedAtOneCorners = 10, kClosedAtZeroCorners = 9;
        constexpr uint32_t kIplPoolPtr = kGp + 0x14B0u; // {groups, flags, size} of the stream IPLs (0x4DB240 looks one up by name)
        constexpr uint32_t kIplStride = 0x34u, kIplName = 0x10u, kIplLoaded = 0x2Du, kIplFixed = 0x2Fu;
    }
    namespace mapsave // sa_mapsave.cpp: disassembly 2026-12-12 (guestfn.py knew none of them), tag table and count live-checked (101 / 100 tags)
    {
        constexpr uint32_t kFnLoadInstance = 0x003C8540u; // CFileLoader::LoadObjectInstance(CFileObjectInstance *, name): +0x1C model, +0x20 area id and flags
        constexpr uint32_t kRaTextInstance = 0x003C8480u; // its call for a text IPL line (0x3C8420); the other two callers are the stream IPLs
        constexpr uint32_t kInstArea = 0x20u;
        constexpr uint32_t kFnIsTag = 0x004C1580u; // CTagManager::IsTag(entity); AddTag is 0x4C1540 (no bound check)
        constexpr uint32_t kTagCount = kGp + 0x144Cu; // CTagManager::ms_numTags
        constexpr uint32_t kTags = 0x00856FC0u, kTagPlaces = 150u; // {CEntity *, u8 alpha}; the next global is 0x857470
        constexpr uint32_t kFnSaveLoaded = 0x003C6D20u; // called once, after the last block of a save was read (ovl_mc 0x88E028)
        // MC.NM: the two work buffer functions (data, size), the tags' and the stream IPLs' block loaders, the "load failed" text (block, 1 in it / 2 after it)
        constexpr uint32_t kFnBufWrite = 0x0088E380u, kFnBufRead = 0x0088E9B0u, kFnLoadIplBlock = 0x00897E30u, kFnLoadFailed = 0x0088E050u;
        // the stream IPLs' block (0x897D70): one byte a group, "it stands in the world"; $s0 is the group's number there
        constexpr uint32_t kRaIplByte = 0x00897E0Cu;
        constexpr uint32_t kRaTagCount = 0x00897D1Cu, kRaTagByte = 0x00897D44u; // the tags' loader: after its count, after one alpha byte
    }
    namespace quicksave // sa_quicksave.cpp: disassembly of MC.NM and the main loop 2026-12-15, live-checked (tools/quicksave_check.py)
    {
        // MC.NM: GenericSave() -> 1: the 28 blocks through the card functions below, no change to the game (a house's save does those in 0x3C6E40)
        constexpr uint32_t kFnSave = 0x0088D900u;
        // the card object's functions (card, ...): folder, open, size of a file, read, write (card, handle, data, size), close. Each leaves its answer at kCardAnswer
        constexpr uint32_t kFnCardFolder = 0x0088F9E0u, kFnCardOpen = 0x0088FB20u, kFnCardSize = 0x0088FC20u, kFnCardRead = 0x0088FCD0u, kFnCardWrite = 0x0088FD90u, kFnCardClose = 0x0088FA90u;
        constexpr uint32_t kCardAnswer = 0x0083E308u, kCardOk = 0x1Bu; // s8
        constexpr uint32_t kSaveFailed = kGp + 0x12DCu; // u8: a block could not be written or read; stays set
        // the main loop 0x246610 leaves a game with the first and then loads the save with the second (the pause menu's Load sets both)
        constexpr uint32_t kLeaveGame = 0x006FF9A9u, kLoadAsked = 0x006FF9ACu; // u8
        constexpr uint32_t kLastMission = kGp + 0xE00u; // char[8]: the text key of the last mission passed (a save's title)
        constexpr uint32_t kTheText = 0x0069F290u; // CText, kFnTextGet's first argument (as the title's lookup at 0x893D50)
        // the named zones of the map, 0x20 bytes each: name[8], text key[8], s16 x1 y1 z1 x2 y2 z2 (the gang war's zone at 0x8948BC walks them)
        constexpr uint32_t kZones = 0x007B7800u, kZoneCount = kGp + 0xA34u, kZoneSize = 0x20u, kZoneKey = 0x8u, kZoneBox = 0x10u;
        constexpr uint32_t kGangWarState = kGp + 0x16D8u; // s32, 0: none (saved at 0x89483C)
        constexpr uint32_t kVehType = 0x5D0u;                                                                   // eVehicleType: 0 car, 1 monster truck, 2 quad, 9 bike, 10 bicycle
        constexpr uint32_t kScriptExternal = 0xC7u, kScriptName = 0x8u, kScriptMission = 0xDCu; // of a CRunningScript; external: streamed, a save leaves it out
    }
    namespace mapcol // was in sa_mapcol.cpp
    {
        constexpr uint32_t kFnLoadCollision = 0x0039F7E0u; // CColStore::LoadCollision. guestfn: function start (inferred name, tools/relocate_tables.py)
    }
    namespace newids // was in sa_newids.cpp (each looked up with tools/guestfn.py: function starts / .data, none WRONG or STALE)
    {
        constexpr uint32_t kFnDirectoryCtor = 0x003049C0u; // CDirectory::CDirectory(this, capacity)
        constexpr uint32_t kExtraDirCallReturn = 0x008943A0u; // return address of the streaming init's extra-objects directory constructor call (overlay fileload.nm 0x894398)
        constexpr uint32_t kFnInitImageList = 0x002BFA60u; // CStreaming::InitImageList
        constexpr uint32_t kFnLoadedVehAdd1 = 0x002CA8D0u; // the two writers of CStreaming::ms_vehiclesLoaded (relocated to 64 slots)
        constexpr uint32_t kFnLoadedVehAdd2 = 0x002CE690u; // (the second)
        constexpr uint32_t kFnPedListSwap = 0x002CF280u; // (const int models[8]): a place's own pedestrians take the list (casino, bar and strip club doors, pedestrian cheats)
        constexpr uint32_t kFnVehModelInfoCtor = 0x0028D260u; // CVehicleModelInfo constructor (also the vehicle store's entry constructor; was kFnVehInfoCtor too)
        constexpr uint32_t kFnModGarageAcceptUpgrade = 0x004F27D0u; // the mod garage accepting an upgrade (carmods)
        constexpr uint32_t kFnAddImageToList = 0x002BFB20u; // CStreaming::AddImageToList(name, notPlayerImg)
        constexpr uint32_t kFnOperatorNew = 0x00101700u; // operator new (the enlarged model stores' heap blocks)
        constexpr uint32_t kFnVehAudioSettings = 0x00574D10u; // (out, audio entity, short model)
        constexpr uint32_t kFnVehAudioUpdate = 0x0056FE60u;   // (audio entity, vehicle)
        constexpr uint32_t kFnDarkelCarBlownUp = 0x002D1D40u; // (vehicle, player)
        constexpr uint32_t kFnAddVehicleModel = 0x0028BC40u; // CModelInfo::AddVehicleModel(id); its store's count below
        constexpr uint32_t kVehStoreCount = 0x00798C20u; // the vehicle model store's used count (212 entries of 0xB8)
        constexpr uint32_t kFnAddAtomicModel = 0x0028B9C0u; // CModelInfo::AddAtomicModel(id)
        // [sa] the two small object stores that sit between the object store and the vehicle store (no bound check either): damageable
        // objects (CModelInfo 0x28BA40, count at 0x795510, 70 entries of 36 bytes from 0x795514, vtable 0x65D300, constructor 0x28C530) and timed
        // objects (0x28BAC0, count 0x795F20, 169 entries from 0x795F24, vtable 0x65C220, constructor 0x28C3B0). Read from a hidden run: the vtable
        // word of entry 69 / 168 is set, of entry 70 / 169 it is 0; the 71st call of the first one ended in `jalr 0` at 0x28BA8C.
        constexpr uint32_t kFnAddDamageModel = 0x0028BA40u, kDamStoreCount = 0x00795510u, kFnDamCtor = 0x0028C530u;
        constexpr uint32_t kFnAddTimedModel = 0x0028BAC0u, kTimedStoreCount = 0x00795F20u, kFnTimedCtor = 0x0028C3B0u;
        constexpr uint32_t kAtomStoreCount = 0x00728180u; // the object model store's used count (13980 entries of 0x20)
        constexpr uint32_t kFnAtomCtor = 0x0028C5D0u; // CAtomicModelInfo constructor (the object store's entries)
        constexpr uint32_t kFnAddPedModel = 0x0028BD10u; // CModelInfo::AddPedModel(id)
        constexpr uint32_t kPedStoreCount = 0x007A2490u; // the ped model store's used count (278 entries of 0x44)
        constexpr uint32_t kFnPedInfoCtor = 0x0028C060u; // CPedModelInfo constructor (the ped store's entries)
        constexpr uint32_t kFnColAlloc = 0x0012BF50u, kFnColCtor = 0x0012BE60u, kFnSetColModel = 0x00290420u; // CColModel operator new / constructor, CBaseModelInfo::SetColModel
        constexpr uint32_t kFnFileRead = 0x00233250u, kFnColParse2 = 0x003C7B20u, kFnColParse1 = 0x003C7D70u; // the collision file read; the COL2 / COL1 parsers
        constexpr uint32_t kFnModelInfoByTable = 0x0028B910u; // CModelInfo::GetModelInfo(name) through the disc's name table
        constexpr uint32_t kFnCreateCarGenerator = 0x002967C0u; // CTheCarGenerators::CreateCarGenerator
        constexpr uint32_t kExtraDirPtr = ::gtasa::addr::kGp + 0xD68u; // CStreaming::ms_pExtraObjectsDir (gp + 0xD68)
        constexpr uint32_t kCarGenCountAddr = ::gtasa::addr::kGp + 0xA5Cu; // the car generator count (gp + 0xA5C)
        constexpr uint32_t kColStatic = 0x0089BB80u, kColLoaderReadRa = 0x00892434u; // the collision loader's static buffer; its read call's return (overlay)
        constexpr uint32_t kFnDarkelQuery = 0x002D2410u; // CDarkel::QueryModelsKilledByPlayer / ResetModelsKilledByPlayer (`newids darkel_test`)
        constexpr uint32_t kFnDarkelReset = 0x002D23B0u;
        constexpr uint32_t kCarGenAfterIdCheck = 0x00296818u; // CreateCarGenerator past its id check (+0x58): the wide-id hook goes on here
        constexpr uint32_t kFnLoadedVehTest2 = 0x002CF050u; // the second function `newids loadedveh_test` calls (128 bytes, no source names it)
    }
    namespace texarena // was in sa_texarena.cpp (the heap names it shares are drawdist's / limits')
    {
        constexpr uint32_t kFnTexStreamReadStart = 0x003534E8u; // guestfn: function start (0x3534E8 .. 0x355028)
        constexpr uint32_t kFnTexStreamReadEnd = 0x00355028u;   // guestfn: function start (the next function)
    }
} // namespace gtasa::addr::worldrender
// ==== [cleanupF1] end ===========================================================================================

// ==== [cleanupF8] address literals moved out of the named files (2026-11-29) =====================================
// Values unchanged; each looked up with tools/guestfn.py (none WRONG or STALE). An address that already had a name above
// keeps that name (the file uses it); the rest are here, shared ones in gtasa::addr, file-only ones in
// gtasa::addr::byfile::<file> (a file says `using namespace ::gtasa::addr::byfile::<file>`).
namespace gtasa::addr
{
    // CWorld::Players[1].m_pPed (CPlayerInfo is 0x1BC bytes: kPlayersPed + 0x1BC), set while the two-player game runs.
    // guestfn: .data / .bss; VERIFIED sa_cleo_memshim.cpp; named kPlayer2Ped in sa_coop / sa_cleo_memshim.
    constexpr uint32_t kPlayer2Ped = 0x0070978Cu;
    static_assert(kPlayer2Ped == kPlayersPed + 0x1BCu, "Players[1] follows Players[0]");
    // TheCamera.m_nActiveCam (u8, +0x59): which of the three CCam is active. guestfn: CONFIRMED SA_CAMERA_AIM_ADDRESSES.md:18.
    // The glide from one camera to the next: when it began (kTimerMs's clock) and how long it takes, ms; the place and the point looked at
    // it starts from, twice (seen changing in a live run as the drive-by's camera ended; they stay where they are in the world).
    constexpr uint32_t kCamGlideBegan = kTheCamera + 0x78u, kCamGlideMs = kTheCamera + 0x7Cu;
    constexpr uint32_t kCamGlideFrom[4] = {kTheCamera + 0x890u, kTheCamera + 0x89Cu, kTheCamera + 0x8D8u, kTheCamera + 0x8E4u};
    constexpr uint32_t kCamActiveIndex = kTheCamera + 0x59u; // 0x006FE589
    // TheCamera.Cams[0].Mode (int16; the three CCam at +0x174, 0x238 apart, Mode at +0xC). guestfn 0x6FE6B0: named
    // kCamModes in sa_audio3d only; sa_hud wrote the same sum (0x6FE530 + 0x174 + 0xC).
    constexpr uint32_t kCamModes = kTheCamera + 0x174u + 0xCu; // 0x006FE6B0
    constexpr uint32_t kCamStride = 0x238u;                    // sizeof(CCam)
    // The upper bound the return-address scans of sa_drawdist (isCallSite) and sa_texarena accept: a word in
    // [kElfEntry / kAllocatorCodeEnd, this) that is 4-aligned may be a return into the game's code. Not a section end
    // (guestfn: inside fn_004FFC40; the ELF's one loaded segment runs 0x100000 .. 0x66B180): named by what the code does.
    constexpr uint32_t kCodeScanEnd = 0x00500000u;
    // The upper bound of the stack scans for return addresses into the game's code in src/debug/watch.cpp and sa_rwcheck
    // (from kGuestRamLow). Not a section end (guestfn: inside fn_0047EED0): named by what the code does.
    constexpr uint32_t kRaScanEnd = 0x00480000u;
    // [sa] FREEZE: the upper bound of the freeze report's per-thread stack scan (sa_diag threadsText, from kGuestRamLow): the game's
    // code reaches past 0x584B00 (the power-off thread, guestfn fn_00584B00) and its library to ~0x59F000; the ELF's loaded segment
    // runs 0x100000 .. 0x66B180 (guestfn, eedis 2026-11-29). Named by what the code does, not a section end.
    constexpr uint32_t kRaScanEndAll = 0x00600000u;
}
namespace gtasa::addr::byfile
{
    namespace audio3d // was in sa_audio3d.cpp
    {
        constexpr uint32_t kFnService = 0x0056A5E0u;    // CAESoundManager::Service. guestfn: function start (0x56A5E0 .. 0x56C280)
        constexpr uint32_t kSoundManager = 0x00881C70u; // AESoundManager (CAESoundManager): 200 CAESound from +0x2204. guestfn: .data / .bss; named in src only
        constexpr uint32_t kHardware = 0x00876990u;     // AEAudioHardware (CAEAudioHardware). guestfn: .data / .bss; named in src only
        constexpr uint32_t kAttenTable = 0x0062B300u;   // DistanceAttenuation's dB table, float[1280]. guestfn: .data; named in src only
        constexpr uint32_t kFnInitialise = 0x00569F60u; // CAESound::Initialise. guestfn: function start (0x569F60 .. 0x56A090)
    }
    namespace language // was in sa_language.cpp
    {
        constexpr uint32_t kFnTextLoad = 0x0018DF90u;    // CText::Load. guestfn: function start; CONFIRMED SA_TEXT_PROMPTS_ADDRESSES.md:15
        constexpr uint32_t kFnMissionLoad = 0x0018E7F0u; // the mission table's loader. guestfn: function start; named in src only
        constexpr uint32_t kFnHelper = 0x002A8820u;      // reads the language for its own tables (17 callers: menu, HUD). guestfn: function start; named in src only
    }
    namespace mapmenu // was in sa_mapmenu.cpp (the map screen's state; guestfn: .data / .bss, named in src only)
    {
        constexpr uint32_t kMapActive = 0x006FF9C4u; // u32, 1 while the zoomed map is up
        constexpr uint32_t kMapZoom = 0x006FF9B0u;   // f32, 500 (all the map in view) .. 1100 (closest)
        constexpr uint32_t kMapOriginX = 0x006FF9B4u, kMapOriginY = 0x006FF9B8u; // f32, the view's origin in the 640 x 448 picture
        constexpr uint32_t kMapCursorX = 0x006FF9BCu, kMapCursorY = 0x006FF9C0u; // f32, the crosshair in world units
        constexpr uint32_t kTargetBlip = 0x006FF970u; // u32 CRadar::TargetMarkerId: 0 while there is no marker
    }
    namespace coop // was in sa_coop.cpp
    {
        constexpr uint32_t kPickups = 0x00803170u;        // CPickups::aPickUps (0x20 bytes each). guestfn: .data / .bss; named in src only
        constexpr uint32_t kFnRemovePlayer2 = 0x002A1CB0u; // ends the two-player game. guestfn: function start (0x2A1CB0 .. 0x2A1D40)
    }
    namespace fntrace // was in sa_fntrace.cpp (named by what the code does; no source names these)
    {
        constexpr uint32_t kTraceEnd = 0x005A0000u; // end of the range SA_FNTRACE may wrap (from kGuestRamLow). guestfn: inside fn_0059FFD0
        constexpr uint32_t kTpPtrMax = 0x01FFF000u; // the `tp` command's plausibility bound for the ped / matrix pointers (32 MB - 4 KB)
    }
    namespace loading // was in sa_loading.cpp (guestfn: function starts unless said otherwise; named in src only)
    {
        constexpr uint32_t kFnLoadingScreenStart = 0x00592430u;  // LoadingScreenStart(bootScreen) (was kStart)
        constexpr uint32_t kFnLoadingScreenFinish = 0x005925D0u; // LoadingScreenFinish(immediate) (was kFinish)
        // CDSTREAM.IRX's EE client fn 2 poll(channel), fn 3 sync(channel) (fn 1 read is worldrender::drawdist::kFnStreamRead)
        constexpr uint32_t kFnStreamPoll = 0x003000C0u, kFnStreamSync = 0x00300170u;
        // the idle thread: its entry (guestfn: inside fn_00245D60, the function map does not split it) and its branch back
        constexpr uint32_t kIdleEntry = 0x00245E80u, kIdleBranch = 0x00245E94u;
        constexpr uint32_t kFnDelayThread = 0x0053C818u; // DelayThread (guestfn: library symbol, sa.toml)
        // the boot's two DelayThread(2000000) return addresses (guestfn: inside fn_00245710)
        constexpr uint32_t kBootDelayRa1 = 0x00245778u, kBootDelayRa2 = 0x002457DCu;
    }
    namespace rwcheck // was in sa_rwcheck.cpp (guestfn: function starts unless said otherwise; named in src only)
    {
        constexpr uint32_t kDirtyFrames = 0x0082506Cu;      // RenderWare's dirty frame list (RwLLLink sentinel). guestfn: .data / .bss
        constexpr uint32_t kFnFrameSyncDirty = 0x00344090u; // _rwFrameSyncDirty
        constexpr uint32_t kFnAddEntity = 0x002C56F0u;      // CStreaming::AddEntity(entity) -> link or NULL
        constexpr uint32_t kFnAtomicDestroy = 0x003796F0u;  // RpAtomicDestroy(atomic)
        constexpr uint32_t kFnClumpDestroy = 0x00377BA0u;   // RpClumpDestroy(clump)
        // return addresses inside CEntity::DeleteRwObject (guestfn: inside fn_0022EDB0)
        constexpr uint32_t kRaEntityDeleteAtomic = 0x0022EDE8u, kRaEntityDeleteClump = 0x0022EE50u;
        // [sa] texture dictionary check (SA_TXD_CHECK). RwTexDictionaryFindNamedTexture(dict, name): walks the list at
        // dict+8 until the next link is that head again (disassembly of 0x346628), so a null or reused dictionary never ends
        constexpr uint32_t kFnTexDictFindNamed = 0x00346628u;
        // the store's texture find callback(name) (0x301690): RwTexDictionaryGetCurrent, then each parent dictionary: the word at
        // dict + *(gp+0xF78). The current dictionary is *(*(gp+0x1078) + 0x824FB0 + 0x10) (0x346718 / 0x346730)
        constexpr uint32_t kFnTxdFindCallback = 0x00301690u;
        constexpr uint32_t kTxdParentOffset = kGp + 0xF78u, kRwTexDictModule = kGp + 0x1078u, kRwTexDictCurrent = 0x00824FB0u + 0x10u;
        // return address of the clothes builder's search in the third layer's dictionary (ovl_clothes 0x890d3c; the
        // freeze seen there). s1 = that dictionary, s4 = the dictionary the built textures go into
        constexpr uint32_t kRaClothesLayerFind = 0x00890D44u;
        // CClothes::RebuildPlayer(ped): builds CJ from his clothes into the model the ped has at that moment (disassembly: the model index
        // at ped + 0x22 goes to the builder at 0x4C10E0); 12 callers, BUILD_PLAYER_MODEL among them
        constexpr uint32_t kFnRebuildPlayer = 0x004C0EA0u;
        // clothes.nm texture builder (ovl_clothes 0x890520 / 0x890740): its 4 temporary TXD slots (s16, 0x301650 reads
        // them) and the slot in turn
        constexpr uint32_t kClothesTxdSlots = kGp + 0xF70u, kClothesTxdNext = kGp + 0x1AA4u;
        // CStreaming (disassembly of RequestModel 0x2C1420 / LoadAllRequestedModels 0x2C3D10): models requested, priority
        // requests, loading a big model, "inside LoadAllRequestedModels"
        constexpr uint32_t kNumRequested = kGp + 0xD18u, kNumPriority = kGp + 0xD38u, kLoadingBig = kGp + 0xD60u, kLoadingAll = kGp + 0xD90u;
        // the two read channels (0x98 bytes each): 16 streaming ids, then the state at +0x80 (disassembly of 0x2C3D10)
        constexpr uint32_t kStreamChannels = 0x007FE720u, kStreamChannelStride = 0x98u, kStreamChannelState = 0x80u;
    }
    namespace limits // was the kPools table of sa_limits.cpp, in its order: ptr nodes (single), ptr nodes (double), entry
                     // info nodes, peds, vehicles, buildings, objects, dummies, col models, tasks, events, point routes,
                     // patrol routes, node routes, task allocators
    {
        // CPool<T>::CPool(size, name) of each pool. guestfn: all 15 are function starts (0x110 / 0x120 / 0x1A0 bytes),
        // no source names them
        constexpr uint32_t kPoolCtor[15] = {0x00266540u, 0x00266650u, 0x00266760u, 0x00266870u, 0x00266980u,
                                            0x00266AA0u, 0x00266BB0u, 0x00266CC0u, 0x00266DD0u, 0x00266F70u,
                                            0x00267110u, 0x00267220u, 0x00267340u, 0x00267460u, 0x00267570u};
        // operator new of each pool's class (`lw $a0, pool; j CPool::New`). guestfn: all 15 are 16-byte function starts;
        // the col models' one is worldrender::newids::kFnColAlloc
        constexpr uint32_t kPoolAlloc[15] = {0x00267680u, 0x002676A0u, 0x00232E30u, 0x00190D40u, 0x00167B80u,
                                             0x00201720u, 0x001B0F40u, 0x0022D5D0u, ::gtasa::addr::worldrender::newids::kFnColAlloc,
                                             0x003FC9A0u, 0x003DE1D0u, 0x004D63F0u, 0x004D6410u, 0x004D6430u, 0x004F6540u};
    }
    // was in sa_cleo_arity.cpp. Its MIPS interpreter runs the game code as loaded from the ELF, so these are the ORIGINAL
    // addresses that code holds (lui / addiu pairs), never a relocated table (see kModelInfo there). guestfn: every one
    // is a function start (kParams: .data); the names of the research doc are given where it has them.
    namespace cleo_arity
    {
        // the 27 script command handler groups (ids 0-99, 100-199, ...), CRunningScript::ProcessCommands<N>
        constexpr uint32_t kGroups[27] = {::gtasa::addr::kFnScriptCmdGroup0, 0x001FC470u, ::gtasa::addr::kFnScriptCmdGroup2,
                                          0x00317060u, 0x00318910u, 0x0030BEA0u, 0x0030D2F0u, 0x0030DE40u, 0x003101B0u,
                                          0x00313390u, 0x0032FE20u, 0x003310A0u, 0x003A61F0u, 0x003A7EA0u, 0x003B8A20u,
                                          0x003BB520u, 0x0049AA20u, 0x0049D730u, 0x004D0F90u, 0x004D4380u, 0x00501690u,
                                          0x00504430u, 0x005237E0u, 0x00525710u, 0x00527460u, 0x00599D80u, 0x0059BDF0u};
        constexpr uint32_t kNext = 0x001F7AA0u;    // the operand reader the handlers step with (no doc name)
        constexpr uint32_t kCollect = 0x001F77D0u; // CollectParameters. VERIFIED SA_SCRIPT_ENGINE_ADDRESSES.md:15
        constexpr uint32_t kStore = 0x001F7D20u;   // StoreParameters. VERIFIED SA_SCRIPT_ENGINE_ADDRESSES.md:16
        constexpr uint32_t kVarPtr = 0x001F8300u;  // GetPointerToScriptVariable. VERIFIED SA_SCRIPT_ENGINE_ADDRESSES.md:18
        constexpr uint32_t kText = 0x001F7200u;    // ReadTextLabel / string parameter. VERIFIED SA_SCRIPT_ENGINE_ADDRESSES.md:17
        constexpr uint32_t kCond = 0x003077F0u;    // UpdateCompareFlag. VERIFIED SA_SCRIPT_ENGINE_ADDRESSES.md:19
        // the pools' GetAt for peds / vehicles / objects. VERIFIED SA_SCRIPT_ENGINE_ADDRESSES.md:31
        constexpr uint32_t kPed = 0x001FFBB0u, kVeh = 0x001FFB70u, kObj = 0x001FFB30u;
        constexpr uint32_t kParams = 0x006FDFB0u; // ScriptParams. VERIFIED SA_SCRIPT_ENGINE_ADDRESSES.md:14
    }
    // ---- more files below (same rules) ----
}
// ==== [cleanupF8] end ===========================================================================================

// ==== [cleanupF9] numbers of sa_overrides.cpp that are not addresses but sat in the guest range (2026-11-29) ======
namespace gtasa::addr::worldrender::overrides
{
    // the movie player's data block (sa_overrides.cpp, "The player's display ring"): block + this = the count of
    // decoded buffers waiting for the display. An OFFSET into the block (0x673094 + 0xC), not a guest address.
    constexpr uint32_t kMovieRingCount = 0x673094u + 0xCu;
    // movieBlock(): a block pointer at or past this is not the player's block (an upper bound, from the file)
    constexpr uint32_t kMovieBlockEnd = 0x01F00000u;
}
// ==== [cleanupF9] end ===========================================================================================

// ==== [water blocks] CWaterLevel's sea blocks (sa_waterblocks.cpp, 2026-11-29) ====================================
// Source: disassembly 2026-11-29 (internal WATER_REPORT). guestfn: all function starts, no names before. The game splits the
// 6000 x 6000 map into 12 x 12 blocks of 500 units (block = floor(pos / 500 + 6)); water.dat's quads / triangles are listed per
// block (0x69CFD0, 12 x 12 u16, loader 0x17F0D0 reads DATA\water.dat / water1.dat). Blocks on the map's border row and
// outside the map (the open sea to the horizon) go to a separate list of at most 70.
namespace gtasa::addr::worldrender::waterblocks
{
    using ::gtasa::addr::kGp;
    using ::gtasa::addr::kTheCamera;
    // ScanThroughBlocks: zeroes the outside count, the camera frustum to the RwCamera's far plane (5 points, / 500 + 6) through
    // CWorldScan::ScanWorld (0x593400) with the block callback. Called from PreRenderWater 0x182130 (CGame::Process 0x243370).
    constexpr uint32_t kFnScanBlocks = 0x00183A90u;
    // the block callback (x, y): a block inside the map -> 0x17FCE0 (marks its quads / triangles); a border or outside block
    // (x or y <= 0 or >= 11) -> appended to the outside list while the count is below 70 (slti 0x46 at 0x183A3C), else dropped
    constexpr uint32_t kFnBlockCallback = 0x001839D0u;
    constexpr uint32_t kOutsideCount = kGp + 0x264u;   // s32 count of the outside list
    constexpr uint32_t kOutsideX = 0x0069D670u;         // s16[72] block x (lui 0x6a / addiu -0x2990)
    constexpr uint32_t kOutsideY = 0x0069D700u;         // s16[72] block y (lui 0x6a / addiu -0x2900)
    constexpr int kOutsideCap = 70;
    // RenderWater (0x182850, called from RenderScene 0x246BA0) draws the outside list twice:
    // loop 1 (0x182930 - 0x182B70): per block, centre distance (3D, sea at z 0) to TheCamera < 600 (gp - 0x622C) -> 0x1824B0
    // (detailed: the VU1 water program) else 0x182280 (flat); args (x, y, f12 x0, f13 x1, f14 y0, f15 y1 as fractions of the
    // block; the map's edge blocks draw only the 0.04 strip outside water.dat). It ends with jal 0x3C4DA0 at 0x182B78.
    constexpr uint32_t kFnRenderWater = 0x00182850u;
    constexpr uint32_t kFnDetailBlock = 0x001824B0u, kFnFlatBlock = 0x00182280u;
    constexpr uint32_t kFnLoop1End = 0x003C4DA0u, kSiteLoop1End = 0x00182B78u, kRaLoop1End = 0x00182B80u;
    constexpr uint32_t kDetailRange = kGp - 0x622Cu; // float 600
    // loop 2 (0x1837D0 - 0x183970): outside-map blocks only, the second texture (gp + 0x290), 0x186740(x0, x1, y0, y1 ints,
    // t3 t2 t1 t0 = four 16-byte corner records at sp + 0x80 / 0x90 / 0xA0 / 0xB0: {0, 1.0, 0, u8 0, u8 0}); ends with
    // jal 0x189080 at 0x183978 (its only call site)
    constexpr uint32_t kFnRect = 0x00186740u;
    constexpr uint32_t kFnLoop2End = 0x00189080u, kSiteLoop2End = 0x00183978u, kRaLoop2End = 0x00183980u;
    constexpr uint32_t kCamMatrixPtr = kTheCamera + 0x14u, kCamPlacementPos = kTheCamera + 0x4u; // loop 1's camera position
}
// ==== [water blocks] end ==========================================================================================

// ==== [hotreload] data-file loaders of the INIT.NM overlay (sa_hotreload.cpp) ==================================================
// Source: static analysis of INIT.NM (tools/sa_overlays.py layout: every .NM overlay is laid over [0x88D880, 0x8A5100), file offset i =
// guest address 0x88D880 + i) and the callers in the ELF). guestfn.py cannot name them
// (overlay code is not in functions.csv). Each loader opens its file by name through the game's CFileMgr and fills a table in place.
namespace gtasa::addr::hotreload
{
    constexpr uint32_t kOverlayBase = 0x0088D880u, kOverlayEnd = 0x008A5100u; // all 8 overlays share it (MWo3 header base; ELF .bss end)
    constexpr uint32_t kHandlingMgr = 0x0068ABF0u;       // INIT 0x88E320 passes it to 0x890660 (lui 0x69, addiu -0x5410); loader arg a0
    constexpr uint32_t kFnLoadHandling = 0x008906C0u;    // HANDLING.CFG parser (0x890660 = constructor: loader + 5 constants)
    constexpr uint32_t kFnLoadPedStats = 0x00891B80u;    // DATA\PEDSTATS.DAT, fills the array at $gp + 0x2FC by index
    constexpr uint32_t kFnLoadTimecyc = 0x00893090u;     // TIMECYC.DAT (the caller 0x88E350 passes a0 = 0)
    constexpr uint32_t kFnLoadPopcycle = 0x00893FA0u;    // POPCYCLE.DAT
    // the game's table of known files (sa_addr.h cdfile): {CKeyGen key of the path, lsn, size} x 0x118, count at $gp + 0xEC. The open
    // takes a file's place from it before it searches the disc; it holds the place the file had when the game started.
    constexpr uint32_t kKnownFiles = ::gtasa::addr::cdfile::kKnownFiles, kKnownCount = ::gtasa::addr::cdfile::kKnownCount, kKnownMax = 0x118u;
    // DATA\ANIMGRP.DAT is 0x894B20, but its caller (call site 0x894AF8) first zeroes counters ($gp + 0xB4 / 0xB8) and a table: not callable alone
    constexpr uint32_t kFnLoadWeaponData = 0x008950D0u;  // DATA\WEAPON.DAT: first resets 0x50 weapons, then fills (caller: ELF 0x1338D8)
    constexpr uint32_t kFnLoadMelee = 0x00895FD0u;       // DATA\melee.dat: resets, then fills
}
// ==== [hotreload] end ===============================================================================================================

// ==== [multiplayer] what sa_net.cpp reads of this player and writes to the people and cars that stand for the others ==========
// Source: the names other files keep for themselves (guestfield.py ped / vehicle lists them); the ped pool's element size from
// sa_trainer_player.inc (kPlPedSize); the flag bit from a live check 2026-12-14 (a jump clears it, the landing sets it).
namespace gtasa::addr::net
{
    constexpr uint32_t kPedPoolStride = 0x810u;
    constexpr uint32_t kEntPos = 0x4u, kEntMatrix = 0x14u, kMatrixPos = 0x30u; // the position without a matrix, the matrix, its position row
    constexpr uint32_t kMoveSpeed = 0x44u, kTurnSpeed = 0x50u;                  // 3 floats each; speed in metres per 1/50 s
    constexpr uint32_t kPedFlags = 0x4A4u, kPedOnGround = 0x1u, kPedInVehicle = 0x100u;
    constexpr uint32_t kPedHeading = 0x558u, kPedTargetHeading = 0x55Cu;        // radians
    constexpr uint32_t kPedHealth = 0x580u, kPedMaxHealth = 0x584u, kPedArmour = 0x588u, kPedVehicle = 0x5CCu;
    // CPed::SetPedStats(ped, line): +0x5DC = line of pedstats.dat (0x34 bytes each, 0: PLAYER), only called by CPed::SetModelIndex (0x190E10)
    // with the model's line; that copies the turn rate (+0x20) to the ped. +0x2C "defend weakness" is what a hit costs a person (0x3E1C50);
    // a ped of type 0 or 1 (the player, 0x19CC40) loses a fixed 0.33 there. Disassembly 2026-12-17.
    constexpr uint32_t kFnSetPedStats = 0x00190FE0u, kStatsPtr = kGp + 0x2FCu, kStatsTurnRate = 0x20u, kStatsWeakness = 0x2Cu;
    constexpr uint32_t kPedType = 0x5D8u, kPedStats = 0x5DCu, kPedTurnRate = 0x5A0u;
    constexpr uint32_t kPedWeapons = 0x5E0u, kWeaponStride = 0x1Cu, kPedWeaponSlot = 0x758u, kWeaponSlots = 13u;
    // the upper five bits of kEntType's byte: 5 = blown up (written by the cars' own "blow up", 0x155AA0, 0x1560C0, 0x161670 ..)
    constexpr uint8_t kEntStateMask = 0xF8u, kEntWrecked = 0x28u;
    constexpr uint32_t kVehHealth = 0x4C8u, kVehDriver = 0x468u, kVehPassengers = 0x46Cu, kVehMaxPassengers = 0x490u; // the passengers: 8 pointers after the driver's
    constexpr uint32_t kPedCrouched = 0x4000000u;                               // in kPedFlags (the ped's +0x4A7 bit 2, disassembly 0x406584)
    constexpr uint32_t kWeaponState = 0x4u, kWeaponFiring = 1u;                 // CWeapon::m_nState
    constexpr uint32_t kWeaponAmmo = 0xCu;
    constexpr uint32_t kPadL1 = 0x8u, kPadR1 = 0xCu, kPadTriangle = 0x1Eu, kPadCircle = 0x22u, kPadL3 = 0x24u; // of CPad::Pads[0] (kPad0): CControllerState's order, 16 bits each
    // CRadar::ms_RadarTrace (kRadarTrace): a script's blip handle is slot | counter << 16
    constexpr uint32_t kTraceSize = 0x28u, kTraceCount = 175u, kTracePos = 0x8u, kTraceCounter = 0x14u, kTraceSprite = 0x24u, kTraceFlags = 0x25u, kTraceInUse = 0x2u;
    // CEntity's type (disassembly 0x135F38, the bullet's test for "a person or a car")
    constexpr uint32_t kEntFlags = 0x1Cu, kEntCollides = 1u; // what SET_CHAR_COLLISION (0x0619) changes
    constexpr uint32_t kPhysTouched = 0xDCu; // what it hit hardest in the last step, 0: nothing (written in 0x24C3D0, cleared before the next step)
    constexpr uint32_t kEntType = 0x36u, kEntTypeMask = 7u, kEntVehicle = 2u, kEntPed = 3u;
    // CTaskSimpleGangDriveBy (disassembly 0x410060 its constructor, 0x410430 ProcessPed, 0x410F30 the aim of everybody but the player,
    // 0x411BC0 the shot): the point it shoots at, the ms until the next burst (16 bits), the shots left in this one (a byte). For the
    // player a point of 0, 0, 0 means "where the camera looks"; any other point gets all the bullets, however the player aims.
    constexpr uint32_t kDriveByPoint = 0x38u, kDriveByPause = 0x16u, kDriveByBurst = 0x11u;
    // the 11 tasks of a person: pointers after CPedIntelligence's +4 (5 primary, 6 secondary; sa_controls.cpp)
    constexpr uint32_t kIntelTasks = 0x4u, kIntelTaskCount = 11u;
    // CPed::SetMoveAnim(ped) (called through the persons' vtables 0x65BA.., after the tasks): blends the stand 1, walk 4, run 6 or sprint 7 of
    // +0x570 in when it is another than last time (+0x574); it does nothing for somebody crouched (disassembly 0x1929E0, SetMoveState 0x1929D0)
    constexpr uint32_t kFnSetMoveAnim = 0x001929E0u, kPedMoveState = 0x570u;
    // The use-gun task (kUseGunVtbl; disassembly 0x404720 ProcessPed, 0x405910, kFnGunSetMoveAnim): "a move command came this frame" (a byte), the
    // command (to the right, backwards; 1 = full steps), the point it aims at, its weapon's entry of the weapon table: flags (2: one hand, the
    // legs stay free), how fast it walks with the gun up
    constexpr uint32_t kGunMoves = 0xAu, kGunMove = 0x14u, kGunPoint = 0x20u, kGunInfo = 0x30u, kGunInfoFlags = 0x18u, kGunOneHand = 2u, kGunInfoSpeed = 0x3Cu;
    // In kPedFlags (the ped's +0x4A6 bit 5): stays where it is. The gun task of persons (disassembly 0x40890C) then does not step back when something is
    // in the way of its shot or the point is nearer than 6 m
    constexpr uint32_t kPedStays = 0x200000u;
    constexpr uint32_t kClumpAnimsOfs = 0xC8u; // $gp + this: where a clump keeps its list of animations (disassembly 0x1024D0)
    // CWeapon::DoBulletImpact (its four calls in FireInstantHit 0x1346E0): a0 weapon, a1 shooter, a2 victim or 0, a3 start, t0 end, t1 point of the hit
    constexpr uint32_t kFnBulletImpact = 0x00136AF0u;
    // CWeapon::Fire (its call in 0x411BC0): a0 weapon, a1 shooter, a2 and a3 the muzzle, t0 whom, t1 the point it goes to, t2 where a bullet out of
    // a car starts (outside it). CPed::GetBonePosition(ped, out, bone, false) (its call in 0x4124A0). CPed's muzzle flash (its
    // call in 0x411BC0): ped, ms, false.
    constexpr uint32_t kFnWeaponFire = 0x00133AE0u, kFnBonePosition = 0x0019DEB0u, kBoneRightHand = 24u, kFnMuzzleFlash = 0x00199F90u;
    constexpr uint32_t kWeaponClip = 0x8u; // shots before the next reload; kWeaponState 0: ready
    constexpr uint32_t kPedArms = 0x560u, kArmOnTarget = 1u; // CPedIK's flags: without this one (its test in 0x1346E0) a person's bullet goes to 0,0,0
    // The marker over a locked target (disassembly): MarkTarget(player, place *, red, green, blue, alpha, plain; f12 size) keeps it in an array, the
    // colour at +0x14 of player 0's. The player's frame (0x1A0CD0, the player in s1) calls it once and comes back to kMarkedByPlayer, with
    // red = 255 * (1 - health / full health) and green the rest; its other two callers mark in white.
    constexpr uint32_t kFnMarkTarget = 0x0013F5E0u, kMarkedByPlayer = 0x001A1640u, kPedLockTarget = 0x75Cu, kMarkColour = 0x00688264u;
    // Thrown and fired things (disassembly 0x130220 CProjectileInfo::AddProjectile, 0x1312C0 the end of one): 32 slots of 0x24 bytes, the weapon's
    // type at +0, who threw it +4, whom it follows +8, until when +0xC, in use (a byte) +0x10; the thing itself in a second table.
    constexpr uint32_t kProjectiles = 0x00686BA0u, kProjectileSize = 0x24u, kProjectileCount = 32u, kProjectileObjects = 0x00687020u;
    constexpr uint32_t kProjOwner = 0x4u, kProjTarget = 0x8u, kProjUntil = 0xCu, kProjInUse = 0x10u;
    // AddProjectile(who, weapon type, start *, direction * or 0, whom it follows; f12 force) -> 1 when there was room
    constexpr uint32_t kFnAddProjectile = 0x00130220u, kFnBlowSatchels = 0x001311C0u, kFnEndProjectile = 0x001312C0u, kFnNoProjectile = 0x00131560u, kFnProjectiles = 0x00131650u;
    // AddExplosion(victim, who, kind, place *, delay, sound, unseen; f12 shake). The blast (0x2824A0: place *, victim, who) is what hurts and throws;
    // it has two callers, AddExplosion and the explosions' own frame. Tear gas: who, the place in f12 to f14, the reach in f15.
    constexpr uint32_t kFnAddExplosion = 0x0012E1E0u, kFnExplosions = 0x0012F950u, kFnBlast = 0x002824A0u, kFnTearGas = 0x002874E0u;
    // Attach(thing, entity, where on it *, turn on it *) (its call at 0x13282C: a satchel sticks to what it touched last): the entity at +0xFC,
    // where +0x100, the turn +0x118 (4 floats). Bit 0 of +0x1C: it collides.
    constexpr uint32_t kFnAttach = 0x0025DA80u, kAttachedTo = 0xFCu, kAttachedAt = 0x100u, kAttachedTurn = 0x118u;
    // What a Molotov's explosion does every frame (its calls at 0x12FDF8, 0x12FE1C and 0x12FE44, s3 = the explosion): sets persons, cars and objects alight
    constexpr uint32_t kFnBurnPeople = 0x00287200u, kFnBurnCars = 0x002877A0u, kFnBurnThings = 0x00287A20u;
    // the fires (0x28 bytes each): StartFire(manager, place *, ..), one fire's frame, the end of one; the place at +4, until when at +0x18
    constexpr uint32_t kFnStartFire = 0x0029D050u, kFnFireFrame = 0x0029D750u, kFirePos = 0x4u, kFireUntil = 0x18u;
    // CExplosion::AddExplosion (0x12E1E0): 16 slots of 0x7C bytes, the kind at +0, the place +4, who made it +0x18, in use (a byte) +0x28
    constexpr uint32_t kExplosions = 0x006863E0u, kExplosionSize = 0x7Cu, kExplosionCount = 16u, kExpPos = 0x4u, kExpOwner = 0x18u, kExpInUse = 0x28u;
    // The radio (disassembly: SET_RADIO_CHANNEL 0x041E -> 0x580F00 -> 0x565C50, GET_RADIO_CHANNEL 0x051E -> 0x566040, the tuning 0x567140). Stations
    // 1 to 11, 12 off: the station wanted (a byte), the steps the buttons have added to it, the one asked for by the command (-1: none), the last
    // one before the player got out (-1: none). The radio part of the player's car hangs at $gp + kRadioCarOfs (0: no car), its kind at +0x17:
    // 0 an ordinary radio, 3 the police's. "Next / previous station pressed?" (pad): called by the tuning alone.
    constexpr uint32_t kRadio = 0x00881940u, kRadioWanted = 0xA9u, kRadioSteps = 0x68u, kRadioAsked = 0x78u, kRadioLast = 0x70u;
    constexpr uint32_t kRadioCarOfs = 0x18B4u, kRadioKind = 0x17u, kFnRadioNext = 0x0024A3A0u, kFnRadioPrevious = 0x0024A3E0u;
    // CTaskComplexEnterCarAsPassenger (type 700, constructor 0x429DD0) and ..AsDriver (701, 0x429D20); the vehicle they go to (+0xC, stored by
    // 0x425D60). 0x0065FF90 (type 704) and 0x0065FF10 (705) are the tasks for getting OUT of a car: here by mistake until 2026-12-19
    constexpr uint32_t kEnterAsPassengerVtbl = 0x00660210u, kEnterAsDriverVtbl = 0x00660250u, kEnterVehicle = 0xCu;
}
// ==== [multiplayer] end =======================================================================================================

// ==== [ee_native] begin (sa_ee_native.cpp) ====================================================================================
namespace gtasa::addr::eenative
{
    // RwMatrix product: a0 = out, a1, a2 (disassembly: vf1..4 x vf5..8 -> vf9..12, flags word at +0xC). guestfn: function start, 49 call sites
    constexpr uint32_t kFnMatrixMultiply = 0x00335168u;
    // A sphere against a list of triangles (disassembly: a0 = hits out, a1 = sphere, a2 = vertices, a3 = triangles, t0 = planes, t1 .. t2 = which,
    // t3 = room for hits in words; one VU0 0x3A0 per triangle). guestfn: function start, called by CCollision::ProcessColModels 0x1239E0 alone
    constexpr uint32_t kFnSphereTriangles = 0x00123770u;
    constexpr uint32_t kSphereTrianglesLoop = 0x00123860u; // its loop's head, a3 = the triangle to load
    // (out, matrix, point): out = the point in the matrix's space, x y z. guestfn: function start, 280 call sites
    constexpr uint32_t kFnTransformPoint = 0x00110310u;
    // (out, placement, point): the same for an entity without a matrix: placement = x y z heading (disassembly: sin 0x53B178, cos 0x53AE48)
    constexpr uint32_t kFnPlacePoint = 0x0025F980u, kFnSin = 0x0053B178u, kFnCos = 0x0053AE48u;
    // Is this entity behind an occluder? (disassembly: the sphere around its collision model first, then that model's corners) -> v0.
    // guestfn: function start, 8 call sites, all in the two visibility functions and 0x391F.. of the renderer
    constexpr uint32_t kFnIsOccluded = 0x003B4640u;
    // The active occluders: how many at $gp + kOccluderCount; 0xAC bytes each: outline edges (x, y, dx, dy, length: 20 bytes) at +0, their
    // number (s8) at +0x7A, depth (s16) +0x78, planes: normals at +0x7C, distances at +0xA0, their number (s8) +0x7B
    constexpr uint32_t kOccluderCount = 0x125Cu, kOccluders = 0x00833000u, kOccluderSize = 0xACu;
    constexpr uint32_t kOccEdgeSize = 20u, kOccDepth = 0x78u, kOccEdges = 0x7Au, kOccPlanes = 0x7Bu, kOccNormals = 0x7Cu, kOccDistances = 0xA0u;
    constexpr uint32_t kOccScale = 0x6570u; // $gp - this: the field of view the occluders were set up for
    // TheCamera's matrices (into view, into the mirror's view), the planes of the view's edges (two numbers each), "a mirror is drawn"
    constexpr uint32_t kViewMatrix = 0x006FEF70u, kMirrorMatrix = 0x006FEFB0u, kOccMatrix = 0x006FEF30u, kMirrorOn = 0x006FEEA0u;
    constexpr uint32_t kViewEdges[4][2] = {{0x006FF030u, 0x006FF034u}, {0x006FF040u, 0x006FF044u}, {0x006FF054u, 0x006FF058u}, {0x006FF064u, 0x006FF068u}};
    constexpr uint32_t kViewNear = 0xF0u, kViewFar = 0xF4u; // $gp +
    constexpr uint32_t kCameraMatrixPtr = 0x006FE544u, kCameraPlace = 0x006FE534u; // the camera's position: matrix + 0x30, or here when it has none
    // Entities and collision models: the place (x y z heading), the matrix or 0; the model's collision, its sphere's centre and radius
    constexpr uint32_t kEntPlace = 0x4u, kEntMatrix = 0x14u, kModelCol = 0x14u, kColCentre = 0x18u, kColRadius = 0x24u;
    // (mode, quadwords): room for a packet in the list under construction; mode 0x80000000 = inside a DIRECT to the GS, 0 = not. guestfn:
    // function start, 84 call sites. The list is written in the scratchpad, 0x2000 bytes at a time, and copied out by DMA channel 8.
    constexpr uint32_t kFnPacketRoom = 0x0034E878u;
    // Its state, at $gp + (all u32): where the next quadword goes (scratchpad), a place to be patched, the scratchpad half in use, where
    // that half will be copied to, the end of the buffer and of what is promised, the open DIRECT's tag (main memory), what is open
    constexpr uint32_t kPacketVars = 0x1080u, kPktNext = 0x1080u, kPktPatch = 0x1088u, kPktHalf = 0x109Cu, kPktOut = 0x10A0u, kPktEnd = 0x10D0u,
                       kPktPromised = 0x10D4u, kPktTag = 0x10E8u, kPktOpen = 0x10ECu, kPacketVarsSize = 0x70u;
    constexpr uint32_t kPktOpenList = 0x1101u, kPktHalfSize = 0x2000u; // kPktOpen's low bits: a list of the usual kind is being written
    // The animation blend chain (sa_ee_anim.h). guestfn: function starts. 0x10E8D0: (matrix out, quaternion + position) -> RwMatrix, called through
    // pointers (no direct caller; its native is in the header but not hooked); 0x105BA0: one association's node (association, position out, rotation out, f12 = weight), 6 call sites;
    // 0x103080: the per-node loop of a blend (a0 = the blend, a1 = its list of associations), 3 call sites; 0x107650: the slerp, 0x53B178: sin
    // (the range test; the three stubs 0x537C48 / 0x539AE0 / 0x539128 below it are the runtime's, LibC.cpp), 0x105E30: the keyframe advance of a node
    // whose time ran out (left to the game's code). guestfn: found by reading the converted code of each
    constexpr uint32_t kFnQuatMatrix = 0x0010E8D0u, kFnAnimNode = 0x00105BA0u, kFnAnimBlend = 0x00103080u, kFnAnimSlerp = 0x00107650u,
                       kFnAnimAdvance = 0x00105E30u;
    // RwFrame: its parent, its objects (a ring of links; -8 = the object, the function at +0x10 of that is called after the frame moved)
    constexpr uint32_t kFrameParent = 0x4u, kFrameFlags = 0x3u, kFrameObjects = 0x90u, kObjectSync = 0x10u;
    // Functions with a `jal` into themselves (recursion, a local subroutine): start and end (functions.csv), found by searching the recompiled
    // code for a jal whose target lies in its own function
    struct Range
    {
        uint32_t start, end;
    };
    constexpr Range kSelfCalling[] = {
        {0x00166730u, 0x00166E40u}, {0x00185890u, 0x00185DD0u}, {0x0018DA40u, 0x0018DB30u}, {0x0018F840u, 0x0018FA60u}, {0x0027D0B0u, 0x0027D380u},
        {0x002A66A0u, 0x002A6D50u}, {0x002C1420u, 0x002C1840u}, {0x002C2F00u, 0x002C32E0u}, {0x002C76C0u, 0x002C7E60u}, {0x002D2A10u, 0x002D2DC0u},
        {0x0033B7B0u, 0x0033B808u}, {0x0033EDF0u, 0x0033EF40u}, {0x0033FB90u, 0x0033FBE0u}, {0x0033FE50u, 0x0033FEA8u}, {0x0033FEA8u, 0x0033FF50u},
        {0x003441C0u, 0x00344288u}, {0x00344288u, 0x00344310u}, {0x00344310u, 0x00344398u}, {0x0034AC70u, 0x0034AEB0u}, {0x0034AEB0u, 0x0034B160u},
        {0x0034CAA0u, 0x0034CC78u}, {0x0034CC78u, 0x0034CD78u}, {0x0034CD78u, 0x0034CEC0u}, {0x0034CEC0u, 0x0034CF08u}, {0x0034CF08u, 0x0034D028u},
        {0x0036C9D8u, 0x0036CDB0u}, {0x0036F6D0u, 0x0036FA40u}, {0x00375BA0u, 0x00375D28u}, {0x00375D28u, 0x00375E98u}, {0x00375E98u, 0x00376238u},
        {0x00388AE0u, 0x00388D90u}, {0x003896F8u, 0x003897F8u}, {0x0039B350u, 0x0039B4E0u}, {0x004156F0u, 0x00415940u}, {0x004522E0u, 0x00452560u},
        {0x0045B7B0u, 0x0045BAD0u}, {0x00460450u, 0x00461CE0u}, {0x00461D40u, 0x00463790u}, {0x00470050u, 0x00470210u}, {0x004A5710u, 0x004A59C0u},
        {0x004D67D0u, 0x004D6850u}, {0x004D9E00u, 0x004DA2D0u}, {0x004DA2D0u, 0x004DA620u}, {0x004DA620u, 0x004DA8E0u}, {0x004DAAF0u, 0x004DAD10u},
        {0x004DAD10u, 0x004DAE20u}, {0x004F8F80u, 0x004F90E0u}, {0x0054F840u, 0x00550230u}, {0x00575360u, 0x00575530u},
    };
}
// ==== [ee_native] end =========================================================================================================
