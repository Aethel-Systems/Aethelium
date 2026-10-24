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
 * AETB header layout -- THE single authority for `.aetb` / `.aeb` byte offsets.
 *
 * Owner ruling **D-73** (AethelOS `docs/MAINLINE.md`, closes `R-1`): the AETB
 * header offsets follow the **implementation**, not part five of
 * `AethelOS/docs/design/AethelOS 二进制及目录结构.txt`.  That file is a `.txt`
 * (the weakest instrument, "规则 0") and its AETB table -- `reloc@0x60 /
 * import@0x70 / iya@0x80 / mode@0xA0 / crc@0xFC` -- is **void**.  Every one of
 * those five positions is wrong; they are the positions the *old* assembly
 * weaver used to write, which is exactly how the drift survived unnoticed.
 *
 * Why "implementation wins": the only AETB producer and the only AETB consumers
 * that actually run are C code compiled against `aetb_header_t`
 * (`core/toolsC/include/binary_format.h`).  A `struct` is executable truth; a
 * `.txt` table is a claim.  When they disagree the claim is what is stale.
 *
 * ---------------------------------------------------------------------------
 * Frozen table (offsets from the first byte of the 256-byte header)
 * ---------------------------------------------------------------------------
 *   0x00  magic              u32        "AETB" (0x42544541 host-read)
 *   0x04  version            u32
 *   0x08  app_type           u32
 *   0x0C  flags              u32
 *   0x10  logic/id           AethelID      (32 bytes)
 *   0x30  genesis/pt         u64        entry offset, relative to ActFlow
 *   0x38  sip/context        u64
 *   0x40  act/flow           u64[2]     [offset, size]
 *   0x50  mirror/state       u64[2]     [offset, size]
 *   0x60  constant/truth     u64[2]     [offset, size]   <- AETB_OFF_CONSTANT_TRUTH
 *   0x70  reloc/nexus        u64[2]     [offset, size]   <- AETB_OFF_RELOC
 *   0x80  import/nexus       u64[2]     [offset, size]   <- AETB_OFF_IMPORT
 *   0x90  iya/link/id        AethelID      (32 bytes)     <- AETB_OFF_IYA
 *   0xB0  symtab             u64[2]     [offset, size]   <- AETB_OFF_SYMTAB
 *   0xC0  strtab             u64[2]     [offset, size]   <- AETB_OFF_STRTAB
 *   0xD0  mode/restriction   u8 + 7 reserved              <- AETB_OFF_MODE
 *   0xD8  header/crc         u32        covers [0x00,0xD8) <- AETB_OFF_CRC
 *   0xDC  total/crc          u32
 *   0xE0  build/timestamp    u64
 *   0xE8  build/version      u32
 *   0xEC  compiler/version   u32
 *   0xF0  pulse/memory       u64 offset + u32 size      <- AETB_OFF_PULSE (D-79)
 *   0xFC  reserved           u8[4]      (`.hda`/`.srv` put their CRC here)
 *
 * `pulse/memory`（**D-79，所有者批准**）：零尾段（PulseMemory / BSS）的**声明**。
 * `offset` 恰等于产物的文件长度——这段字节**不在文件里**，装载器必须在进入入口前
 * 零写 `[offset, offset+size)`；`size == 0` 表示没有零尾。`.aki` 与 `.hda` 用的是
 * **同一对字段、同一偏移、同一语义**（唯一来源 `CodeGenerator::pulse_memory_size`），
 * 所以装载器只有一条读取规则，不必按格式各写一套。
 * 这 16 字节在 D-73 的冻结表里原文是 `reserved u8[16]`：**八个冻结偏移一个字节都没动**。
 *
 * The eight arrows are the D-73 list, and they are the *only* AETB offsets that
 * may ever be duplicated by hand anywhere.  `tests/check_aetb_layout.py` turns
 * this table into four independent machine checks (struct `offsetof`,
 * artifact tiling, `.aeb == .aetb`, real consumer round-trip) and
 * `tools/gen_layout_inc.py` derives the assembly-layer view from it, so the
 * C side and the assembly side cannot drift apart.
 *
 * Naming contract: any line of the form
 *     #define AETB_OFF_<NAME>   0x<HEX>u
 * in this file is harvested by `tools/gen_layout_inc.py` into
 * `core/toolsASM/include/aethel_layout.inc`.  Keep one per line.
 */

#ifndef AETHEL_AETB_LAYOUT_H
#define AETHEL_AETB_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

#include "../../../include/binary_format.h"

/* ==========================================================================
 * Header geometry
 * ========================================================================== */

#define AETB_HDR_SIZE            0x100u

/* ==========================================================================
 * The eight frozen offsets (owner ruling D-73 -- do not edit without the owner)
 * ========================================================================== */

#define AETB_OFF_CONSTANT_TRUTH  0x60u
#define AETB_OFF_RELOC           0x70u
#define AETB_OFF_IMPORT          0x80u
#define AETB_OFF_IYA             0x90u
#define AETB_OFF_SYMTAB          0xB0u
#define AETB_OFF_STRTAB          0xC0u
#define AETB_OFF_MODE            0xD0u
#define AETB_OFF_CRC             0xD8u

/* CRC32 over an AETB header covers every byte before the CRC field itself. */
#define AETB_CRC_COVERAGE        AETB_OFF_CRC

/* ==========================================================================
 * The remaining header offsets, for documentation and for the assembly layer.
 * These are frozen by the same ruling (they are part of the same 256 bytes) but
 * they are not the eight the owner listed; they are here so that no emitter --
 * C or assembly -- ever writes a bare hexadecimal offset again.
 * ========================================================================== */

#define AETB_OFF_MAGIC           0x00u
#define AETB_OFF_VERSION         0x04u
#define AETB_OFF_APP_TYPE        0x08u
#define AETB_OFF_FLAGS           0x0Cu
#define AETB_OFF_LOGIC_ID        0x10u
#define AETB_OFF_GENESIS         0x30u
#define AETB_OFF_SIP_CONTEXT     0x38u
#define AETB_OFF_ACT_FLOW        0x40u
#define AETB_OFF_ACT_FLOW_SIZE   0x48u
#define AETB_OFF_MIRROR_STATE    0x50u
#define AETB_OFF_MIRROR_SIZE     0x58u
#define AETB_OFF_CONSTANT_SIZE   0x68u
#define AETB_OFF_RELOC_SIZE      0x78u
#define AETB_OFF_IMPORT_SIZE     0x88u
#define AETB_OFF_SYMTAB_SIZE     0xB8u
#define AETB_OFF_STRTAB_SIZE     0xC8u
#define AETB_OFF_TOTAL_CRC       0xDCu
#define AETB_OFF_BUILD_TIMESTAMP 0xE0u
#define AETB_OFF_BUILD_VERSION   0xE8u
#define AETB_OFF_COMPILER_VERSION 0xECu
/* D-79: the zero tail (PulseMemory / BSS) declaration.  Same pair, same offsets
 * and same meaning in `.aetb`/`.aeb`, `.aki` and `.hda`. */
#define AETB_OFF_PULSE           0xF0u
#define AETB_OFF_PULSE_SIZE      0xF8u

/* CR-2: the alignment of the artifact's FILE LENGTH, i.e. of the zero tail's
 * base (`pulse/memory` above is written as exactly the file length).
 *
 * WHY a page and not 8: the loader maps the zero tail **page by page**
 * (`ModuleLoader.ae::ml/vitalize`), and D-78 freezes "the character ring sits at
 * +0x800 inside its ring page".  The compiler only ever promised 8-byte alignment
 * of the offsets *inside* the region, so a region base of 0x1ABA -- Keybd.hda's
 * length before this ruling -- skewed every zero-tail global by `base % 0x1000`
 * and made the ring the kernel maps differ from the ring the artifact declares.
 * Nothing on either side reported it; the keyboard simply never armed.
 *
 * The generic name (AETB_) is deliberate: the pulse pair itself is ONE pair shared
 * by `.aetb`/`.aeb`, `.aki`, `.hda` and `.srv` (see the D-79 note above), and this
 * constant is harvested into `core/toolsASM/include/aethel_layout.inc` so the
 * assembly weaver cannot spell a different number. */
#define AETB_PULSE_ALIGN         0x1000u

/* Element sizes inside the AETB tables.  `symtab` entries are `AETBSymbol`
 * (32 bytes, packed) and `reloc` entries are `AETBRelocation` (16 bytes,
 * packed); see `core/toolsC/aetb/src/aetb_gen.h`.  They are repeated here so a
 * consumer can walk the tables without dragging in the generator header. */
#define AETB_SYMBOL_ENTRY_SIZE   0x20u
#define AETB_RELOC_ENTRY_SIZE    0x10u

/* ==========================================================================
 * Compile-time proof that the offsets above are the offsets of the struct the
 * emitter actually serialises.  Move any of these eight fields by one byte and
 * the build stops instead of the artifact quietly lying.
 * ========================================================================== */

_Static_assert(sizeof(aetb_header_t) == AETB_HDR_SIZE,
               "AETB header must be exactly 256 bytes");
_Static_assert(sizeof(AethelID) == 32,
               "AethelID must be exactly 32 bytes (it sizes iya/link/id)");

_Static_assert(offsetof(aetb_header_t, constant_truth_offset) == AETB_OFF_CONSTANT_TRUTH,
               "D-73: constant/truth is frozen at 0x60");
_Static_assert(offsetof(aetb_header_t, reloc_nexus_offset) == AETB_OFF_RELOC,
               "D-73: reloc/nexus is frozen at 0x70");
_Static_assert(offsetof(aetb_header_t, import_nexus_offset) == AETB_OFF_IMPORT,
               "D-73: import/nexus is frozen at 0x80");
_Static_assert(offsetof(aetb_header_t, iya_link_id) == AETB_OFF_IYA,
               "D-73: iya/link/id is frozen at 0x90");
_Static_assert(offsetof(aetb_header_t, symtab_offset) == AETB_OFF_SYMTAB,
               "D-73: symtab is frozen at 0xB0");
_Static_assert(offsetof(aetb_header_t, strtab_offset) == AETB_OFF_STRTAB,
               "D-73: strtab is frozen at 0xC0");
_Static_assert(offsetof(aetb_header_t, mode_restriction) == AETB_OFF_MODE,
               "D-73: mode/restriction is frozen at 0xD0");
_Static_assert(offsetof(aetb_header_t, header_crc) == AETB_OFF_CRC,
               "D-73: header/crc is frozen at 0xD8");

/* The remaining named fields, so the whole 256 bytes is anchored. */
_Static_assert(offsetof(aetb_header_t, magic) == AETB_OFF_MAGIC, "magic at 0x00");
_Static_assert(offsetof(aetb_header_t, version) == AETB_OFF_VERSION, "version at 0x04");
_Static_assert(offsetof(aetb_header_t, app_type) == AETB_OFF_APP_TYPE, "app/type at 0x08");
_Static_assert(offsetof(aetb_header_t, flags) == AETB_OFF_FLAGS, "flags at 0x0C");
_Static_assert(offsetof(aetb_header_t, logic_id) == AETB_OFF_LOGIC_ID, "logic/id at 0x10");
_Static_assert(offsetof(aetb_header_t, genesis_pt) == AETB_OFF_GENESIS, "genesis/pt at 0x30");
_Static_assert(offsetof(aetb_header_t, sip_context) == AETB_OFF_SIP_CONTEXT, "sip/context at 0x38");
_Static_assert(offsetof(aetb_header_t, act_flow_offset) == AETB_OFF_ACT_FLOW,
               "act/flow at 0x40");
_Static_assert(offsetof(aetb_header_t, act_flow_size) == AETB_OFF_ACT_FLOW_SIZE,
               "act/flow size at 0x48");
_Static_assert(offsetof(aetb_header_t, mirror_state_offset) == AETB_OFF_MIRROR_STATE,
               "mirror/state at 0x50");
_Static_assert(offsetof(aetb_header_t, mirror_state_size) == AETB_OFF_MIRROR_SIZE,
               "mirror/state size at 0x58");
_Static_assert(offsetof(aetb_header_t, constant_truth_size) == AETB_OFF_CONSTANT_SIZE,
               "constant/truth size at 0x68");
_Static_assert(offsetof(aetb_header_t, reloc_nexus_size) == AETB_OFF_RELOC_SIZE,
               "reloc/nexus size at 0x78");
_Static_assert(offsetof(aetb_header_t, import_nexus_size) == AETB_OFF_IMPORT_SIZE,
               "import/nexus size at 0x88");
_Static_assert(offsetof(aetb_header_t, symtab_size) == AETB_OFF_SYMTAB_SIZE,
               "symtab size at 0xB8");
_Static_assert(offsetof(aetb_header_t, strtab_size) == AETB_OFF_STRTAB_SIZE,
               "strtab size at 0xC8");
/* D-79: the zero-tail declaration must be the pair the emitters write. */
_Static_assert(offsetof(aetb_header_t, pulse_memory_offset) == AETB_OFF_PULSE,
               "pulse/memory offset at 0xF0");
_Static_assert(offsetof(aetb_header_t, pulse_memory_size) == AETB_OFF_PULSE_SIZE,
               "pulse/memory size at 0xF8");

#endif /* AETHEL_AETB_LAYOUT_H */
