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
    constexpr uint32_t kActiveScripts = 0x0066B508u; // CTheScripts::pActiveScripts ($gp+0x418): head of the active script list (next at +0). guestfn: .data / .bss; VERIFIED
    constexpr uint32_t kOnMissionOfsVar = 0x0066B510u; // $gp+0x420: byte offset of the ONMISSION variable inside ScriptSpace. guestfn: .data / .bss; named in src only (sa_trainer_quest.inc)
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
    constexpr uint32_t kFnVehicleCheat = 0x0059E480u; // the vehicle cheat (modelId) -> CVehicle * (0 when it did not spawn). guestfn: function start; named in src only
    constexpr uint32_t kFnRequestModel = 0x002C1420u; // CStreaming::RequestModel(model, flags). guestfn: function start; named in src only
    constexpr uint32_t kFnLoadAllRequestedModels = 0x002C3D10u; // CStreaming::LoadAllRequestedModels(bool): loads everything requested, synchronously. guestfn: function start; named in src only
    constexpr uint32_t kFnRemoveModel = 0x002C1840u; // CStreaming::RemoveModel(model). guestfn: function start; inferred (a patched PC address inside it carries this name)
    constexpr uint32_t kFnRequestSpecialModel = 0x002C7EB0u; // CStreaming::RequestSpecialModel(slot model, name, flags) (script command 023C). guestfn: function start; named in src only
    constexpr uint32_t kFnAddPed = 0x001ABD60u; // CPopulation::AddPed(pedType, model, CVector *, makeWander) -> CPed *. guestfn: function start; named in src only
    constexpr uint32_t kFnSetPedInAsDriver = 0x00438A10u; // CTaskSimpleCarSetPedInAsDriver::ProcessPed(task, ped); task +0x10 vehicle, +0x18 warp. guestfn: function start; named in src only
    constexpr uint32_t kFnWorldRemove = 0x0027DF60u; // CWorld::Remove(CEntity *). guestfn: function start; CONFIRMED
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
    // CDraw's aspect ratio (float, $gp + 0xFC). Named kDrawAspect in sa_aimbar / sa_dbgoverlay ("CDraw's aspect ratio").
    constexpr uint32_t kDrawAspect = kGp + 0xFCu;
    // CWorld::Players[0].m_pPed (CPlayerInfo array, stride 0x1BC): the player's CPed *, null while loading. CONFIRMED
    // SA_TRAINER_ADDRESSES.md:27-28, VERIFIED sa_cleo_memshim.cpp (PC 0xB7CD98).
    constexpr uint32_t kPlayersPed = 0x007095D0u;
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
    // CClock::ms_nGameClockHours / Minutes (bytes). CONFIRMED SA_TRAINER_ADDRESSES.md:79-80.
    constexpr uint32_t kClockHours = 0x0066B7ACu, kClockMinutes = 0x0066B7B0u;
    // CTimer::m_snTimeInMilliseconds. VERIFIED SA_SCRIPT_ENGINE_ADDRESSES.md:26 ($gp + 0x924).
    constexpr uint32_t kTimerMs = 0x0066BA14u;
    // CTimer::m_FrameCounter. VERIFIED sa_cleo_memshim.cpp:93 (PC 0xB7CB4C).
    constexpr uint32_t kFrameCounter = 0x0066BA38u;
    // The front end / pause menu is up (byte, 0 -> 1 when the pause menu opens). guestfn.py: kMenuActive in sa_controls /
    // sa_mapmenu (sa_timing calls it kUserPause).
    constexpr uint32_t kMenuActive = 0x0066BA3Cu;
    // CRenderer::ms_fFarClipPlane (float) and the visible entity / LOD list counts. guestfn.py: named in sa_camtrace,
    // sa_drawdist, sa_limits, sa_foliage.
    constexpr uint32_t kFarClipPlane = 0x0066B99Cu, kNumVisible = 0x0066B9A0u, kNumVisibleLods = 0x0066B9A4u;
    // CPad::Pads[0].DisablePlayerControls (byte, pad +0x6E). guestfn.py: kPad0DisableControls in sa_controls.cpp.
    constexpr uint32_t kPad0DisableControls = 0x00700BAEu;
    // [sa] STEADYCAM: CPad::Pads[0] and its right stick / L2 / R2 words (SA_CAMERA_AIM_ADDRESSES.md 4.1; the offsets from a
    // live peek 2026-12-07, tools/steadycam_check.py: the button table in 4.2 of that note is wrong for L2 / R2).
    constexpr uint32_t kPad0 = 0x00700B40u;
    constexpr uint32_t kPadRightStickX = 0x04u, kPadRightStickY = 0x06u, kPadL2 = 0x0Au, kPadR2 = 0x0Eu;
    // TheCamera.m_fCamShakeForce (float): CCamera::Process adds rand() x (force - age) to the camera position
    // (disassembly 0x21DD68..0x21DE74).
    constexpr uint32_t kCamShakeForce = 0x12Cu;
    // The CCheat byte "full weapon aiming while driving", and CTaskSimpleGangDriveBy's vtable. guestfn.py: sa_controls.cpp
    // (docs/PS2RECOMP_PATCHES.md drive-by row).
    constexpr uint32_t kDriveByCheat = 0x0088D749u, kDriveByVtbl = 0x0065EC20u;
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
    constexpr uint32_t kFnFontGetStringWidth = 0x002A78A0u; // CFont::GetStringWidth. CONFIRMED SA_TEXT_PROMPTS_ADDRESSES.md:22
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
        constexpr uint32_t kFnHeapInit = 0x0010CD50u; // CMemoryHeap::Init(heap, ptr, size, small)
        constexpr uint32_t kRaHeapMalloc = 0x00100288u; // the two calls in CMemoryMgr::Init (0x100250)
        constexpr uint32_t kRaHeapInit = 0x001002A0u;
        constexpr uint32_t kPs2HeapSize = 0x01755700u; // 0x2000000 - 0x8AA900
        constexpr uint32_t kFnIsPedPointerValid = 0x0019CD00u;
        constexpr uint32_t kFnFindPlayerPed = 0x00264040u;
        constexpr uint32_t kFnAddTxdSlot = 0x00300D50u; // CTxdStore::AddTxdSlot(name)
        constexpr uint32_t kFnRemoveTxd = 0x003013C0u; // CTxdStore::RemoveTxd(slot)
        constexpr uint32_t kFnTexDictForAll = 0x00346750u; // RwTexDictionaryForAllTextures(dict, callback, data)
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
        constexpr uint32_t kUnloadOverlay = 0x003C6AA0u; // UnloadOverlay()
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
        // return address of the clothes builder's search in the third layer's dictionary (ovl_clothes 0x890d3c; the
        // freeze seen there). s1 = that dictionary, s4 = the dictionary the built textures go into
        constexpr uint32_t kRaClothesLayerFind = 0x00890D44u;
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
