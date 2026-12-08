#!/usr/bin/env python3
"""[sa] Relocate the game's model-info pointer table (CModelInfo::ms_modelInfoPtrs, 0x7A8780, 15080 x 4 bytes) inside the
generated C++ (docs/MODS_IDS.md "Wide ids", docs/PS2RECOMP_PATCHES.md).

    python tools/relocate_tables.py apply GENDIR [--base 0x09F00000]   rewrite the generated code (idempotent)
    python tools/relocate_tables.py check GENDIR                       0 = no un-relocated reference is left
    python tools/relocate_tables.py sites GENDIR [LO HI]               list every site whose effective address is in [LO, HI)

The recompiled code reaches the table as `lui rX, 0x7B` ... `addiu rY, rX, -0x7880` (the base), `addu` the id * 4, then a
load; a few sites use a constant id (`lw rt, off(rX)` right after the `lui`). Every such instruction is found by tracking the
`lui` that feeds its base register (reset at every write of that register, call, and function start) and the one literal of its
C++ is shifted by (new base - old base): the instruction then yields the new address, whatever it does with it. Only
addresses in [0x7A8780, 0x7B7320) are touched (the next array begins at 0x7B7320, it is not part of the table).
Patched lines carry the marker `/*[sa-reloc]*/`. `generated-sa/` itself is never committed; tools/recompile.py runs this on
the fresh output unless SA_RELOCATE_IDS=0. The runtime must give the new block (src/game/sa_wideids.cpp) and keeps the old one.
"""
import json
import os
import re
import sys

def _read_wideids_const(name, default):
    hdr = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src", "game", "sa_wideids.h")
    try:
        with open(hdr, encoding="utf-8") as fh:
            m = re.search(r"\b" + re.escape(name) + r"\s*=\s*(0x[0-9A-Fa-f]+|\d+)u?\s*;", fh.read())
        return int(m.group(1), 0) if m else default
    except OSError:
        return default


CARGEN_RELOC_BASE = _read_wideids_const("kCarGenRelocBase", 0x09F80000)
CARGEN_RELOC_CAP = _read_wideids_const("kCarGenRelocCapacity", 1000)
IMAGE_RELOC_BASE = _read_wideids_const("kImageRelocBase", 0x09F90000)
IMAGE_RELOC_CAP = _read_wideids_const("kImageRelocCapacity", 120)
OBJECTDAT_RELOC_BASE = _read_wideids_const("kObjectDatRelocBase", 0x09FA0000)
OBJECTDAT_RELOC_CAP = _read_wideids_const("kObjectDatRelocCapacity", 500)
CARCOLS_RELOC_BASE = _read_wideids_const("kCarColsRelocBase", 0x09FA9C40)
CARCOLS_RELOC_CAP = _read_wideids_const("kCarColsRelocCapacity", 400)
DARKEL_RELOC_BASE = _read_wideids_const("kDarkelRelocBase", 0x09FAA280)
VISLIST_RELOC_BASE = _read_wideids_const("kVisListRelocBase", 0x09FE0000)
VISLIST_RELOC_CAP = _read_wideids_const("kVisListRelocCapacity", 3000)
LODLIST_RELOC_BASE = _read_wideids_const("kLodListRelocBase", 0x09FE3000)
LODLIST_RELOC_CAP = _read_wideids_const("kLodListRelocCapacity", 3000)
INVLIST_RELOC_BASE = _read_wideids_const("kInvListRelocBase", 0x09FE6000)
INVLIST_RELOC_CAP = _read_wideids_const("kInvListRelocCapacity", 300)
SCRATCHLOD_RELOC_BASE = _read_wideids_const("kScratchLodRelocBase", 0x09FF0000)
SCRATCHLOD_RELOC_CAP = _read_wideids_const("kScratchLodRelocCapacity", 4096)
LOADEDVEH_RELOC_BASE = _read_wideids_const("kLoadedVehRelocBase", 0x09FE7000)
LOADEDVEH_RELOC_CAP = _read_wideids_const("kLoadedVehRelocCapacity", 64)
CARGRP_RELOC_BASE = _read_wideids_const("kCarGrpRelocBase", 0x09FE8000)
CARGRP_RELOC_CAP = _read_wideids_const("kCarGrpRelocCapacity", 64)
CARGRP_RELOC_MEMBERS = _read_wideids_const("kCarGrpRelocMembers", 64)
CARGRPCNT_RELOC_BASE = _read_wideids_const("kCarGrpCntRelocBase", 0x09FEA000)
PEDGRP_RELOC_BASE = _read_wideids_const("kPedGrpRelocBase", 0x09FEA100)
PEDGRP_RELOC_CAP = _read_wideids_const("kPedGrpRelocCapacity", 64)
PEDGRPCNT_RELOC_BASE = _read_wideids_const("kPedGrpCntRelocBase", 0x09FEAC00)

# name: (old base, old size in bytes, default new base, alignment of a legal effective address)
TABLES = {
    "ptrs": (0x7A8780, 15080 * 4, 0x09F00000, 4),     # CModelInfo::ms_modelInfoPtrs; 0x7B7320 (the next array) is not part of it
    "stream": (0x7C3C70, 0x3A9C8, 0x09F20000, 1),  # CStreamingInfo, 12 B each: 0x4DD3 ids, then spare entries and the 4 list-head nodes at 0x7FE608..0x7FE62C (ids 20002..20005); fields at +2, +4, +6, +7, +8 are legal
    "cargen": (0x7BC770, 400 * 0x20, CARGEN_RELOC_BASE, 4),  # CTheCarGenerators::CarGeneratorArray[400], 0x20 B each; next symbol at 0x7BF970
    "img": (0x7FE850, 8 * 0x24, IMAGE_RELOC_BASE, 1),  # CStreaming::ms_files[8], 0x24 B each; next symbol ms_rwObjectInstances at 0x7FE970
    "objdat": (0x6A2F70, 160 * 0x50, OBJECTDAT_RELOC_BASE, 1),  # CObjectData::ms_aObjectInfo[160], 0x50 B each; byte fields at +0x1C/+0x1D/+0x1E/+0x1F/+0x20/+0x4C
    "carcols": (0x7B7320, 128 * 4, CARCOLS_RELOC_BASE, 1),  # CVehicleModelInfo::ms_vehicleColourTable[128], 4 B each (RGBA); byte offsets +1/+2 read G/B directly; wheel table follows at 0x7B7520
    "darkel": (0x8014E0, 800 * 4, DARKEL_RELOC_BASE, 4),  # CDarkel::RegisteredKills[800][2], int16_t[2] = 4 B each
    "vislist": (0x703BC0, 1000 * 4, VISLIST_RELOC_BASE, 4),  # CRenderer::ms_aVisibleEntityPtrs[1000], 4 B each
    "lodlist": (0x704B80, 1000 * 4, LODLIST_RELOC_BASE, 4),  # CRenderer::ms_aVisibleLodPtrs[1000], 4 B each
    "invlist": (0x705C40, 149 * 4, INVLIST_RELOC_BASE, 4),  # CRenderer::ms_aInVisibleEntityPtrs[149], 4 B each
    "loadedveh": (0x7FE6B0, 8 * 4, LOADEDVEH_RELOC_BASE, 4),  # CStreaming::ms_vehiclesLoaded[8], int32_t = 4 B each; next symbol at 0x7FE6D0
    "cargrp": (0x6A1FF0, 34 * 23 * 2, CARGRP_RELOC_BASE, 2),  # CPopulation::m_CarGroups[34][23], uint16_t = 46 B/group
    "cargrpcnt": (0x6A2690, 34 * 2, CARGRPCNT_RELOC_BASE, 2),  # CPopulation::m_nNumCarsInGroup[34], uint16_t = 2 B each
    "pedgrp": (0x6A1690, 57 * 21 * 2, PEDGRP_RELOC_BASE, 2),  # CPopulation::m_PedGroups[57][21], uint16_t = 42 B/group
    "pedgrpcnt": (0x6A2610, 57 * 2, PEDGRPCNT_RELOC_BASE, 2),  # CPopulation::m_nNumPedsInGroup[57], uint16_t = 2 B each
}
# Scratchpad LOD render list (0x70000018..0x70002000, 1019 x 8 B): patched by exact PCs (not TABLES) so unrelated 0x7000 scratchpad uses are untouched.
SPECIAL_TABLES = {
    "scratchlod": (0x70000018, SCRATCHLOD_RELOC_BASE),
    "carmods": (0x00000086, 0x09000000),  # NOT a guest table: CVehicleModelInfo +0x86 upgrades s16[18] keep 18 inline slots, more live in a host side table (exact PCs only; the "base" is a dummy, only the stamp's capacity is used)
}
CARMODS_RELOC_SLOTS = 64  # total upgrade slots a model may hold (18 inline in guest RAM + 46 in the host side table), stamp capacity -> SA_CARMODS_SLOTS
# Exact PCs of CVehicleModelInfo::m_anUpgrades[18] (+0x86): writes in LoadCarMods (ovl_fileload.cpp), reads in script opcode (fn_0049D730) and in the "is this part fitted to the vehicle's model" loop (fn_004F27D0, bound 18 -> CARMODS_RELOC_SLOTS at CARMODS_BOUND_PCS).
CARMODS_WRITE_PCS = {
    0x894DAC: "saCarmodsWriteUpgrade(rdram, GPR_U32(ctx, 16), GPR_U32(ctx, 17) - 1u, (int16_t)GPR_U32(ctx, 3));",  # LoadCarMods loop (`sh $v1, 0x86($v0)`)
    0x894DF0: "saCarmodsWriteUpgrade(rdram, GPR_U32(ctx, 16), GPR_U32(ctx, 17), (int16_t)GPR_U32(ctx, 3));",       # LoadCarMods hydraulics (`sh $v1, 0x86($v0)`)
    0x894E14: "saCarmodsWriteUpgrade(rdram, GPR_U32(ctx, 16), GPR_U32(ctx, 17) + 1u, (int16_t)GPR_U32(ctx, 3));",  # LoadCarMods stereo (`sh $v1, 0x86($v0)`)
}
CARMODS_BOUND_PCS = {0x4F28DC, 0x4F28FC}  # fn_004F27D0 loop `slti $v0, $v1, 0x12` (entry jump's delay slot + the loop tail)
CARMODS_READ_PCS = {
    0x4F28E4: "{ constexpr uint32_t ps2AccessPc = 0x4f28e4u; SET_GPR_S32(ctx, 2, (int32_t)saCarmodsReadUpgrade(rdram, GPR_U32(ctx, 7), GPR_U32(ctx, 3))); }",  # fn_004F27D0 `lh $v0, 0x86($v0)`: $a3 = model info, $v1 = slot (v0 was a3 + 2*v1)
    0x49F2C0: "{ constexpr uint32_t ps2AccessPc = 0x49f2c0u; SET_GPR_S32(ctx, 2, (int32_t)saCarmodsReadUpgrade(rdram, GPR_U32(ctx, 4), (GPR_U32(ctx, 2) - GPR_U32(ctx, 4)) >> 1)); }",  # script `lh $v0, 0x86($v0)`
}
# 0x1AA22C (`addiu $v0, $v0, 0x2F70` in fn_001A9E10) is the end sentinel of the preceding 0x6A2970..0x6A2F70 array (32 x 0x30 B), NOT ms_aObjectInfo.
OBJECTDAT_EXCLUDE_PCS = {0x1AA22C}
# 0x8020D0 (`addiu $reg, $reg, 0x20D0`, 29 sites in 10 CStats files) is CStats::StatTypesInt - 120 * 4 (StatTypesInt starts at 0x8022B0), NOT CDarkel::RegisteredKills.
DARKEL_EXCLUDE_ADDRS = {0x8020D0}
# Exact PCs of `slti $reg, $idx, 0x320` (800) bounding CDarkel::RegisteredKills (not 0x3D408C or 0x2ED574).
DARKEL_BOUND_PCS = {
    0x2D23E8,  # CDarkel::ResetModelsKilledByPlayer (`slti $v1, $a1, 0x320`)
}
# Exact PCs of `slti $at, $v1, 0x95` (149) bounding CRenderer::ms_aInVisibleEntityPtrs.
INVLIST_BOUND_PCS = {
    0x272AF0,  # CRenderer::ScanSectorList_Sub (`slti $at, $v1, 0x95`)
}
# Exact PCs of `slti/addiu ..., 0x8` bounding CStreaming::ms_vehiclesLoaded[8].
LOADEDVEH_BOUND_PCS = {
    0x1ACE44,  # fn_001ACB70
    0x1AD27C,  # fn_001AD050
    0x2C1904,  # CStreaming::RemoveModel
    0x2CABAC,  # fn_002CA8D0
    0x2CACAC,  # fn_002CA8D0
    0x2CACB8,  # fn_002CA8D0 (`addiu $v1, $zero, 0x8`)
    0x2CACFC,  # fn_002CA8D0 (`addiu $a0, $zero, 0x8`)
    0x2CC3DC,  # fn_002CC1C0
    0x2CC7D4,  # fn_002CC6A0
    0x2CCA44,  # fn_002CC800
    0x2CCC5C,  # fn_002CC800
    0x2CEF24,  # fn_002CE690
    0x2CF014,  # fn_002CE690
    0x2CF0BC,  # fn_002CF050
    0x2CF6E4,  # fn_002CF280
    0x2CF96C,  # fn_002CF710
    0x4F4624,  # fn_004F4450
}
# `lw $a0, 0($s0)` right after `addiu $s0, $s0, -0x1950` (the base idiom): the scanner drops the lui constant at that addiu, and the
# recompiler folded the access into the literal FAST_READ32(0x7FE6B0u), which the relocation of the addiu does not reach.
LOADEDVEH_FOLDED_PCS = {
    0x2CEACC,  # fn_002CE690 (`lw $a0, 0x0($s0)`, slot 0)
}
LOADEDVEH_MASK_PCS = {
    0x2CF070,  # fn_002CF050 (`andi $v0, $a1, 0x7` -> cap - 1)
}
LOADEDVEH_WRAP_PCS = {
    0x2CF07C,  # fn_002CF050 (`addiu $v0, $v0, -0x8` -> -cap)
}
# Exact PCs for widening CPopulation::m_CarGroups[34][23] -> [64][64] (cap 63 members, stride 128 B).
CARGRP_BOUND_PCS = {
    0x895F10,  # LoadCarGroups (`slti $v0, $s0, 0x17`)
    0x895F24,  # LoadCarGroups (`slti $at, $s4, 0x17`)
    0x895F48,  # LoadCarGroups (`slti $v0, $s4, 0x17`)
    0x2CB9E4,  # CPopCycle::Update (`slti $v0, $t0, 0x17`)
}
CARGRP_STRIDE_PCS = {
    0x895F60,  # LoadCarGroups (`addiu $s3, $s3, 0x2E`)
    0x2CB9FC,  # CPopCycle (`addiu $a3, $a3, 0x2E`)
    0x2CBC00,  # CPopCycle (`addiu $s7, $s7, 0x2E`)
    0x2CC114,  # fn_002CBDE0 (`addiu $v1, $v1, 0x2E`)
    0x2CC1A4,  # fn_002CBDE0 (`addiu $t0, $t0, 0x2E`)
    0x2CF230,  # fn_002CF0D0 (`addiu $s2, $s2, 0x2E`)
}
# Folded group-base offsets (`group * 46` -> `group * 128`) on `lhu` in CPopCycle/PickGangCar.
CARGRP_FOLDED_OFFSETS = {
    0x1C55DC: (828, 18),   # 0x33C = 18 * 46 (ChooseCarModelToLoad gang car)
    0x2CB898: (828, 18),   # 0x33C = 18 * 46
    0x2CB9C8: (828, 18),   # 0x33C = 18 * 46
    0x2CBE20: (184, 4),    # 0xB8  = 4  * 46
    0x2CBE80: (138, 3),    # 0x8A  = 3  * 46
    0x2CBEE0: (1380, 30),  # 0x564 = 30 * 46
    0x2CBF40: (1426, 31),  # 0x592 = 31 * 46
    0x2CBFA0: (1472, 32),  # 0x5C0 = 32 * 46
    0x2CC000: (1518, 33),  # 0x5EE = 33 * 46
    0x2CC158: (828, 18),   # 0x33C = 18 * 46
    0x2CF128: (1334, 29),  # 0x536 = 29 * 46
    0x2CF1E8: (828, 18),   # 0x33C = 18 * 46
}
# Folded ABSOLUTE slot literals (`lui $at, 0x6A` + `lhu rt, off($at)` became FAST_READ16(0x6Axxxx)): the generic relocation shifts
# the literal by the base delta only, so its `group * 46` offset must be rewritten to `group * stride` (missed by the E6 scan).
CARGRP_ABS_PCS = {
    0x1C5398: (28, 0),  # fn_001C5270 (`lhu $v0, 0x24F8($at)` = m_CarGroups[28][0], the special cop car; 0x24F8 - 0x1FF0 = 28 * 46)
}
CARGRP_FLOAT_PCS = {
    0x1C55B0,  # lui $v0, 0x41B8 (23.0f) -> 0x427C (63.0f)
}
# `group * 46` shift-add sequences in fn_001C5270 and fn_001C56E0 -> `group << 7` (stride 128 B).
CARGRP_MUL_PCS = {
    0x1C5568: "SET_GPR_S32(ctx, 3, (int32_t)SLL32(GPR_U32(ctx, 16), 7));",
    0x1C556C: "/* NOP (cargrp stride=128) */",
    0x1C5574: "/* NOP (cargrp stride=128) */",
    0x1C557C: "/* NOP (cargrp stride=128) */",
    0x1C5584: "/* NOP (cargrp stride=128) */",
    0x1C570C: "SET_GPR_S32(ctx, 3, (int32_t)SLL32(GPR_U32(ctx, 4), 7));",
    0x1C5710: "/* NOP (cargrp stride=128) */",
    0x1C5718: "/* NOP (cargrp stride=128) */",
    0x1C5720: "/* NOP (cargrp stride=128) */",
}
# Exact PCs of the scratchpad LOD render list (0x70000018..0x70002000) in fn_00273CD0 and fn_00273D10.
SCRATCHLOD_LUI_PCS = {0x273CD0, 0x273D14, 0x273D70, 0x273E74, 0x273ED0, 0x273F00}
SCRATCHLOD_BASE_ORI_PCS = {0x273CD4, 0x273D1C, 0x273D74, 0x273E78, 0x273ED4, 0x273F04}
SCRATCHLOD_END_ORI_PCS = {0x273CD8}
# Exact PCs of `slti $reg, $idx, 0x190` (400) bounding CarGeneratorArray (not 0x2967ec model-id < 400 or 0x8982bc stride-0x3C array).
CARGEN_BOUND_PCS = {
    0x29674C,  # CTheCarGenerators::Process
    0x296784,  # CTheCarGenerators::Process
    0x296884,  # CTheCarGenerators::CreateCarGenerator slot search
    0x2968E4,  # CTheCarGenerators::RemoveCarGenerators
    0x296980,  # CTheCarGenerators::Init
    0x897610,  # ovl_mc Save count loop
    0x8976A8,  # ovl_mc Save write loop
    0x89776C,  # ovl_mc Load slot index check
}
# Exact PCs of `slti $reg, $idx, 0x8` (8) bounding CStreaming::ms_files.
IMAGE_BOUND_PCS = {
    0x2BFBD4,  # CStreaming::AddImageToList
    0x8945E0,  # CStreaming::LoadCdDirectory
}
# Exact PCs of `addiu $a1, $zero, 0xE1A` (3610) and `slti $reg, $idx, 0xE1A` (3610) bounding CTxdStore's 3610-slot pool.
TXD_BOUND_PCS = {
    0x300C80,  # CTxdStore::Initialise (`addiu $a1, $zero, 0xE1A`)
    0x244634,  # RwTexDictionaryForAllTextures TXD scan (`slti $v0, $s0, 0xE1A`)
    0x244E10,  # TXD cyclic counter wrap (`slti $a1, $a1, 0xE1A`)
    0x8942F8,  # ovl_fileload CStreaming::Init2 TXD flag loop (`slti $v0, $v1, 0xE1A`)
}
# Exact PCs of `addiu $a1, $zero, 0xFF` (255) and `slti $reg, $idx, 0xFF` (255) bounding CColStore's 255-slot pool.
COL_BOUND_PCS = {
    0x39F0A8,  # CColStore::Initialise (`addiu $a1, $zero, 0xFF`)
    0x39FBAC,  # CColStore::LoadCollision
    0x39FE0C,  # CColStore::RequestCollision
    0x39FFD4,  # CColStore::SetCollisionRequired
    0x3A0180,  # CColStore::RemoveAllCollision
    0x3A01E0,  # CColStore::RemoveAllCollision
    0x3A01FC,  # CColStore::RemoveAllCollision
    0x3A02AC,  # CColStore::RemoveAllCollision / RemoveUnusedCollision
    0x3A038C,  # CColStore::BoundingBoxesPostProcess
    0x3A049C,  # CColStore::AddCollisionNeededAtPosn / BoundingBoxesPostProcess
}
# CColModel::m_nColSlot (+0x28, uint8_t) -> 2-byte alignment padding at +0x2A (uint16_t) when col_extra > 0,
# plus `andi ..., 0xFF` masks on the uint8_t colSlot parameter in CColStore::LoadCollision / LoadCollisionFile.
COL_SLOT_STORE_PCS = {
    0x12BE90,  # CColModel::CColModel (`sb $zero, 0x28($a0)`)
    0x8924E0,  # ovl_fileload CFileLoader::LoadCollisionFile(name, colId)
    0x8926E0,  # ovl_fileload CFileLoader::LoadCollisionFile(data, size, colId)
    0x3C7AA0,  # CFileLoader::LoadCollisionFile EE
    0x58C41C,  # CColAccel::cacheLoadCol
    0x28C9C0,  # 0x28C770 (ped hit col model built at run time: new CColModel, 12 spheres, stored at model info +0x34) `sb $zero, 0x28($s7)`
}
COL_SLOT_LOAD_PCS = {
    0x1B0DE8,  # CColStore::RemoveRef caller
    0x1B137C,  # CColStore::AddRef caller
    0x3C8B24,  # CColStore::GetSlot caller
    0x3C8B00,  # CColStore::GetSlot caller: `if (col->slot)` before 0x3C8B24 (was always false: the byte is no longer written)
    0x39F498,  # CColStore::RemoveCol: `col->slot == slot` before RemoveCollisionVolumes (missed: collision data never freed)
}
COL_SLOT_MASK_PCS = {
    0x39F38C,  # CColStore::LoadCollision (`andi $v0, $a0, 0xFF` before 0x892540)
    0x39F390,  # CColStore::LoadCollision (`andi $v0, $a0, 0xFF` before 0x892540 / 0x3C78A0)
    0x892580,  # ovl_fileload LoadCollisionFile (`andi $s6, $s2, 0xFF` before IncludeModelIndex)
    0x3C78E4,  # CFileLoader::LoadCollisionFile EE (`andi $s5, $s6, 0xFF`)
}
# [sa] LOADFLIP2: the memory-card STREAMING block (ovl_mc CStreaming::Save 0x895210 / Load 0x895290) stays one byte per ORIGINAL
# CStreamingInfo entry (0x4E26 = 20006, the PS2 save format). Shifting these two loop bounds by kTotalIdExtra (as every other
# 0x4E26 loop) made a real PS2 save read 8435 bytes past the block and OR them into loaded TXD / COL / IPL entries (7.5 fps,
# The bounds are NOT shifted (SHIFT_EXCLUDE_PCS); the bound and the step (`addiu $s0,
# $s0, 0xC` in the delay slot) go through src/game/sa_savecompat.cpp: old id k -> its wide id, wide saves of 11-27 still load.
STREAMSAVE_PCS = {
    0x895268: "SET_GPR_U64(ctx, 2, ((int64_t)GPR_S64(ctx, 17) < (int64_t)saStreamSaveBound()) ? 1 : 0);",  # Save `slti $v0, $s1, 0x4E26`
    0x895270: "SET_GPR_S32(ctx, 16, (int32_t)saStreamSaveEntry(GPR_U32(ctx, 17), 0u));",  # Save `addiu $s0, $s0, 0xC` (delay slot)
    0x8952EC: "SET_GPR_U64(ctx, 2, ((int64_t)GPR_S64(ctx, 17) < (int64_t)saStreamLoadBound(rdram, GPR_U32(ctx, 28), GPR_U32(ctx, 29), GPR_U32(ctx, 17))) ? 1 : 0);",  # Load `slti $v0, $s1, 0x4E26`
    0x8952F4: "SET_GPR_S32(ctx, 16, (int32_t)saStreamSaveEntry(GPR_U32(ctx, 17), 1u));",  # Load `addiu $s0, $s0, 0xC` (delay slot)
}
STREAMSAVE_DECL = ('extern "C" uint32_t saStreamSaveBound(); extern "C" uint32_t saStreamSaveEntry(uint32_t, uint32_t); '
                   'extern "C" uint32_t saStreamLoadBound(uint8_t *, uint32_t, uint32_t, uint32_t); ' + "/*[sa-reloc]*/")
SHIFT_EXCLUDE_PCS = {0x895268, 0x8952EC}  # see STREAMSAVE_PCS: the save format keeps the PS2 count
OLD_BASE = TABLES["ptrs"][0]
OLD_END = OLD_BASE + TABLES["ptrs"][1]
DEFAULT_BASE = TABLES["ptrs"][2]
MARK = "/*[sa-reloc]*/"
MARK_SHIFT = "/*[sa-shift]*/"
STAMP = "relocate_tables.json"

INS = re.compile(r"//\s+0x([0-9a-f]+):\s+0x[0-9a-f]+\s+(\S+)\s+(.*)")
STORES = {"sw", "sb", "sh", "sd", "sq", "swc1", "sdc1", "swl", "swr", "sdl", "sdr", "sqc2", "swc2", "sdc2"}
NODEST = {"beq", "bne", "blez", "bgtz", "bltz", "bgez", "beql", "bnel", "blezl", "bgtzl", "bltzl", "bgezl", "bltzal", "bgezal",
          "j", "jr", "bc1t", "bc1f", "bc1tl", "bc1fl", "bc0t", "bc0f", "nop", "sync", "mtc1", "ctc1", "mtc2", "ctc2", "mult",
          "multu", "div", "divu", "mthi", "mtlo", "pmthi", "pmtlo", "cache", "pref", "break"}
CALLS = {"jal", "jalr", "syscall"}
MEM = re.compile(r"^(-?0x[0-9A-Fa-f]+)\((\$\w+)\)$")


def files(root):
    """The .cpp files of a generated folder (ee/ and overlays/ inside it) or of one flat folder of them."""
    subs = [s for s in ("ee", "overlays") if os.path.isdir(os.path.join(root, s))]
    for sub in subs or [""]:
        base = os.path.join(root, sub)
        for dp, _, fs in os.walk(base):
            for f in sorted(fs):
                if f.endswith(".cpp") and (f.startswith("fn_") or f.startswith("ovl_")):
                    yield os.path.join(dp, f)


def parse_imm(s):
    try:
        return int(s, 16)
    except ValueError:
        return None


def scan(path, lo, hi):
    """Yields (line index of the instruction's comment, mnemonic, ops, imm, effective address) for every instruction
    whose effective address is in [lo, hi)."""
    with open(path, errors="replace") as fh:
        lines = fh.read().split("\n")
    lui = {}
    out = []
    has7b = False  # the function loads 0x7B0000 somewhere (the flow-insensitive fallback below needs it)
    for i, line in enumerate(lines):
        if line.startswith("// Function:") or line.startswith("PS2_GUEST_CC void"):
            lui = {}
            has7b = False
            continue
        m = INS.search(line)
        if not m:
            continue
        pc = int(m.group(1), 16)
        mn, ops = m.group(2), m.group(3).replace("(Delay Slot)", "").strip()
        p = [x.strip() for x in ops.split(",")]
        if mn == "lui":
            v = parse_imm(p[1].split()[0]) if len(p) > 1 else None
            if v is not None:
                lui[p[0]] = v << 16
                has7b = has7b or v == 0x7B
            continue
        e = imm = None
        if mn in ("addiu", "ori") and len(p) == 3 and p[1] in lui:
            imm = parse_imm(p[2])
            if imm is not None:
                e = (lui[p[1]] + imm) & 0xFFFFFFFF
        elif p:
            mm = MEM.match(p[-1])
            if mm and mm.group(2) in lui:
                imm = parse_imm(mm.group(1))
                e = (lui[mm.group(2)] + imm) & 0xFFFFFFFF
        if e is None and mn == "addiu" and len(p) == 3 and has7b and parse_imm(p[2]) == -0x7880:
            # the `lui` is on another path (a branch's delay slot, a label): the table's base idiom is unmistakable
            imm, e = -0x7880, OLD_BASE
        if e is not None and lo <= e < hi and not (mn == "ori" and e == 0x7F7F7F) and not (pc in OBJECTDAT_EXCLUDE_PCS and 0x6A2F70 <= e < 0x6A6170) and e not in DARKEL_EXCLUDE_ADDRS:  # 0x7F7F7F: grey colour; 0x1AA22C: end sentinel of 0x6A2970..0x6A2F70; 0x8020D0: CStats::StatTypesInt - 120*4
            out.append((i, mn, ops, imm, e))
        if mn in CALLS:
            lui = {}
        elif mn not in STORES and mn not in NODEST and p and p[0].startswith("$"):
            lui.pop(p[0], None)
    return lines, out


def literal_of(imm):
    return (imm + (1 << 32)) & 0xFFFFFFFF if imm < 0 else imm


def mn_store(comment_line):
    m = INS.search(comment_line)
    return bool(m) and m.group(2) in STORES


def table_of(e, tables):
    for name in tables:
        old, size, _, _ = TABLES[name]
        if old <= e < old + size:
            return name
    return None


def delta_for_id(a, shifts):
    """Per-kind cumulative shift for an id-space constant `a` given (w_model, w_txd, w_col, w_ipl)."""
    w_model, w_txd, w_col, w_ipl = shifts
    d = 0
    if a >= 0x3AE8 - 1:
        d += w_model
    if a >= 0x4902 - 1:
        d += w_txd
    if a >= 0x4A01 - 1:
        d += w_col
    if a >= 0x4B01 - 1:
        d += w_ipl
    return d


def apply(root, new_bases, stamp=True, shift=0, shifts=None):
    """new_bases: {table name: new guest address}."""
    if shifts is None:
        shifts = (shift, 0, 0, 0)
    has_shift = any(shifts)
    tables = [t for t in new_bases if t in TABLES]
    if not tables:
        if stamp:
            write_stamp(root, new_bases, 0, 0, shift, shifts=shifts)
        return 0, 0, []
    lo = min(TABLES[t][0] for t in tables)
    hi = max(TABLES[t][0] + TABLES[t][1] for t in tables)
    changed_files = patched = unmarked = 0
    problems = []
    for path in files(root):
        lines, sites = scan(path, lo, hi)
        todo = []
        for i, mn, ops, imm, e in sites:
            t = table_of(e, tables)
            if t is None:
                continue
            delta = (new_bases[t] - TABLES[t][0]) & 0xFFFFFFFF
            if has_shift and t == "stream":
                sid = (e - TABLES[t][0]) // 12
                if sid >= 0x3AE8:  # S-layout: ids from the first txd on move up by cumulative per-kind deltas
                    delta = (delta + 12 * delta_for_id(sid, shifts)) & 0xFFFFFFFF
            if mn == "ori" or e % TABLES[t][3]:
                problems.append((path, i + 1, mn, ops, "form not handled"))
                continue
            # the instruction's C++ follows its comment up to the next comment
            j = i + 1
            while j < len(lines) and not lines[j].lstrip().startswith("// 0x") and not lines[j].startswith("// Function"):
                j += 1
            blk = "\n".join(lines[i + 1:j])
            if MARK in blk:
                continue  # already relocated
            lit = str(literal_of(imm))
            pat = re.compile(r"(?<![0-9A-Za-z_])" + lit + r"(?![0-9A-Za-z_])")
            new = str((literal_of(imm) + delta) & 0xFFFFFFFF)
            if len(pat.findall(blk)) != 1:
                # the recompiler folded `lui` + offset into an absolute address (FAST_READ32(0x7A8DB4u))
                pat = re.compile(r"(?<![0-9A-Za-z_])0x%Xu(?![0-9A-Za-z_])" % e, re.I)
                new = "0x%Xu" % ((e + delta) & 0xFFFFFFFF)
                n = len(pat.findall(blk))
                if not (n == 1 or (mn in STORES and n == 2)):  # a store names its address twice (trace + write)
                    problems.append((path, i + 1, mn, ops, "literal %s / 0x%X not found once in its C++" % (lit, e)))
                    continue
                todo.append((i, j, pat, new))
                continue
            todo.append((i, j, pat, new))
        if not todo:
            continue
        for i, j, pat, new in todo:
            for k in range(i + 1, j):
                if pat.search(lines[k]):
                    lines[k] = pat.sub(lambda _m, n=new: n + MARK, lines[k], count=0 if mn_store(lines[i]) else 1)
                    break
            patched += 1
        with open(path, "w") as fh:
            fh.write("\n".join(lines))
        changed_files += 1
    if stamp:
        write_stamp(root, new_bases, patched, changed_files, shift, shifts=shifts)
    return changed_files, patched, problems


def write_stamp(root, new_bases, sites=0, nfiles=0, shift=0, shifts=None):
    """The generated folder's marker: the build reads each relocated table's address from it (tools/recompile.py reloc_base)."""
    if shifts is None:
        shifts = (shift, 0, 0, 0)
    tbls = {}
    for t, b in new_bases.items():
        old_b = TABLES[t][0] if t in TABLES else SPECIAL_TABLES[t][0]
        entry = {"old_base": old_b, "new_base": b}
        if t == "cargen":
            entry["capacity"] = CARGEN_RELOC_CAP
        elif t == "img":
            entry["capacity"] = IMAGE_RELOC_CAP
        elif t == "objdat":
            entry["capacity"] = OBJECTDAT_RELOC_CAP
        elif t == "carcols":
            entry["capacity"] = CARCOLS_RELOC_CAP
        elif t == "darkel":
            entry["capacity"] = 15080 + shifts[0]
        elif t == "vislist":
            entry["capacity"] = VISLIST_RELOC_CAP
        elif t == "lodlist":
            entry["capacity"] = LODLIST_RELOC_CAP
        elif t == "invlist":
            entry["capacity"] = INVLIST_RELOC_CAP
        elif t == "scratchlod":
            entry["capacity"] = SCRATCHLOD_RELOC_CAP
        elif t == "loadedveh":
            entry["capacity"] = LOADEDVEH_RELOC_CAP
        elif t == "cargrp":
            entry["capacity"] = CARGRP_RELOC_CAP
            entry["members"] = CARGRP_RELOC_MEMBERS
        elif t == "cargrpcnt":
            entry["capacity"] = CARGRP_RELOC_CAP
        elif t == "pedgrp":
            entry["capacity"] = PEDGRP_RELOC_CAP
        elif t == "pedgrpcnt":
            entry["capacity"] = PEDGRP_RELOC_CAP
        elif t == "carmods":
            entry["capacity"] = CARMODS_RELOC_SLOTS
        tbls[t] = entry
    out = {
        "tables": tbls,
        "sites": sites,
        "files": nfiles,
        "id_extra": shifts[0],
        "txd_extra": shifts[1],
        "col_extra": shifts[2],
        "ipl_extra": shifts[3],
    }
    if "ptrs" in new_bases:  # the first version's keys
        out.update({"old_base": OLD_BASE, "new_base": new_bases["ptrs"]})
    with open(os.path.join(root, STAMP), "w") as fh:
        json.dump(out, fh)


def _apply_bound_pcs(root, pcs, old_val, old_hex, new_val, allowed_ovl, label, allowed_mnemonics=("slti",)):
    """Patch exact `slti/addiu ..., old_hex` capacity bounds at `pcs` (EE + `allowed_ovl`) to `new_val`."""
    if new_val == old_val:
        return 0, []
    patched = 0
    problems = []
    pat = re.compile(r"(?<!ctx, )(?<![0-9A-Za-z_])" + str(old_val) + r"(?![0-9A-Za-z_])")
    for path in files(root):
        bn = os.path.basename(path)
        if bn.startswith("ovl_") and bn != allowed_ovl:
            continue
        with open(path, errors="replace") as fh:
            lines = fh.read().split("\n")
        todo = []
        for i, line in enumerate(lines):
            m = INS.search(line)
            if not m:
                continue
            pc = int(m.group(1), 16)
            if pc not in pcs:
                continue
            mn, ops = m.group(2), m.group(3).replace("(Delay Slot)", "").strip()
            if mn not in allowed_mnemonics or not ops.endswith(old_hex):
                problems.append((path, i + 1, mn, ops, "unexpected %s bound instruction" % label))
                continue
            j = i + 1
            while j < len(lines) and not lines[j].lstrip().startswith("// 0x") and not lines[j].startswith("// Function"):
                j += 1
            blk = "\n".join(lines[i + 1:j])
            if MARK in blk:
                continue
            if len(pat.findall(blk)) != 1:
                problems.append((path, i + 1, mn, ops, "literal %d not found once in its C++" % old_val))
                continue
            todo.append((i, j))
        for i, j in todo:
            for k in range(i + 1, j):
                if pat.search(lines[k]):
                    lines[k] = pat.sub(lambda _m: str(new_val) + MARK, lines[k], count=1)
                    break
            patched += 1
        if todo:
            with open(path, "w") as fh:
                fh.write("\n".join(lines))
    return patched, problems


def _apply_col_slot_pcs(root):
    """Widen CColModel::m_nColSlot (+0x28 uint8_t -> +0x2A uint16_t) at all reader/writer PCs (EE + ovl_fileload.cpp)."""
    patched = 0
    problems = []
    store_re = re.compile(r"WRITE8\(ADD32\((GPR_U32\(ctx,\s*\d+\)),\s*40\),\s*\(uint8_t\)")
    load_re = re.compile(r"\(uint8_t\)READ8\(ADD32\((GPR_U32\(ctx,\s*\d+\)),\s*40\)\)")
    all_pcs = COL_SLOT_STORE_PCS | COL_SLOT_LOAD_PCS
    for path in files(root):
        bn = os.path.basename(path)
        if bn.startswith("ovl_") and bn != "ovl_fileload.cpp":
            continue
        with open(path, errors="replace") as fh:
            lines = fh.read().split("\n")
        todo = []
        for i, line in enumerate(lines):
            m = INS.search(line)
            if not m:
                continue
            pc = int(m.group(1), 16)
            if pc not in all_pcs:
                continue
            mn, ops = m.group(2), m.group(3).replace("(Delay Slot)", "").strip()
            expected_mn = "sb" if pc in COL_SLOT_STORE_PCS else "lbu"
            if mn != expected_mn or "0x28(" not in ops:
                problems.append((path, i + 1, mn, ops, "unexpected CColModel+0x28 instruction"))
                continue
            j = i + 1
            while j < len(lines) and not lines[j].lstrip().startswith("// 0x") and not lines[j].startswith("// Function"):
                j += 1
            blk = "\n".join(lines[i + 1:j])
            if MARK in blk:
                continue
            rx = store_re if pc in COL_SLOT_STORE_PCS else load_re
            if len(rx.findall(blk)) != 1:
                problems.append((path, i + 1, mn, ops, "CColModel+0x28 C++ access not found once"))
                continue
            todo.append((i, j, pc in COL_SLOT_STORE_PCS))
        for i, j, is_store in todo:
            rx = store_re if is_store else load_re
            repl = (r"WRITE16(ADD32(\1, 42" + MARK + r"), (uint16_t)"
                    if is_store else
                    r"(uint16_t)READ16(ADD32(\1, 42" + MARK + r"))")
            for k in range(i + 1, j):
                if rx.search(lines[k]):
                    lines[k] = rx.sub(repl, lines[k], count=1)
                    break
            patched += 1
        if todo:
            with open(path, "w") as fh:
                fh.write("\n".join(lines))
    return patched, problems


def check(root, tables=None, col_extra=0, txd_extra=0):
    tables = tables or list(TABLES)
    ram_tables = [t for t in tables if t in TABLES]
    lo = min(TABLES[t][0] for t in ram_tables) if ram_tables else 0
    hi = max(TABLES[t][0] + TABLES[t][1] for t in ram_tables) if ram_tables else 0
    bound_checks = []
    if "cargen" in tables and CARGEN_RELOC_CAP != 400:
        bound_checks.append((CARGEN_BOUND_PCS, "ovl_mc.cpp", "400 bound"))
    if "img" in tables and IMAGE_RELOC_CAP != 8:
        bound_checks.append((IMAGE_BOUND_PCS, "ovl_fileload.cpp", "8 bound"))
    if "darkel" in tables:
        bound_checks.append((DARKEL_BOUND_PCS, None, "800 darkel bound"))
    if "invlist" in tables and INVLIST_RELOC_CAP != 149:
        bound_checks.append((INVLIST_BOUND_PCS, None, "149 invlist bound"))
    if "scratchlod" in tables:
        bound_checks.append((SCRATCHLOD_LUI_PCS | SCRATCHLOD_BASE_ORI_PCS | SCRATCHLOD_END_ORI_PCS, None, "scratchlod 0x70000018..0x70002000"))
    if "loadedveh" in tables and LOADEDVEH_RELOC_CAP != 8:
        bound_checks.append((LOADEDVEH_BOUND_PCS, None, "8 loadedveh bound"))
        bound_checks.append((LOADEDVEH_MASK_PCS, None, "7 loadedveh mask"))
        bound_checks.append((LOADEDVEH_WRAP_PCS, None, "-8 loadedveh wrap"))
        bound_checks.append((LOADEDVEH_FOLDED_PCS, None, "folded loadedveh slot 0 literal"))
    if "cargrp" in tables and CARGRP_RELOC_MEMBERS != 23:
        bound_checks.append((CARGRP_BOUND_PCS, "ovl_init.cpp", "23 cargrp bound"))
        bound_checks.append((CARGRP_STRIDE_PCS, "ovl_init.cpp", "46 cargrp stride"))
        bound_checks.append((set(CARGRP_FOLDED_OFFSETS), None, "cargrp folded offset"))
        bound_checks.append((set(CARGRP_MUL_PCS), None, "cargrp mul46->shl7"))
        bound_checks.append((set(CARGRP_ABS_PCS), None, "cargrp folded absolute slot literal"))
        bound_checks.append((CARGRP_FLOAT_PCS, None, "cargrp 23.0f->63.0f"))
    if "carmods" in tables:
        bound_checks.append((set(CARMODS_WRITE_PCS), "ovl_fileload.cpp", "carmods LoadCarMods write"))
        bound_checks.append((set(CARMODS_READ_PCS), None, "carmods script / 4F27D0 read"))
        bound_checks.append((set(CARMODS_BOUND_PCS), None, "18 carmods slot bound"))
    id_extra = 0
    try:
        with open(os.path.join(root, STAMP), encoding="utf-8") as fh:
            stamp_data = json.load(fh)
            id_extra = sum(int(stamp_data.get(k, 0)) for k in ("id_extra", "txd_extra", "col_extra", "ipl_extra"))
            if col_extra == 0:
                col_extra = int(stamp_data.get("col_extra", 0))
            if txd_extra == 0:
                txd_extra = int(stamp_data.get("txd_extra", 0))
    except (OSError, ValueError):
        pass
    if id_extra > 0 or txd_extra > 0 or col_extra > 0:
        bound_checks.append((set(STREAMSAVE_PCS), "ovl_mc.cpp", "memory-card STREAMING block 0x4E26 (LOADFLIP2)"))
    if txd_extra > 0:
        bound_checks.append((TXD_BOUND_PCS, "ovl_fileload.cpp", "3610 txd bound"))
    if col_extra > 0:
        bound_checks.append((COL_BOUND_PCS, None, "255 col bound"))
        bound_checks.append((COL_SLOT_STORE_PCS | COL_SLOT_LOAD_PCS | COL_SLOT_MASK_PCS, "ovl_fileload.cpp", "CColModel+0x28 col slot"))
    left = []
    for path in files(root):
        lines, sites = scan(path, lo, hi) if ram_tables else (open(path, errors="replace").read().split("\n"), [])
        for i, mn, ops, imm, e in sites:
            if table_of(e, ram_tables) is None:
                continue
            j = i + 1
            while j < len(lines) and not lines[j].lstrip().startswith("// 0x") and not lines[j].startswith("// Function"):
                j += 1
            if MARK not in "\n".join(lines[i + 1:j]):
                left.append((path, i + 1, mn, ops, hex(e)))
        bn = os.path.basename(path)
        for pcs, allowed_ovl, label in bound_checks:
            if bn.startswith("ovl_") and bn != allowed_ovl:
                continue
            for i, line in enumerate(lines):
                m = INS.search(line)
                if m and int(m.group(1), 16) in pcs:
                    j = i + 1
                    while j < len(lines) and not lines[j].lstrip().startswith("// 0x") and not lines[j].startswith("// Function"):
                        j += 1
                    if MARK not in "\n".join(lines[i + 1:j]):
                        left.append((path, i + 1, m.group(2), m.group(3).strip(), label))
    return left


# S-layout id-space constants (docs: internal WIDE_IDS_DESIGN.md addendum): models become [0, 15080 + W), every stream kind base moves up by W.
SHIFT_BASES = {0x3AE8, 0x4902, 0x4A01, 0x4B01, 0x4B41, 0x4BF5, 0x4DD0, 0x4DD3}
SHIFT_NEAR = {b + d for b in SHIFT_BASES for d in (-1, 1)}  # x +- 1 (range ends / last ids)
SHIFT_EXACT = {0x4E1E, 0x4E22, 0x4E23, 0x4E24, 0x4E25, 0x4E26}  # CStreamingInfo loop bounds (20006, unrolled 19998) & sentinel node ids (20002..20005)
SHIFT_FORMS = ("slti", "sltiu", "addiu", "daddiu")
# 12 * kind base + field: the byte offset of a kind's first CStreamingInfo (or one of its fields), split as `lui hi` + displacement
OFF12 = {12 * b + f: b for b in SHIFT_BASES for f in (0, 2, 4, 6, 7, 8)}
MEMOPS = {"lb", "lbu", "lh", "lhu", "lw", "lwu", "ld", "sb", "sh", "sw", "sd"}


def shift_sites(path):
    """(line index, mnemonic, ops, imm, kind) of every id-space constant: kind 'id' (+W) or 'x4' (the model table's byte size 0xEBA0: +4W)."""
    with open(path, errors="replace") as fh:
        lines = fh.read().split("\n")
    out = []
    luis = set()  # every `lui` value of the function (flow-insensitive): `lui hi` + displacement = a streaming-info offset
    lui = {}  # registers holding a `lui` value: `lui` + `addiu` builds an ADDRESS (0x66xxxx - 0x4A00), never an id
    for i, line in enumerate(lines):
        if line.startswith("// Function:") or line.startswith("PS2_GUEST_CC void"):
            lui = {}
            luis = set()
            continue
        m = INS.search(line)
        if not m:
            continue
        ops = m.group(3).replace("(Delay Slot)", "").strip()
        p = [x.strip() for x in ops.split(",")]
        if m.group(2) == "lui":
            lui[p[0]] = True
            hv = parse_imm(p[1].split()[0]) if len(p) > 1 else None
            if hv is not None:
                luis.add(hv)
            continue
        if m.group(2) in MEMOPS or m.group(2) in ("addiu", "daddiu"):
            mm = MEM.match(p[-1]) if p else None
            d = parse_imm(mm.group(1)) if mm else (parse_imm(p[2]) if m.group(2) in ("addiu", "daddiu") and len(p) == 3 else None)
            if d is not None:
                base = next((OFF12[(h << 16) + d] for h in luis if 0 < h < 16 and (h << 16) + d in OFF12), None)
                if base is not None:
                    out.append((i, m.group(2), ops, d, ("x12", base)))
                    continue
        if m.group(2) in MEMOPS and p:
            mm = MEM.match(p[-1])
            if mm and mm.group(2) not in lui and mm.group(2) != "$gp":
                d = parse_imm(mm.group(1))
                if d is not None and d < 0 and abs(d) in SHIFT_BASES:
                    out.append((i, m.group(2), ops, d, "id"))
                    continue
        if m.group(2) not in STORES and m.group(2) not in NODEST and m.group(2) not in CALLS and p and p[0].startswith("$"):
            was = lui.pop(p[0], None)
            if m.group(2) in SHIFT_FORMS and len(p) == 3 and p[1] == p[0] and was:
                continue  # lui rX ; addiu rX, rX, imm
        if m.group(2) not in SHIFT_FORMS:
            continue
        if len(p) != 3 or int(m.group(1), 16) in SHIFT_EXCLUDE_PCS:
            continue
        if p[1] in lui or p[1] == "$gp":
            continue
        imm = parse_imm(p[2])
        if imm is None:
            continue
        a = abs(imm)
        if a in SHIFT_BASES or a in SHIFT_NEAR or a in SHIFT_EXACT:
            out.append((i, m.group(2), ops, imm, "id"))
        elif a == 15080 * 4 and m.group(2) in ("addiu", "daddiu"):
            out.append((i, m.group(2), ops, imm, "x4"))
    return lines, out


def apply_shift(root, shifts):
    if isinstance(shifts, int):
        shifts = (shifts, 0, 0, 0)
    patched = 0
    problems = []
    for path in files(root):
        lines, sites = shift_sites(path)
        todo = []
        for i, mn, ops, imm, kind in sites:
            j = i + 1
            while j < len(lines) and not lines[j].lstrip().startswith("// 0x") and not lines[j].startswith("// Function"):
                j += 1
            blk = "\n".join(lines[i + 1:j])
            if MARK_SHIFT in blk:
                continue
            if isinstance(kind, tuple) and kind[0] == "x12":
                d = delta_for_id(kind[1], shifts)
                lit = str(literal_of(imm))
                new = str(literal_of(imm + 12 * d))
            else:
                d = delta_for_id(abs(imm), shifts) if kind == "id" else shifts[0]
                a = abs(imm) + (d if kind == "id" else 4 * d)
                lit = str(literal_of(imm))
                new = str(literal_of(a if imm >= 0 else -a))
            pat = re.compile(r"(?<![0-9A-Za-z_])" + lit + r"(?![0-9A-Za-z_])")
            if len(pat.findall(blk)) != 1:
                problems.append((path, i + 1, mn, ops, "literal %s not found once" % lit))
                continue
            todo.append((i, j, pat, new))
        for i, j, pat, new in todo:
            for k in range(i + 1, j):
                if pat.search(lines[k]):
                    lines[k] = pat.sub(lambda _m, n=new: n + MARK_SHIFT, lines[k], count=1)
                    break
            patched += 1
        if todo:
            with open(path, "w") as fh:
                fh.write("\n".join(lines))
    return patched, problems


def chosen_tables():
    """--tables ptrs,stream (default: ptrs) -> {name: new base}; --base-NAME 0x... overrides a table's address."""
    names = ["ptrs"]
    if "--tables" in sys.argv:
        names = sys.argv[sys.argv.index("--tables") + 1].split(",")
    out = {}
    for n in names:
        if n not in TABLES and n not in SPECIAL_TABLES:
            raise SystemExit("unknown table " + n)
        out[n] = TABLES[n][2] if n in TABLES else SPECIAL_TABLES[n][1]
        if "--base-" + n in sys.argv:
            out[n] = int(sys.argv[sys.argv.index("--base-" + n) + 1], 0)
        if out[n] % 16 or out[n] < 0x1000000:
            raise SystemExit("bad base for " + n)
    return out


def _apply_cargrp_abs(root, base, stride):
    """Rewrite the folded absolute literal base + grp * 46 + 2 * slot (already shifted to the new base) to base + grp * stride + 2 * slot."""
    patched = 0
    problems = []
    for path in files(root):
        if os.path.basename(path).startswith("ovl_"):
            continue
        with open(path, errors="replace") as fh:
            lines = fh.read().split("\n")
        dirty = False
        for i, line in enumerate(lines):
            m = INS.search(line)
            if not m or int(m.group(1), 16) not in CARGRP_ABS_PCS:
                continue
            grp, slot = CARGRP_ABS_PCS[int(m.group(1), 16)]
            old, new = base + grp * 46 + 2 * slot, base + grp * stride + 2 * slot
            j = i + 1
            while j < len(lines) and not lines[j].lstrip().startswith("// 0x") and not lines[j].startswith("// Function"):
                j += 1
            pat = re.compile(r"(?<![0-9A-Za-z_])0x%Xu(?![0-9A-Za-z_])" % old, re.I)
            done = re.compile(r"(?<![0-9A-Za-z_])0x%Xu(?![0-9A-Za-z_])" % new, re.I)
            hit = [k for k in range(i + 1, j) if pat.search(lines[k])]
            if not hit and any(done.search(lines[k]) for k in range(i + 1, j)):
                continue  # already patched (idempotent)
            if len(hit) != 1:
                problems.append((path, i + 1, m.group(2), m.group(3).strip(), "cargrp abs literal 0x%X not found once" % old))
                continue
            lines[hit[0]] = pat.sub("0x%Xu" % new, lines[hit[0]], count=1)
            if MARK not in lines[hit[0]]:
                lines[hit[0]] += MARK
            patched += 1
            dirty = True
        if dirty:
            with open(path, "w") as fh:
                fh.write("\n".join(lines))
    return patched, problems


def _apply_cargrp_wide(root, members, base):
    """Widen CPopulation::m_CarGroups per-group stride from 23 (46 B) to `members` (64 -> 128 B, cap 63)."""
    assert members == 64, "CARGRP_MUL_PCS assumes power-of-2 64 members (128 B stride)"
    stride = members * 2
    max_members = 63
    bn, bp = _apply_bound_pcs(root, CARGRP_BOUND_PCS, 23, "0x17", max_members, "ovl_init.cpp", "cargrp-bound", allowed_mnemonics=("slti",))
    sn, sp = _apply_bound_pcs(root, CARGRP_STRIDE_PCS, 46, "0x2E", stride, "ovl_init.cpp", "cargrp-stride", allowed_mnemonics=("addiu",))
    fln, flp = _apply_bound_pcs(root, CARGRP_FLOAT_PCS, 16824, "0x41B8", 17020, None, "cargrp-float", allowed_mnemonics=("lui",))
    problems = list(bp) + list(sp) + list(flp)
    fn_cnt = 0
    mn_cnt = 0
    for path in files(root):
        if os.path.basename(path).startswith("ovl_"):
            continue
        with open(path, errors="replace") as fh:
            lines = fh.read().split("\n")
        dirty = False
        for i, line in enumerate(lines):
            m = INS.search(line)
            if not m:
                continue
            pc = int(m.group(1), 16)
            if pc not in CARGRP_FOLDED_OFFSETS and pc not in CARGRP_MUL_PCS:
                continue
            j = i + 1
            while j < len(lines) and not lines[j].lstrip().startswith("// 0x") and not lines[j].startswith("// Function"):
                j += 1
            if MARK in "\n".join(lines[i + 1:j]):
                continue
            if pc in CARGRP_FOLDED_OFFSETS:
                old_off, grp = CARGRP_FOLDED_OFFSETS[pc]
                new_off = grp * stride
                pat = re.compile(r"(,\s*)" + str(old_off) + r"(\))")
                hit = [k for k in range(i + 1, j) if pat.search(lines[k])]
                if len(hit) != 1:
                    problems.append((path, i + 1, m.group(2), m.group(3).strip(), "cargrp folded offset %d not found once" % old_off))
                    continue
                lines[hit[0]] = pat.sub(r"\g<1>" + str(new_off) + r"\2" + MARK, lines[hit[0]], count=1)
                fn_cnt += 1
                dirty = True
            else:
                repl = CARGRP_MUL_PCS[pc]
                hit = [k for k in range(i + 1, j) if "SET_GPR_" in lines[k]]
                if len(hit) != 1:
                    problems.append((path, i + 1, m.group(2), m.group(3).strip(), "cargrp mul line not found once"))
                    continue
                indent = lines[hit[0]][:len(lines[hit[0]]) - len(lines[hit[0]].lstrip())]
                lines[hit[0]] = indent + repl + MARK
                mn_cnt += 1
                dirty = True
        if dirty:
            with open(path, "w") as fh:
                fh.write("\n".join(lines))
    an, ap = _apply_cargrp_abs(root, base, stride)
    return bn, sn, fn_cnt + an, mn_cnt, problems + list(ap)


def _replace_pc_lines(path, lines, pcs_map, line_ok, why, ops_ok=None):
    """Replace, for each instruction whose PC is in `pcs_map`, the one C++ line of its block that `line_ok` accepts with
    pcs_map[pc] + MARK (indent kept; blocks already marked are skipped). Returns (patched, problems); edits `lines`."""
    patched = 0
    problems = []
    for i, line in enumerate(lines):
        m = INS.search(line)
        if not m or int(m.group(1), 16) not in pcs_map:
            continue
        pc = int(m.group(1), 16)
        j = i + 1
        while j < len(lines) and not lines[j].lstrip().startswith("// 0x") and not lines[j].startswith("// Function"):
            j += 1
        if MARK in "\n".join(lines[i + 1:j]):
            continue
        hit = [k for k in range(i + 1, j) if line_ok(lines[k])]
        if len(hit) != 1 or (ops_ok and not ops_ok(pc, m.group(3))):
            problems.append((path, i + 1, m.group(2), m.group(3).strip(), why))
            continue
        indent = lines[hit[0]][:len(lines[hit[0]]) - len(lines[hit[0]].lstrip())]
        lines[hit[0]] = indent + pcs_map[pc] + MARK
        patched += 1
    return patched, problems


def _apply_carmods_wide(root):
    """Route CVehicleModelInfo::m_anUpgrades (+0x86) writes in LoadCarMods and script reads through saCarmods{Write,Read}Upgrade."""
    patched = 0
    problems = []
    for path in files(root):
        bn = os.path.basename(path)
        pcs_map = CARMODS_WRITE_PCS if bn == "ovl_fileload.cpp" else (CARMODS_READ_PCS if not bn.startswith("ovl_") else {})
        if not pcs_map:
            continue
        with open(path, errors="replace") as fh:
            lines = fh.read().split("\n")
        n, pr = _replace_pc_lines(path, lines, pcs_map, lambda ln: "WRITE16(" in ln or "READ16(" in ln,
                                  "carmods access line not found once")
        patched += n
        problems += pr
        if n:
            with open(path, "w") as fh:
                fh.write("\n".join(lines))
    return patched, problems


def _apply_folded_pcs(root, pcs, old_addr, new_addr):
    """Patch the folded absolute literal `0x<old_addr>u` of the memory instructions at exact `pcs` to `new_addr`."""
    pat = re.compile(r"(?<![0-9A-Za-z_])0x%Xu(?![0-9A-Za-z_])" % old_addr, re.I)
    patched = 0
    problems = []
    for path in files(root):
        if os.path.basename(path).startswith("ovl_"):
            continue
        with open(path, errors="replace") as fh:
            lines = fh.read().split("\n")
        dirty = False
        for i, line in enumerate(lines):
            m = INS.search(line)
            if not m or int(m.group(1), 16) not in pcs:
                continue
            j = i + 1
            while j < len(lines) and not lines[j].lstrip().startswith("// 0x") and not lines[j].startswith("// Function"):
                j += 1
            if MARK in "\n".join(lines[i + 1:j]):
                continue
            hit = [k for k in range(i + 1, j) if pat.search(lines[k])]
            if len(hit) != 1:
                problems.append((path, i + 1, m.group(2), m.group(3).strip(), "folded literal 0x%X not found once" % old_addr))
                continue
            lines[hit[0]] = pat.sub("0x%Xu%s" % (new_addr, MARK), lines[hit[0]], count=1)
            patched += 1
            dirty = True
        if dirty:
            with open(path, "w") as fh:
                fh.write("\n".join(lines))
    return patched, problems


def _apply_streamsave(root):
    """LOADFLIP2: route the ovl_mc STREAMING save / load loops (STREAMSAVE_PCS) through src/game/sa_savecompat.cpp."""
    patched = 0
    problems = []
    for path in files(root):
        if os.path.basename(path) != "ovl_mc.cpp":
            continue
        with open(path, errors="replace") as fh:
            lines = fh.read().split("\n")
        n, pr = _replace_pc_lines(path, lines, STREAMSAVE_PCS, lambda ln: "SET_GPR_" in ln, "streaming save loop line not found once",
                                  lambda pc, ops: ("0x4E26" if pc in SHIFT_EXCLUDE_PCS else "0xC") in ops)
        patched += n
        problems += pr
        if n and STREAMSAVE_DECL not in lines:
            ns = next((k for k, ln in enumerate(lines) if ln.startswith("namespace ")), None)
            if ns is None:
                problems.append((path, 1, "-", "-", "no namespace line for the streaming save declarations"))
            else:
                lines.insert(ns, STREAMSAVE_DECL)
        if n:
            with open(path, "w") as fh:
                fh.write("\n".join(lines))
    return patched, problems


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ("apply", "check", "sites", "stamp"):
        print(__doc__)
        return 2
    cmd, root = sys.argv[1], sys.argv[2]
    if cmd == "apply":
        bases = chosen_tables()
        w = int(sys.argv[sys.argv.index("--shift") + 1], 0) if "--shift" in sys.argv else 0
        w_txd = int(sys.argv[sys.argv.index("--shift-txd") + 1], 0) if "--shift-txd" in sys.argv else 0
        w_col = int(sys.argv[sys.argv.index("--shift-col") + 1], 0) if "--shift-col" in sys.argv else 0
        w_ipl = int(sys.argv[sys.argv.index("--shift-ipl") + 1], 0) if "--shift-ipl" in sys.argv else 0
        shifts = (w, w_txd, w_col, w_ipl)
        nf, ns, pr = apply(root, bases, stamp="--no-stamp" not in sys.argv, shift=w, shifts=shifts)
        if "cargen" in bases:
            cn, cp = _apply_bound_pcs(root, CARGEN_BOUND_PCS, 400, "0x190", CARGEN_RELOC_CAP, "ovl_mc.cpp", "cargen")
            print("[relocate] cargen bounds (400 -> %d): %d site(s)" % (CARGEN_RELOC_CAP, cn))
            pr = pr + cp
        if "img" in bases:
            in_, ip = _apply_bound_pcs(root, IMAGE_BOUND_PCS, 8, "0x8", IMAGE_RELOC_CAP, "ovl_fileload.cpp", "img")
            print("[relocate] img bounds (8 -> %d): %d site(s)" % (IMAGE_RELOC_CAP, in_))
            pr = pr + ip
        if "darkel" in bases:
            darkel_cap = 15080 + w
            dn, dp = _apply_bound_pcs(root, DARKEL_BOUND_PCS, 800, "0x320", darkel_cap, None, "darkel")
            print("[relocate] darkel bounds (800 -> %d): %d site(s)" % (darkel_cap, dn))
            pr = pr + dp
        if "invlist" in bases:
            ivn, ivp = _apply_bound_pcs(root, INVLIST_BOUND_PCS, 149, "0x95", INVLIST_RELOC_CAP, None, "invlist")
            print("[relocate] invlist bounds (149 -> %d): %d site(s)" % (INVLIST_RELOC_CAP, ivn))
            pr = pr + ivp
        if "scratchlod" in bases:
            sb = bases["scratchlod"]
            assert (sb & 0xFFFF) == 0 and (sb >> 16) == ((sb + SCRATCHLOD_RELOC_CAP * 8 - 1) >> 16), "scratchlod must fit in one 64 KB page"
            sln, slp = _apply_bound_pcs(root, SCRATCHLOD_LUI_PCS, 0x7000, "0x7000", sb >> 16, None, "scratchlod-lui", allowed_mnemonics=("lui",))
            sbn, sbp = _apply_bound_pcs(root, SCRATCHLOD_BASE_ORI_PCS, 0x18, "0x18", sb & 0xFFFF, None, "scratchlod-base", allowed_mnemonics=("ori",))
            sen, sep = _apply_bound_pcs(root, SCRATCHLOD_END_ORI_PCS, 0x2000, "0x2000", (sb & 0xFFFF) + SCRATCHLOD_RELOC_CAP * 8, None, "scratchlod-end", allowed_mnemonics=("ori",))
            print("[relocate] scratchlod (0x70000018..0x70002000 -> 0x%08X..0x%08X): %d/%d/%d site(s)" % (sb, sb + SCRATCHLOD_RELOC_CAP * 8, sln, sbn, sen))
            pr = pr + slp + sbp + sep
        if "loadedveh" in bases and LOADEDVEH_RELOC_CAP != 8:
            assert (LOADEDVEH_RELOC_CAP & (LOADEDVEH_RELOC_CAP - 1)) == 0, "LOADEDVEH_RELOC_CAP must be a power of 2 for 0x2CF070 andi mask"
            lvn, lvp = _apply_bound_pcs(root, LOADEDVEH_BOUND_PCS, 8, "0x8", LOADEDVEH_RELOC_CAP, None, "loadedveh", allowed_mnemonics=("slti", "addiu"))
            lmn, lmp = _apply_bound_pcs(root, LOADEDVEH_MASK_PCS, 7, "0x7", LOADEDVEH_RELOC_CAP - 1, None, "loadedveh-mask", allowed_mnemonics=("andi",))
            lwn, lwp = _apply_bound_pcs(root, LOADEDVEH_WRAP_PCS, 4294967288, "-0x8", (1 << 32) - LOADEDVEH_RELOC_CAP, None, "loadedveh-wrap", allowed_mnemonics=("addiu",))
            print("[relocate] loadedveh bounds (8 -> %d): %d/%d/%d site(s)" % (LOADEDVEH_RELOC_CAP, lvn, lmn, lwn))
            lfn, lfp = _apply_folded_pcs(root, LOADEDVEH_FOLDED_PCS, TABLES["loadedveh"][0], bases["loadedveh"])
            print("[relocate] loadedveh folded literals: %d site(s)" % lfn)
            pr = pr + lvp + lmp + lwp + lfp
        if "cargrp" in bases and CARGRP_RELOC_MEMBERS != 23:
            cbn, csn, cfn, cmn, cpr = _apply_cargrp_wide(root, CARGRP_RELOC_MEMBERS, bases["cargrp"])
            print("[relocate] cargrp wide (23 -> 63 members, stride 46 -> %d): %d/%d/%d/%d site(s)" % (CARGRP_RELOC_MEMBERS * 2, cbn, csn, cfn, cmn))
            pr = pr + cpr
        if "carmods" in bases:
            cmn, cmp_ = _apply_carmods_wide(root)
            cbn_, cbp_ = _apply_bound_pcs(root, CARMODS_BOUND_PCS, 18, "0x12", CARMODS_RELOC_SLOTS, None, "carmods")
            print("[relocate] carmods wide (host side table, 18 -> %d slots): %d access site(s), %d bound(s)" % (CARMODS_RELOC_SLOTS, cmn, cbn_))
            pr = pr + cmp_ + cbp_
        if w_txd > 0:
            txd_n, txd_p = _apply_bound_pcs(root, TXD_BOUND_PCS, 3610, "0xE1A", 3610 + w_txd, "ovl_fileload.cpp", "txd", allowed_mnemonics=("addiu", "slti"))
            print("[relocate] txd bounds (3610 -> %d): %d site(s)" % (3610 + w_txd, txd_n))
            pr = pr + txd_p
        if w_col > 0:
            col_n, col_p = _apply_bound_pcs(root, COL_BOUND_PCS, 255, "0xFF", 255 + w_col, None, "col", allowed_mnemonics=("addiu", "slti"))
            print("[relocate] col bounds (255 -> %d): %d site(s)" % (255 + w_col, col_n))
            pr = pr + col_p
            csm_n, csm_p = _apply_bound_pcs(root, COL_SLOT_MASK_PCS, 255, "0xFF", 65535, "ovl_fileload.cpp", "colslot-mask", allowed_mnemonics=("andi",))
            cs_n, cs_p = _apply_col_slot_pcs(root)
            print("[relocate] CColModel+0x28 -> +0x2A (uint16_t): %d site(s), colSlot 0xFF masks: %d site(s)" % (cs_n, csm_n))
            pr = pr + csm_p + cs_p
        if any(shifts):
            sn, sp = apply_shift(root, shifts)
            print("[relocate] id-space constants shifted by %s: %d site(s)" % (shifts, sn))
            pr = pr + sp
            ssn, ssp = _apply_streamsave(root)
            print("[relocate] memory-card STREAMING block kept at 0x4E26 PS2 entries (sa_savecompat.cpp): %d site(s)" % ssn)
            pr = pr + ssp
        print("[relocate] %d site(s) in %d file(s), tables %s" % (ns, nf, ", ".join("%s 0x%08X -> 0x%08X" % (t, TABLES[t][0] if t in TABLES else SPECIAL_TABLES[t][0], b) for t, b in bases.items())))
        for pth, ln, mn, ops, why in pr:
            print("[relocate] NOT handled %s:%d %s %s (%s)" % (os.path.basename(pth), ln, mn, ops, why))
        return 1 if pr else 0
    if cmd == "stamp":
        w = int(sys.argv[sys.argv.index("--shift") + 1], 0) if "--shift" in sys.argv else 0
        w_txd = int(sys.argv[sys.argv.index("--shift-txd") + 1], 0) if "--shift-txd" in sys.argv else 0
        w_col = int(sys.argv[sys.argv.index("--shift-col") + 1], 0) if "--shift-col" in sys.argv else 0
        w_ipl = int(sys.argv[sys.argv.index("--shift-ipl") + 1], 0) if "--shift-ipl" in sys.argv else 0
        write_stamp(root, chosen_tables(), shift=w, shifts=(w, w_txd, w_col, w_ipl))
        return 0
    if cmd == "check":
        w_txd = int(sys.argv[sys.argv.index("--shift-txd") + 1], 0) if "--shift-txd" in sys.argv else 0
        w_col = int(sys.argv[sys.argv.index("--shift-col") + 1], 0) if "--shift-col" in sys.argv else 0
        left = check(root, list(chosen_tables()), col_extra=w_col, txd_extra=w_txd)
        for pth, ln, mn, ops, e in left[:30]:
            print("[relocate] left: %s:%d %s %s -> %s" % (os.path.basename(pth), ln, mn, ops, e))
        print("[relocate] check: %d un-relocated site(s)" % len(left))
        return 1 if left else 0
    lo = int(sys.argv[3], 0) if len(sys.argv) > 3 else OLD_BASE
    hi = int(sys.argv[4], 0) if len(sys.argv) > 4 else OLD_END
    n = 0
    for path in files(root):
        lines, sites = scan(path, lo, hi)
        for i, mn, ops, imm, e in sites:
            n += 1
            print("%s:%d 0x%08X %s %s" % (os.path.basename(path), i + 1, e, mn, ops))
    print("%d site(s)" % n)
    return 0


if __name__ == "__main__":
    sys.exit(main())
