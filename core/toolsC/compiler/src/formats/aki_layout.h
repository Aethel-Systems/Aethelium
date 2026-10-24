/*
 * Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * AKI header layout -- single authority for `.aki` byte offsets.
 *
 * The AKI contract is `AethelBinaryHeader` (`formats/common/format_common.h`) --
 * the shared 256-byte header whose three leading zones and CRC are locked to the
 * D-73 positions -- plus the AKI extension `AKI_SpecificHeader` (`aki.h`) in the
 * 0x70..0xAF span.  `formats/aki/aki_gen.c` populates the same positions through
 * `aki_header_set_sip_vector()` (`format_specific[0]`, i.e. 0x70) and
 * `aki_header_set_mode_affinity()` (`extended_metadata[0]`, i.e. 0x80).
 *
 * `core/toolsASM/src/core/binary_weaver.asm::_weave_aki_structure` is the code
 * that actually writes the header for `--emit aki` (`aki_gen.c` builds the
 * buffers and then calls `weave_aki_structure()`).  It used to write
 *     sip_vector   -> 0x38   (AethelBinaryHeader.reserved_1 -- wrong)
 *     nexus offset -> 0x70   (the AKI sip/vector slot -- wrong, and it clobbered
 *                             the very field 0x38 was trying to hold)
 *     mode         -> 0x78   (the AKI genesis/point extension slot -- wrong)
 *     header crc   -> 0xFC   (should be 0xD8)
 *     pulse memory -> 0xE0   (build/version + compiler/version -- wrong)
 * which is the same "wrote the layout the design document claimed" disease that
 * D-73 closed for AETB.  All of it is now expressed with the constants below.
 *
 * ---------------------------------------------------------------------------
 * AKI header (256 bytes)
 * ---------------------------------------------------------------------------
 *   0x00  magic             u32      "AKI!" (0x21494B41)
 *   0x04  version           u32
 *   0x08  flags             u32
 *   0x0C  total/size        u32      overlays reserved_0[4..8) of the shared view
 *   0x10  kernel/id         AethelID (32 bytes)
 *   0x30  genesis/pt        u64
 *   0x40  act/flow          u64[2]   [offset, size]
 *   0x50  mirror/state      u64[2]   [offset, size]
 *   0x60  constant/truth    u64[2]   [offset, size]
 *   0x70  sip/vector        u64      AKI extension
 *   0x78  genesis/pt/ext    u64      AKI extension (canonicalised form)
 *   0x80  mode/affinity     u8       AKI extension
 *   0x81  aethela/flags     u8       AKI extension
 *   0x90  nexus             u64      AKI extension: IdentityNexus blob offset
 *   0x98  reserved          u8[8]
 *   0xA0  vcore/scheduler   u64      AKI extension
 *   0xA8  aethela/engine    u64      AKI extension
 *   0xB0  reserved          u8[40]   zero
 *   0xD8  header/crc        u32      covers [0x00, 0xD8)
 *   0xDC  build/timestamp   u32
 *   0xE0  build/version     u32
 *   0xE4  compiler/version  u32
 *   0xE8  pulse/memory      u64      AKI extension: zero-tail SIZE (legacy alias)
 *   0xF0  pulse/memory      u64      [offset, size] pair, D-79 -- zero-tail start
 *   0xF8  pulse/memory+8    u32      zero-tail size (authoritative; 0xFC..0xFF reserved)
 *
 * D-79 (owner-approved): the zero tail (PulseMemory / BSS) is declared as the same
 * `[offset, size]` pair at **0xF0/0xF8** in every container, with the same meaning:
 * `offset` == the artifact's file size (the bytes are NOT in the file), `size` == the
 * number of bytes the loader must zero before entry.  `.aetb`/`.aeb` and `.hda`
 * declare the identical pair at the identical offsets (see `aetb_layout.h`).
 * The 0xE8 slot is kept as an equal alias for readers that already know it, and
 * 0xF0 == `total/size` (0x0C) by construction; a gate asserts both equalities.
 *
 * `#define AKI_OFF_*` lines are harvested into `aethel_layout.inc` by
 * `tools/gen_layout_inc.py`; keep one per line.
 */

#ifndef AETHEL_AKI_LAYOUT_H
#define AETHEL_AKI_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

#include "../../../include/binary_format.h"
#include "aki.h"

/* ==========================================================================
 * Header geometry
 * ========================================================================== */

#define AKI_HDR_SIZE             0x100u
#define AKI_CRC_COVERAGE         0xD8u

/* ==========================================================================
 * Frozen AKI header offsets
 * ========================================================================== */

#define AKI_OFF_MAGIC            0x00u
#define AKI_OFF_VERSION          0x04u
#define AKI_OFF_FLAGS            0x08u
#define AKI_OFF_TOTAL_SIZE       0x0Cu
#define AKI_OFF_KERNEL_ID        0x10u
#define AKI_OFF_GENESIS          0x30u
#define AKI_OFF_ACT_FLOW         0x40u
#define AKI_OFF_ACT_FLOW_SIZE    0x48u
#define AKI_OFF_MIRROR_STATE     0x50u
#define AKI_OFF_MIRROR_SIZE      0x58u
#define AKI_OFF_CONSTANT_TRUTH   0x60u
#define AKI_OFF_CONSTANT_SIZE    0x68u
#define AKI_OFF_SIP_VECTOR       0x70u
#define AKI_OFF_GENESIS_EXT      0x78u
#define AKI_OFF_MODE_AFFINITY    0x80u
#define AKI_OFF_AETHELA_FLAGS    0x81u
#define AKI_OFF_NEXUS            0x90u
#define AKI_OFF_VCORE_SCHEDULER  0xA0u
#define AKI_OFF_AETHELA_ENGINE   0xA8u
#define AKI_OFF_CRC              0xD8u
/* 0xE8: zero-tail size (legacy alias, boot-verified layout -- kept). */
#define AKI_OFF_PULSE_MEMORY     0xE8u
/* D-79: the authoritative [offset, size] pair -- same offsets/meaning as `.aetb`/`.hda`. */
#define AKI_OFF_PULSE            0xF0u
#define AKI_OFF_PULSE_SIZE       0xF8u

/* ==========================================================================
 * The AKI extension lives in the 0x70..0xAF span of the shared header.
 * ========================================================================== */

#define AKI_EXT_BASE             AKI_OFF_SIP_VECTOR

_Static_assert(offsetof(AethelBinaryHeader, format_specific) == AKI_EXT_BASE,
               "the AKI extension must start where format_specific starts (0x70)");
_Static_assert(offsetof(AethelBinaryHeader, extended_metadata) == 0x80u,
               "the AKI extension continues where extended_metadata starts (0x80)");
_Static_assert(offsetof(AethelBinaryHeader, header_crc) == AKI_OFF_CRC,
               "AKI header/crc must be the shared 0xD8 (D-73)");
_Static_assert(offsetof(AethelBinaryHeader, constant_truth_offset) == AKI_OFF_CONSTANT_TRUTH,
               "AKI constant/truth must be the shared 0x60 (D-73)");
_Static_assert(offsetof(AethelBinaryHeader, act_flow_offset) == AKI_OFF_ACT_FLOW,
               "AKI act/flow must be the shared 0x40 (D-73)");
_Static_assert(offsetof(AethelBinaryHeader, mirror_state_offset) == AKI_OFF_MIRROR_STATE,
               "AKI mirror/state must be the shared 0x50 (D-73)");

/* The extension struct must place its members exactly where the constants say. */
_Static_assert(AKI_EXT_BASE + offsetof(AKI_SpecificHeader, sip_vector) == AKI_OFF_SIP_VECTOR,
               "AKI_SpecificHeader.sip_vector must be at 0x70");
_Static_assert(AKI_EXT_BASE + offsetof(AKI_SpecificHeader, genesis_point) == AKI_OFF_GENESIS_EXT,
               "AKI_SpecificHeader.genesis_point must be at 0x78");
_Static_assert(AKI_EXT_BASE + offsetof(AKI_SpecificHeader, mode_affinity) == AKI_OFF_MODE_AFFINITY,
               "AKI_SpecificHeader.mode_affinity must be at 0x80");
_Static_assert(AKI_EXT_BASE + offsetof(AKI_SpecificHeader, aethela_flags) == AKI_OFF_AETHELA_FLAGS,
               "AKI_SpecificHeader.aethela_flags must be at 0x81");
_Static_assert(AKI_EXT_BASE + offsetof(AKI_SpecificHeader, nexus_offset) == AKI_OFF_NEXUS,
               "AKI_SpecificHeader.nexus_offset must be at 0x90");
_Static_assert(AKI_EXT_BASE + offsetof(AKI_SpecificHeader, vcore_scheduler_offset) == AKI_OFF_VCORE_SCHEDULER,
               "AKI_SpecificHeader.vcore_scheduler_offset must be at 0xA0");
_Static_assert(AKI_EXT_BASE + offsetof(AKI_SpecificHeader, aethela_engine_entry) == AKI_OFF_AETHELA_ENGINE,
               "AKI_SpecificHeader.aethela_engine_entry must be at 0xA8");

#endif /* AETHEL_AKI_LAYOUT_H */
