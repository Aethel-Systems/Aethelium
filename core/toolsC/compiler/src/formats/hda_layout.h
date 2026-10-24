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
 * HDA header layout -- single authority for `.hda` byte offsets.
 *
 * Unlike AETB (where owner ruling D-73 fixed the offsets to the C struct), the
 * HDA contract is the one the live C emitter `formats/hda/hda_gen.c` writes and
 * the one the host reads back:
 *
 *   - `hda_gen.c` (`hda_header_init` / `hda_generate_image`) is the only
 *     `--emit hda` producer.  It writes act/flow at 0x60 and mirror/state at
 *     0x70, because the design table for HDA really does start the zone table
 *     at 0x60 (HDA has no ConstantTruth slot; 0x80 is `bridge/id`).
 *   - `tests/e0_assert.py::hda_actflow()` reads act/flow at 0x60/0x68, and
 *     AethelOS `docs/MAINLINE.md` appendix C reads a built `.hda` the same way
 *     (`struct.unpack_from('<Q', d, 0x60)`), so 0x60 is externally confirmed.
 *
 * `core/toolsASM/src/core/binary_weaver.asm::_weave_hda_structure` (the
 * `.let -> .hda` path) must agree with this file; it used to spell these offsets
 * out as raw hexadecimal, which is how the two views could drift.  The assembly
 * side now includes the generated `aethel_layout.inc`, derived from here.
 *
 * ---------------------------------------------------------------------------
 * HDA header (256 bytes)
 * ---------------------------------------------------------------------------
 *   0x00  magic            u32        "HDA!" (0x21414448)
 *   0x04  version          u32
 *   0x08  flags            u32
 *   0x0C  machine_type     u32        0x3E = x86-64, 0xB7 = ARM64
 *   0x10  binding/id       AethelID   (32 bytes)
 *   0x30  contract/pt      u64        hardware contract protocol entry
 *   0x38  blueprint[4]     u64[4]     hardware logical fingerprint (0x38..0x57)
 *   0x58  sip/requirement  u32        minimum SIP protection level
 *   0x5C  mode/support     u8         bit0 sandbox, bit1 architect
 *   0x5D  reserved         u8[3]
 *   0x60  act/flow         u64[2]     [offset, size]
 *   0x70  mirror/state     u64[2]     [offset, size]
 *   0x80  bridge/id        AethelID   (32 bytes) required kernel bridge protocol
 *   0xA0  reserved         u8[92]     zero (v1 defines nothing here)
 *   0xFC  header/crc       u32        covers [0x00, 0xFC)
 *
 * `#define HDA_OFF_*` lines are harvested into `aethel_layout.inc` by
 * `tools/gen_layout_inc.py`; keep one per line.
 */

#ifndef AETHEL_HDA_LAYOUT_H
#define AETHEL_HDA_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

/* ==========================================================================
 * Header geometry
 * ========================================================================== */

#define HDA_HDR_SIZE             0x100u
#define HDA_CRC_COVERAGE         0xFCu

/* ==========================================================================
 * Frozen HDA header offsets
 * ========================================================================== */

#define HDA_OFF_MAGIC            0x00u
#define HDA_OFF_VERSION          0x04u
#define HDA_OFF_FLAGS            0x08u
#define HDA_OFF_MACHINE_TYPE     0x0Cu
#define HDA_OFF_BINDING_ID       0x10u
#define HDA_OFF_CONTRACT_PT      0x30u
#define HDA_OFF_BLUEPRINT        0x38u
#define HDA_OFF_DEVICE_TYPE      0x38u
#define HDA_OFF_HW_FINGERPRINT   0x40u
#define HDA_OFF_SIP_REQUIREMENT  0x58u
#define HDA_OFF_MODE_SUPPORT     0x5Cu
#define HDA_OFF_ACT_FLOW         0x60u
#define HDA_OFF_ACT_FLOW_SIZE    0x68u
#define HDA_OFF_MIRROR_STATE     0x70u
#define HDA_OFF_MIRROR_SIZE      0x78u
#define HDA_OFF_BRIDGE_ID        0x80u
#define HDA_OFF_RESERVED         0xA0u
#define HDA_OFF_CRC              0xFCu

/* D-79: the zero tail (PulseMemory / BSS) declaration -- the SAME pair and the
 * SAME offsets as `.aetb`/`.aeb` and `.aki` (aetb_layout.h / aki_layout.h):
 * `offset` == the artifact's file size (the bytes are NOT in the file), `size` ==
 * the bytes the loader must zero before entry.  `size == 0` means no zero tail. */
#define HDA_OFF_PULSE            0xF0u
#define HDA_OFF_PULSE_SIZE       0xF8u

/* machine_type values (same encoding the SRV header uses) */
#define HDA_MACHINE_TYPE_X86_64  0x3Eu
#define HDA_MACHINE_TYPE_ARM64   0xB7u

#endif /* AETHEL_HDA_LAYOUT_H */
