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
 * SRV header layout -- single authority for `.srv` byte offsets.
 *
 * The SRV contract is the one E-0.4 froze out of
 * `AethelOS/docs/design/AethelOS 二进制及目录结构.txt` part four and implemented
 * in `formats/srv/srv_gen.c` (`SRV_OFF_*` there are now the same numbers, and the
 * `.srv` assertions live in `tests/e0_assert.py::srv-header`):
 *
 *   0x00 magic "SRV!"        0x04 version       0x08 flags   0x0C machine_type
 *   0x10 sphere/id (AethelID, 32 B)
 *   0x30 srv/genesis (u64)   0x38 sip/policy (u64)
 *   0x40 act/flow     [offset, size]  u64[2]   (SRV_OFF_ACT_FLOW_OFF)
 *   0x50 mirror/state [offset, size]  u64[2]   (SRV_OFF_MIRROR_OFF)
 *   0x60 schema/nexus [offset, size]  u64[2]   (SRV_OFF_SCHEMA_OFF; SRV has
 *                                              no ConstantTruth slot)
 *   0x70 privilege/lvl (u32) 0x74 mode/behavior (u8)  (SRV_OFF_PRIVILEGE,
 *                                              SRV_OFF_MODE)
 *   0xFC header/crc (u32) over [0x00, 0xFC)
 *
 * `0x08`/`0x0C` carry no name in the `.txt` design; the product convention
 * already frozen for HDA (`flags = 0`, `machine_type = 0x3E` / `0xB7`) is used
 * rather than inventing a field.
 *
 * `core/toolsASM/src/core/binary_weaver.asm::_weave_srv_structure` (the
 * `.let -> .srv` path) must agree with this file; like the other weavers it used
 * to spell these offsets out as raw hexadecimal.
 *
 * `#define SRV_OFF_*` lines are harvested into `aethel_layout.inc` by
 * `tools/gen_layout_inc.py`; keep one per line.
 */

#ifndef AETHEL_SRV_LAYOUT_H
#define AETHEL_SRV_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

/* ==========================================================================
 * Header geometry
 * ========================================================================== */

#define SRV_HDR_SIZE             0x100u
#define SRV_CRC_COVERAGE         0xFCu

/* Magic and version.  NOTE: `core/toolsC/include/binary_format.h` carries a
 * second, WRONG spelling of this magic (`SRV_MAGIC 0x21525653`, which is
 * "SVR!"); `srv.h`, `format_common.h` and `srv_gen.c` all use 0x21565253
 * ("SRV!"), and `tests/e0_assert.py::srv-header` asserts the bytes `SRV!`.  The
 * assembly weaver used to write the wrong one. */
#define SRV_MAGIC                0x21565253u
#define SRV_VERSION              0x00000001u

/* ==========================================================================
 * Frozen SRV header offsets
 * ========================================================================== */

#define SRV_OFF_MAGIC            0x00u
#define SRV_OFF_VERSION          0x04u
#define SRV_OFF_FLAGS            0x08u
#define SRV_OFF_MACHINE_TYPE     0x0Cu
#define SRV_OFF_SPHERE_ID        0x10u
#define SRV_OFF_GENESIS          0x30u
#define SRV_OFF_SIP_POLICY       0x38u
#define SRV_OFF_ACT_FLOW_OFF     0x40u
#define SRV_OFF_ACT_FLOW_SIZE    0x48u
#define SRV_OFF_MIRROR_OFF       0x50u
#define SRV_OFF_MIRROR_SIZE      0x58u
#define SRV_OFF_SCHEMA_OFF       0x60u
#define SRV_OFF_SCHEMA_SIZE      0x68u
#define SRV_OFF_PRIVILEGE        0x70u
#define SRV_OFF_MODE             0x74u
#define SRV_OFF_CRC              0xFCu

/* D-79: the zero tail (PulseMemory / BSS) declaration -- the SAME pair and the
 * SAME offsets as `.aetb`/`.aeb`, `.aki` and `.hda`.  Declared here for the same
 * reason: a service unit with no-initialiser globals has a zero tail too, and a
 * loader must not have to guess its length. */
#define SRV_OFF_PULSE            0xF0u
#define SRV_OFF_PULSE_SIZE       0xF8u

/* machine_type contract values (same table AKI/HDA use) */
#define SRV_MACHINE_TYPE_X86_64  0x3Eu
#define SRV_MACHINE_TYPE_ARM64   0xB7u

#endif /* AETHEL_SRV_LAYOUT_H */
