// [sa] Wide model ids, stage 0: the model-info pointer table (CModelInfo::ms_modelInfoPtrs) lives at a new guest address.
// tools/relocate_tables.py rewrites the recompiled code so every access to the table (0x7A8780, 15080 x 4 bytes) goes to
// SA_MODELINFO_PTRS_BASE instead; the build passes the same number to the host code through this header (CMake cache
// SA_MODELINFO_PTRS_BASE, set from generated-sa/relocate_tables.json). Without the pass: the game's own address.
// docs/MODS_IDS.md "Wide ids", docs/PS2RECOMP_PATCHES.md.
#pragma once

#include <cstdint>

#ifndef SA_MODELINFO_PTRS_BASE
#define SA_MODELINFO_PTRS_BASE 0x007A8780u
#endif

#ifndef SA_ID_EXTRA
#define SA_ID_EXTRA 0u // S-layout: W extra model ids, every stream kind base moves up by W (tools/relocate_tables.py --shift W)
#endif

#ifndef SA_TXD_EXTRA
#define SA_TXD_EXTRA 0u // extra TXD slots beyond 3610 (tools/relocate_tables.py --shift-txd)
#endif

#ifndef SA_COL_EXTRA
#define SA_COL_EXTRA 0u // extra COL slots beyond 255 (tools/relocate_tables.py --shift-col)
#endif

#ifndef SA_IPL_EXTRA
#define SA_IPL_EXTRA 0u // extra IPL slots beyond 256 (tools/relocate_tables.py --shift-ipl)
#endif

#ifndef SA_STREAMINFO_BASE
#define SA_STREAMINFO_BASE 0x007C3C70u
#endif

#ifndef SA_CARGEN_BASE
#define SA_CARGEN_BASE 0x007BC770u
#endif

#ifndef SA_CARGEN_CAPACITY
#define SA_CARGEN_CAPACITY 400u
#endif

#ifndef SA_IMAGE_BASE
#define SA_IMAGE_BASE 0x007FE850u
#endif

#ifndef SA_IMAGE_CAPACITY
#define SA_IMAGE_CAPACITY 8u
#endif

#ifndef SA_OBJECTDAT_BASE
#define SA_OBJECTDAT_BASE 0x006A2F70u
#endif

#ifndef SA_OBJECTDAT_CAPACITY
#define SA_OBJECTDAT_CAPACITY 160u
#endif

#ifndef SA_CARCOLS_BASE
#define SA_CARCOLS_BASE 0x007B7320u
#endif

#ifndef SA_CARCOLS_CAPACITY
#define SA_CARCOLS_CAPACITY 128u
#endif

#ifndef SA_DARKEL_BASE
#define SA_DARKEL_BASE 0x008014E0u
#endif

#ifndef SA_DARKEL_CAPACITY
#define SA_DARKEL_CAPACITY 800u
#endif

#ifndef SA_VISLIST_BASE
#define SA_VISLIST_BASE 0x00703BC0u
#endif

#ifndef SA_VISLIST_CAPACITY
#define SA_VISLIST_CAPACITY 1000u
#endif

#ifndef SA_LODLIST_BASE
#define SA_LODLIST_BASE 0x00704B80u
#endif

#ifndef SA_LODLIST_CAPACITY
#define SA_LODLIST_CAPACITY 1000u
#endif

#ifndef SA_INVLIST_BASE
#define SA_INVLIST_BASE 0x00705C40u
#endif

#ifndef SA_INVLIST_CAPACITY
#define SA_INVLIST_CAPACITY 149u
#endif

#ifndef SA_SCRATCHLOD_BASE
#define SA_SCRATCHLOD_BASE 0x70000018u
#endif

#ifndef SA_SCRATCHLOD_CAPACITY
#define SA_SCRATCHLOD_CAPACITY 1019u
#endif

#ifndef SA_LOADEDVEH_BASE
#define SA_LOADEDVEH_BASE 0x007FE6B0u
#endif

#ifndef SA_LOADEDVEH_CAPACITY
#define SA_LOADEDVEH_CAPACITY 8u
#endif

#ifndef SA_LOADEDVEH_WIDE
#define SA_LOADEDVEH_WIDE 1
#endif

#ifndef SA_CARGRP_WIDE
#define SA_CARGRP_WIDE 1
#endif

// [sa] E5 carmods: slots a model may hold in CVehicleModelInfo's upgrade list. 18 are inline in guest RAM (+0x86..+0xA9,
// followed by m_anRemapTxds at +0xAA); 18 .. kCarmodsSlots-1 live in a host side table (sa_newids.cpp). Nothing is relocated
// in guest memory (the model info is a fixed-size pool entry). 18 = recompiled without SA_CARMODS_WIDE (stock 16 parts + hydraulics + stereo).
#ifndef SA_CARMODS_SLOTS
#define SA_CARMODS_SLOTS 18u
#endif

#ifndef SA_CARGRP_BASE
#define SA_CARGRP_BASE 0x006A1FF0u
#endif

#ifndef SA_CARGRP_CAPACITY
#define SA_CARGRP_CAPACITY 34u
#endif

#ifndef SA_CARGRP_MEMBERS
#define SA_CARGRP_MEMBERS 23u
#endif

#ifndef SA_CARGRPCNT_BASE
#define SA_CARGRPCNT_BASE 0x006A2690u
#endif

#ifndef SA_PEDGRP_BASE
#define SA_PEDGRP_BASE 0x006A1690u
#endif

#ifndef SA_PEDGRP_CAPACITY
#define SA_PEDGRP_CAPACITY 57u
#endif

#ifndef SA_PEDGRPCNT_BASE
#define SA_PEDGRPCNT_BASE 0x006A2610u
#endif

namespace gtasa::wideids
{
    constexpr uint32_t kOriginalModelInfoPtrs = 0x007A8780u;     // where the PS2 game keeps the table
    constexpr uint32_t kModelInfoPtrs = SA_MODELINFO_PTRS_BASE;  // where this build's recompiled code reads it
    constexpr uint32_t kOriginalStreamingInfo = 0x007C3C70u;     // CStreamingInfo[0x4DD3], 12 bytes each
    constexpr uint32_t kStreamingInfo = SA_STREAMINFO_BASE;       // where this build's recompiled code reads it
    constexpr uint32_t kOriginalCarGenerators = 0x007BC770u;     // CTheCarGenerators::CarGeneratorArray[400], 0x20 bytes each
    constexpr uint32_t kCarGenerators = SA_CARGEN_BASE;          // where this build's recompiled code reads it
    constexpr uint32_t kCarGenStride = 0x20u;
    constexpr uint32_t kCarGenRelocBase = 0x09F80000u;           // relocated car generator array base inside kBlockBase
    constexpr uint32_t kCarGenRelocCapacity = 1000u;             // PC parity target (parsed by tools/relocate_tables.py)
    constexpr uint32_t kCarGenCapacity = SA_CARGEN_CAPACITY;     // active capacity (400 when unrelocated, 1000 when relocated)
    constexpr uint32_t kOriginalImageTable = 0x007FE850u;        // CStreaming::ms_files[8], 0x24 bytes each (name[0x20], startSector)
    constexpr uint32_t kImageTable = SA_IMAGE_BASE;              // where this build's recompiled code reads it
    constexpr uint32_t kImageStride = 0x24u;
    constexpr uint32_t kImageRelocBase = 0x09F90000u;            // relocated archive table base inside kBlockBase
    constexpr uint32_t kImageRelocCapacity = 120u;               // PC target (fastman92) (parsed by tools/relocate_tables.py)
    constexpr uint32_t kImageCapacity = SA_IMAGE_CAPACITY;       // active capacity (8 when unrelocated, 120 when relocated)
    constexpr uint32_t kOriginalObjectDat = 0x006A2F70u;         // CObjectData::ms_aObjectInfo[160], 0x50 bytes each (5 built-in + 155 from OBJECT.DAT)
    constexpr uint32_t kObjectDat = SA_OBJECTDAT_BASE;           // where this build's recompiled code reads it
    constexpr uint32_t kObjectDatStride = 0x50u;
    constexpr uint32_t kObjectDatRelocBase = 0x09FA0000u;        // relocated object.dat physics table base inside kBlockBase
    constexpr uint32_t kObjectDatRelocCapacity = 500u;           // PC parity target (fastman92) (parsed by tools/relocate_tables.py)
    constexpr uint32_t kObjectDatCapacity = SA_OBJECTDAT_CAPACITY; // active capacity (160 when unrelocated, 500 when relocated)
    constexpr uint32_t kOriginalCarCols = 0x007B7320u;            // CVehicleModelInfo::ms_vehicleColourTable[128], 4 bytes each (RGBA)
    constexpr uint32_t kCarCols = SA_CARCOLS_BASE;                // where this build's recompiled code reads it
    constexpr uint32_t kCarColsStride = 4u;
    constexpr uint32_t kCarColsRelocBase = 0x09FA9C40u;           // relocated colour table base inside kBlockBase (right after objdat)
    constexpr uint32_t kCarColsRelocCapacity = 400u;              // PC adjuster parity target (parsed by tools/relocate_tables.py)
    constexpr uint32_t kCarColsCapacity = SA_CARCOLS_CAPACITY;    // active capacity (128 when unrelocated, 400 when relocated)
    constexpr uint32_t kCarColsByteLimit = 256u;                  // CVehicle/CVehicleModelInfo/save store colour indices as uint8_t (0..255)
    constexpr uint32_t kOriginalDarkel = 0x008014E0u;             // CDarkel::RegisteredKills[800][2], int16_t[2] = 4 B each
    constexpr uint32_t kDarkel = SA_DARKEL_BASE;                  // where this build's recompiled code reads it
    constexpr uint32_t kDarkelStride = 4u;
    constexpr uint32_t kDarkelRelocBase = 0x09FAA280u;            // relocated kill-stats table base inside kBlockBase (right after carcols)
    constexpr uint32_t kDarkelCapacity = SA_DARKEL_CAPACITY;      // active capacity (800 when unrelocated, kModelSlots when relocated)
    constexpr uint32_t kOriginalVisList = 0x00703BC0u;            // CRenderer::ms_aVisibleEntityPtrs[1000], 4 B each
    constexpr uint32_t kVisList = SA_VISLIST_BASE;
    constexpr uint32_t kVisListStride = 4u;
    constexpr uint32_t kVisListRelocBase = 0x09FE0000u;           // relocated visible entity list inside kBlockBase
    constexpr uint32_t kVisListRelocCapacity = 3000u;             // PC parity target (parsed by tools/relocate_tables.py)
    constexpr uint32_t kVisListCapacity = SA_VISLIST_CAPACITY;
    constexpr uint32_t kOriginalLodList = 0x00704B80u;            // CRenderer::ms_aVisibleLodPtrs[1000], 4 B each
    constexpr uint32_t kLodList = SA_LODLIST_BASE;
    constexpr uint32_t kLodListStride = 4u;
    constexpr uint32_t kLodListRelocBase = 0x09FE3000u;           // relocated visible LOD list inside kBlockBase
    constexpr uint32_t kLodListRelocCapacity = 3000u;             // PC parity target (parsed by tools/relocate_tables.py)
    constexpr uint32_t kLodListCapacity = SA_LODLIST_CAPACITY;
    constexpr uint32_t kOriginalInvList = 0x00705C40u;            // CRenderer::ms_aInVisibleEntityPtrs[149], 4 B each
    constexpr uint32_t kInvList = SA_INVLIST_BASE;
    constexpr uint32_t kInvListStride = 4u;
    constexpr uint32_t kInvListRelocBase = 0x09FE6000u;           // relocated invisible entity list inside kBlockBase
    constexpr uint32_t kInvListRelocCapacity = 300u;              // PC parity target (parsed by tools/relocate_tables.py)
    constexpr uint32_t kInvListCapacity = SA_INVLIST_CAPACITY;
    constexpr uint32_t kOriginalScratchLod = 0x70000018u;         // AddToLodRenderList scratchpad list (~1019 x 8 B)
    constexpr uint32_t kScratchLod = SA_SCRATCHLOD_BASE;
    constexpr uint32_t kScratchLodStride = 8u;
    constexpr uint32_t kScratchLodRelocBase = 0x09FF0000u;        // relocated scratchpad LOD list inside kBlockBase (64 KB-aligned)
    constexpr uint32_t kScratchLodRelocCapacity = 4096u;          // 32 KB (4096 x 8 B, >3000 target) (parsed by tools/relocate_tables.py)
    constexpr uint32_t kScratchLodCapacity = SA_SCRATCHLOD_CAPACITY;
    constexpr uint32_t kOriginalLoadedVeh = 0x007FE6B0u;          // CStreaming::ms_vehiclesLoaded[8], int32_t = 4 B each
    constexpr uint32_t kLoadedVeh = SA_LOADEDVEH_BASE;
    constexpr uint32_t kLoadedVehStride = 4u;
    constexpr uint32_t kLoadedVehRelocBase = 0x09FE7000u;         // relocated loaded-vehicle list inside kBlockBase (between invlist and scratchlod)
    constexpr uint32_t kLoadedVehRelocCapacity = 64u;             // power-of-2 >= 62 (FLA parity) (parsed by tools/relocate_tables.py)
    constexpr uint32_t kLoadedVehCapacity = SA_LOADEDVEH_CAPACITY;
    constexpr uint32_t kLoadedVehCountAddr = 0x0066BE18u;         // CStreaming::ms_numVehiclesLoaded ($gp + 0xD28)
    constexpr uint32_t kOriginalCarGrp = 0x006A1FF0u;             // CPopulation::m_CarGroups[34][23], uint16_t = 46 B/group
    constexpr uint32_t kCarGrp = SA_CARGRP_BASE;
    constexpr uint32_t kCarGrpRelocBase = 0x09FE8000u;            // relocated car group table inside kBlockBase (between loadedveh and scratchlod)
    constexpr uint32_t kCarGrpRelocCapacity = 64u;                // group count capacity (PC fastman92 63/64) (parsed by tools/relocate_tables.py)
    constexpr uint32_t kCarGrpRelocMembers = 64u;                 // per-group slot stride in memory (power of 2; loader caps at 63) (parsed by tools/relocate_tables.py)
    constexpr uint32_t kCarGrpCapacity = SA_CARGRP_CAPACITY;
    constexpr uint32_t kCarmodsInlineSlots = 18u;                 // CVehicleModelInfo +0x86 s16[18], in guest RAM
    constexpr uint32_t kCarmodsSlots = SA_CARMODS_SLOTS;          // total per model (>= 18: the rest in the host side table)
    constexpr uint32_t kCarGrpMembers = SA_CARGRP_MEMBERS;
    constexpr uint32_t kCarGrpStride = kCarGrpMembers * 2u;       // bytes per car group (46 unrelocated, 128 relocated)
    constexpr uint32_t kCarGrpMaxPerGroup = (kCarGrpMembers == 64u) ? 63u : kCarGrpMembers;
    constexpr uint32_t kOriginalCarGrpCnt = 0x006A2690u;          // CPopulation::m_nNumCarsInGroup[34], uint16_t = 2 B each
    constexpr uint32_t kCarGrpCnt = SA_CARGRPCNT_BASE;
    constexpr uint32_t kCarGrpCntRelocBase = 0x09FEA000u;         // relocated car group counts inside kBlockBase
    constexpr uint32_t kCarGrpCntStride = 2u;
    constexpr uint32_t kOriginalPedGrp = 0x006A1690u;             // CPopulation::m_PedGroups[57][21], uint16_t = 42 B/group
    constexpr uint32_t kPedGrp = SA_PEDGRP_BASE;
    constexpr uint32_t kPedGrpRelocBase = 0x09FEA100u;            // relocated ped group table inside kBlockBase
    constexpr uint32_t kPedGrpRelocCapacity = 64u;                // group count capacity (PC fastman92 63/64) (parsed by tools/relocate_tables.py)
    constexpr uint32_t kPedGrpCapacity = SA_PEDGRP_CAPACITY;
    constexpr uint32_t kPedGrpMembers = 21u;
    constexpr uint32_t kPedGrpStride = kPedGrpMembers * 2u;
    constexpr uint32_t kOriginalPedGrpCnt = 0x006A2610u;          // CPopulation::m_nNumPedsInGroup[57], uint16_t = 2 B each
    constexpr uint32_t kPedGrpCnt = SA_PEDGRPCNT_BASE;
    constexpr uint32_t kPedGrpCntRelocBase = 0x09FEAC00u;         // relocated ped group counts inside kBlockBase
    constexpr uint32_t kPedGrpCntStride = 2u;
    constexpr uint32_t kIdExtra = SA_ID_EXTRA;                    // W_model
    constexpr uint32_t kTxdExtra = SA_TXD_EXTRA;                  // W_txd
    constexpr uint32_t kColExtra = SA_COL_EXTRA;                  // W_col
    constexpr uint32_t kIplExtra = SA_IPL_EXTRA;                  // W_ipl
    constexpr uint32_t kTotalIdExtra = kIdExtra + kTxdExtra + kColExtra + kIplExtra;
    constexpr uint32_t kModelSlots = 15080u + kIdExtra;           // model ids (the PS2's 15080 + W_model)
    constexpr uint32_t kDarkelRelocCapacity = kModelSlots;        // every model id (stock + wide ids)
    constexpr uint32_t kTxdBase = 0x3AE8u + kIdExtra;             // first txd streaming id
    constexpr uint32_t kColBase = 0x4902u + kIdExtra + kTxdExtra; // first col streaming id
    constexpr uint32_t kIplBase = 0x4A01u + kIdExtra + kTxdExtra + kColExtra; // first ipl streaming id
    constexpr uint32_t kTxdSlots = 3610u + kTxdExtra;             // CTxdStore slot capacity
    constexpr uint32_t kColSlots = 255u + kColExtra;              // CColStore slot capacity
    constexpr uint32_t kIdBase[8] = {
        0u,
        kTxdBase,
        kColBase,
        kIplBase,
        0x4B01u + kTotalIdExtra,
        0x4B41u + kTotalIdExtra,
        0x4BF5u + kTotalIdExtra,
        0x4DD0u + kTotalIdExtra,
    };
    constexpr uint32_t kStreamIds = 0x4DD3u + kTotalIdExtra;      // total streaming ids
    constexpr uint32_t kBlockBase = 0x09F00000u;                 // the relocated tables' block (ptrs +0, streaming info +0x20000, cargen +0x80000, img +0x90000, objdat +0xA0000, carcols +0xA9C40, darkel +0xAA280, vislist +0xE0000, lodlist +0xE3000, invlist +0xE6000, scratchlod +0xF0000), right below the texture arena
    constexpr uint32_t kBlockBytes = 0x100000u;                  // the relocated tables' block [base, base + 1 MB) is kept out of the heap
    constexpr bool relocated() { return kModelInfoPtrs != kOriginalModelInfoPtrs || kStreamingInfo != kOriginalStreamingInfo || kCarGenerators != kOriginalCarGenerators || kImageTable != kOriginalImageTable || kObjectDat != kOriginalObjectDat || kCarCols != kOriginalCarCols || kDarkel != kOriginalDarkel || kVisList != kOriginalVisList || kLodList != kOriginalLodList || kInvList != kOriginalInvList || kScratchLod != kOriginalScratchLod || kLoadedVeh != kOriginalLoadedVeh || kCarGrp != kOriginalCarGrp || kCarGrpCnt != kOriginalCarGrpCnt || kPedGrp != kOriginalPedGrp || kPedGrpCnt != kOriginalPedGrpCnt; }

    static_assert(kCarGenerators != kOriginalCarGenerators || kCarGenCapacity == 400u,
                  "unrelocated CTheCarGenerators::CarGeneratorArray at 0x007BC770 cannot exceed 400 entries");
    static_assert(kCarGenerators == kOriginalCarGenerators ||
                      (kCarGenerators >= kBlockBase &&
                       kCarGenerators + kCarGenCapacity * kCarGenStride <= kBlockBase + kBlockBytes &&
                       kCarGenerators >= 0x09F20000u + 0x3A9C8u + 12u * kTotalIdExtra),
                  "relocated CTheCarGenerators::CarGeneratorArray must fit in kBlockBase without overlapping CStreamingInfo");
    static_assert(kImageTable != kOriginalImageTable || kImageCapacity == 8u,
                  "unrelocated CStreaming::ms_files at 0x007FE850 cannot exceed 8 entries");
    static_assert(kImageTable == kOriginalImageTable ||
                      (kImageTable >= kBlockBase &&
                       kImageTable + kImageCapacity * kImageStride <= kBlockBase + kBlockBytes &&
                       kImageTable >= kCarGenRelocBase + kCarGenRelocCapacity * kCarGenStride),
                  "relocated CStreaming::ms_files must fit in kBlockBase without overlapping CarGeneratorArray");
    static_assert(kObjectDat != kOriginalObjectDat || kObjectDatCapacity == 160u,
                  "unrelocated CObjectData::ms_aObjectInfo at 0x006A2F70 cannot exceed 160 entries");
    static_assert(kObjectDat == kOriginalObjectDat ||
                      (kObjectDat >= kBlockBase &&
                       kObjectDat + kObjectDatCapacity * kObjectDatStride <= kBlockBase + kBlockBytes &&
                       kObjectDat >= kImageRelocBase + kImageRelocCapacity * kImageStride),
                  "relocated CObjectData::ms_aObjectInfo must fit in kBlockBase without overlapping CStreaming::ms_files");
    static_assert(kCarCols != kOriginalCarCols || kCarColsCapacity == 128u,
                  "unrelocated CVehicleModelInfo::ms_vehicleColourTable at 0x007B7320 cannot exceed 128 entries");
    static_assert(kCarCols == kOriginalCarCols ||
                      (kCarCols >= kBlockBase &&
                       kCarCols + kCarColsCapacity * kCarColsStride <= kBlockBase + kBlockBytes &&
                       kCarCols >= kObjectDatRelocBase + kObjectDatRelocCapacity * kObjectDatStride),
                  "relocated CVehicleModelInfo::ms_vehicleColourTable must fit in kBlockBase without overlapping CObjectData::ms_aObjectInfo");
    static_assert(kDarkel != kOriginalDarkel || kDarkelCapacity == 800u,
                  "unrelocated CDarkel::RegisteredKills at 0x008014E0 cannot exceed 800 entries");
    static_assert(kDarkel == kOriginalDarkel ||
                      (kDarkel >= kBlockBase &&
                       kDarkel + ((kDarkelCapacity + 7u) & ~7u) * kDarkelStride <= kBlockBase + kBlockBytes &&
                       kDarkel >= kCarColsRelocBase + kCarColsRelocCapacity * kCarColsStride),
                  "relocated CDarkel::RegisteredKills must fit in kBlockBase without overlapping CVehicleModelInfo::ms_vehicleColourTable");
    static_assert(kVisList != kOriginalVisList || kVisListCapacity == 1000u,
                  "unrelocated CRenderer::ms_aVisibleEntityPtrs at 0x00703BC0 cannot exceed 1000 entries");
    static_assert(kVisList == kOriginalVisList ||
                      (kVisList >= kBlockBase &&
                       kVisList + kVisListCapacity * kVisListStride <= kBlockBase + kBlockBytes &&
                       kVisList >= kDarkelRelocBase + ((kDarkelRelocCapacity + 7u) & ~7u) * kDarkelStride),
                  "relocated CRenderer::ms_aVisibleEntityPtrs must fit in kBlockBase without overlapping CDarkel::RegisteredKills");
    static_assert(kLodList != kOriginalLodList || kLodListCapacity == 1000u,
                  "unrelocated CRenderer::ms_aVisibleLodPtrs at 0x00704B80 cannot exceed 1000 entries");
    static_assert(kLodList == kOriginalLodList ||
                      (kLodList >= kBlockBase &&
                       kLodList + kLodListCapacity * kLodListStride <= kBlockBase + kBlockBytes &&
                       kLodList >= kVisListRelocBase + kVisListRelocCapacity * kVisListStride),
                  "relocated CRenderer::ms_aVisibleLodPtrs must fit in kBlockBase without overlapping ms_aVisibleEntityPtrs");
    static_assert(kInvList != kOriginalInvList || kInvListCapacity == 149u,
                  "unrelocated CRenderer::ms_aInVisibleEntityPtrs at 0x00705C40 cannot exceed 149 entries");
    static_assert(kInvList == kOriginalInvList ||
                      (kInvList >= kBlockBase &&
                       kInvList + kInvListCapacity * kInvListStride <= kBlockBase + kBlockBytes &&
                       kInvList >= kLodListRelocBase + kLodListRelocCapacity * kLodListStride),
                  "relocated CRenderer::ms_aInVisibleEntityPtrs must fit in kBlockBase without overlapping ms_aVisibleLodPtrs");
    static_assert(kScratchLod != kOriginalScratchLod || kScratchLodCapacity == 1019u,
                  "unrelocated scratchpad LOD list at 0x70000018 cannot exceed 1019 entries");
    static_assert(kScratchLod == kOriginalScratchLod ||
                      (kScratchLod >= kBlockBase &&
                       kScratchLod + kScratchLodCapacity * kScratchLodStride <= kBlockBase + kBlockBytes &&
                       kScratchLod >= kInvListRelocBase + kInvListRelocCapacity * kInvListStride &&
                       (kScratchLod & 0xFFFFu) == 0u &&
                       ((kScratchLod >> 16) == ((kScratchLod + kScratchLodCapacity * kScratchLodStride - 1u) >> 16))),
                  "relocated scratchpad LOD list must be 64 KB-aligned, fit in one 64 KB page inside kBlockBase without overlapping ms_aInVisibleEntityPtrs");
    static_assert(kLoadedVeh != kOriginalLoadedVeh || kLoadedVehCapacity == 8u,
                  "unrelocated CStreaming::ms_vehiclesLoaded at 0x007FE6B0 cannot exceed 8 entries");
    static_assert(kLoadedVeh == kOriginalLoadedVeh ||
                      (kLoadedVeh >= kBlockBase &&
                       kLoadedVeh + kLoadedVehCapacity * kLoadedVehStride <= kBlockBase + kBlockBytes &&
                       kLoadedVeh >= kInvListRelocBase + kInvListRelocCapacity * kInvListStride &&
                       (kScratchLod == kOriginalScratchLod || kLoadedVeh + kLoadedVehCapacity * kLoadedVehStride <= kScratchLod)),
                  "relocated CStreaming::ms_vehiclesLoaded must fit in kBlockBase without overlapping ms_aInVisibleEntityPtrs or the scratchpad LOD list");
    static_assert(kCarGrp != kOriginalCarGrp || (kCarGrpCapacity == 34u && kCarGrpMembers == 23u),
                  "unrelocated CPopulation::m_CarGroups at 0x006A1FF0 cannot exceed 34x23 entries");
    static_assert(kCarGrp == kOriginalCarGrp ||
                      (kCarGrp >= kBlockBase &&
                       kCarGrp + kCarGrpCapacity * kCarGrpStride <= kBlockBase + kBlockBytes &&
                       (kLoadedVeh == kOriginalLoadedVeh || kCarGrp >= kLoadedVeh + kLoadedVehCapacity * kLoadedVehStride) &&
                       (kScratchLod == kOriginalScratchLod || kCarGrp + kCarGrpCapacity * kCarGrpStride <= kScratchLod)),
                  "relocated CPopulation::m_CarGroups must fit in kBlockBase without overlapping loadedveh or scratchlod");
    static_assert(kCarGrpCnt != kOriginalCarGrpCnt || kCarGrpCapacity == 34u,
                  "unrelocated m_nNumCarsInGroup at 0x006A2690 cannot exceed 34 entries");
    static_assert(kCarGrpCnt == kOriginalCarGrpCnt ||
                      (kCarGrpCnt >= kBlockBase &&
                       kCarGrpCnt + kCarGrpCapacity * kCarGrpCntStride <= kBlockBase + kBlockBytes &&
                       (kCarGrp == kOriginalCarGrp || kCarGrpCnt >= kCarGrp + kCarGrpCapacity * kCarGrpStride) &&
                       (kScratchLod == kOriginalScratchLod || kCarGrpCnt + kCarGrpCapacity * kCarGrpCntStride <= kScratchLod)),
                  "relocated m_nNumCarsInGroup must fit in kBlockBase without overlapping m_CarGroups or scratchlod");
    static_assert(kPedGrp != kOriginalPedGrp || kPedGrpCapacity == 57u,
                  "unrelocated CPopulation::m_PedGroups at 0x006A1690 cannot exceed 57 entries");
    static_assert(kPedGrp == kOriginalPedGrp ||
                      (kPedGrp >= kBlockBase &&
                       kPedGrp + kPedGrpCapacity * kPedGrpStride <= kBlockBase + kBlockBytes &&
                       (kCarGrpCnt == kOriginalCarGrpCnt || kPedGrp >= kCarGrpCnt + kCarGrpCapacity * kCarGrpCntStride) &&
                       (kScratchLod == kOriginalScratchLod || kPedGrp + kPedGrpCapacity * kPedGrpStride <= kScratchLod)),
                  "relocated CPopulation::m_PedGroups must fit in kBlockBase without overlapping cargrpcnt or scratchlod");
    static_assert(kPedGrpCnt != kOriginalPedGrpCnt || kPedGrpCapacity == 57u,
                  "unrelocated m_nNumPedsInGroup at 0x006A2610 cannot exceed 57 entries");
    static_assert(kPedGrpCnt == kOriginalPedGrpCnt ||
                      (kPedGrpCnt >= kBlockBase &&
                       kPedGrpCnt + kPedGrpCapacity * kPedGrpCntStride <= kBlockBase + kBlockBytes &&
                       (kPedGrp == kOriginalPedGrp || kPedGrpCnt >= kPedGrp + kPedGrpCapacity * kPedGrpStride) &&
                       (kScratchLod == kOriginalScratchLod || kPedGrpCnt + kPedGrpCapacity * kPedGrpCntStride <= kScratchLod)),
                  "relocated m_nNumPedsInGroup must fit in kBlockBase without overlapping m_PedGroups or scratchlod");
    static_assert(kCarmodsSlots >= kCarmodsInlineSlots && kCarmodsSlots <= 256u,
                  "SA_CARMODS_SLOTS: 18 (stock, +0xAA m_anRemapTxds starts right after slot 17) up to 256 (host side table)");
}
