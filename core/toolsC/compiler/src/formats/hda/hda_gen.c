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
 * HDA (Hardware Driver Archive) Generation Implementation
 * 
 * 工业级完整实现 - 严格按照《AethelOS 二进制及目录结构.txt》规范
 * 
 * HDA不是传统驱动程序，而是硬件能力契约的描述文件
 * 
 * 完整结构：
 * [256B Header] + [ActFlow] + [MirrorState] + [ConstantTruth]
 */
//错误说法：{
/**
 * 从AETB格式中提取纯x86-64机器码 -- 错误
 * 
 * AETB是编译器后端的中间格式，有256字节的头部。 -- 错误
 * 此函数将code section（从0x100偏移开始）提取出来。 -- 错误
 *  -- 错误
 * 用于：AKI/HDA/SRV等格式，这些格式需要纯机器码而非AETB格式。 -- 错误
 * 
 * 参数：
 *   aetb_data: AETB格式的二进制数据指针 -- 错误
 *   aetb_size: 数据大小 -- 错误
 *   code_out: 输出的机器码指针 -- 错误
 *   code_size_out: 输出的机器码大小 -- 错误
 * 
 * 返回：0 成功，-1 失败  -- 错误
 * }
 */
//正确说法：{
/*
 AETB就是AETB，AETB是给iya目录（应用包）中的运行文件准备的，严禁用于中间文件，AethelOS在底层也不存在中间文件，更没有这番理念 -- 正确
 }
*/

#include "hda.h"
/* The HDA header offsets have exactly one authority; including it here keeps
 * this emitter and the assembly weaver on the same numbers. */
#include "hda_layout.h"
#include <string.h>
#include <stdio.h>

/**
 * 生成硬件驱动的AethelID
 */
AethelID hda_generate_aethel_id(const char *category, const char *type,
                               const uint8_t *payload) {
    char id_type_buf[64];
    snprintf(id_type_buf, sizeof(id_type_buf), "Aethel/Driver/%s/%s", 
             category ? category : "generic", type ? type : "unknown");
    return aethel_id_generate(id_type_buf, payload, NULL);
}

/**
 * 初始化HDA头部
 */
/* ============================================================================
 * HDA 头部：**按设计规范逐偏移写**（docs/design/AethelOS 二进制及目录结构.txt 第三部分）
 *
 *   0x00 magic "HDA!"        0x04 version   0x08 flags   0x0C machine_type
 *   0x10 binding/id  (AethelID, 32B)
 *   0x30 contract/pt (u64)   —— 硬件契约协商入口
 *   0x38 hw/blueprint (u64[4]) —— 硬件逻辑特征指纹
 *   0x58 sip/requirement (u32)   0x5C mode/support (u8: bit0 沙盒 / bit1 架构师)
 *   0x60 act/flow  [offset, size] —— 硬件控制行为（寄存器级操作序列）
 *   0x70 mirror/state [offset, size] —— 状态镜像区
 *   0x80 bridge/id (AethelID, 32B) —— 要求的内核桥接协议 ID
 *   0xFC header/crc (u32)
 *
 * 旧实现走的是 `format_specific[]`（0x70 起）与 `extended_metadata[]`（0x80 起），
 * 于是 SIP 落在 0x78、mode 落在 0x7C、contract 落在 0x80 —— **整体错位**，
 * 任何按设计读取该文件的装载器都会读错。这里改为显式偏移写字节，杜绝结构体布局
 * 再一次悄悄决定线格式。
 * ============================================================================ */
static void hda_poke_u8(uint8_t *h, size_t off, uint8_t v)  { h[off] = v; }
static void hda_poke_u32(uint8_t *h, size_t off, uint32_t v) { memcpy(h + off, &v, 4); }
static void hda_poke_u64(uint8_t *h, size_t off, uint64_t v) { memcpy(h + off, &v, 8); }

void hda_header_init(AethelBinaryHeader *hdr) {
    if (!hdr) return;

    aethel_header_init(hdr, HDA_MAGIC);

    uint8_t *h = (uint8_t *)hdr;
    hda_poke_u32(h, 0x04, 1);            /* version */
    hda_poke_u32(h, 0x08, 0);            /* flags */
    hda_poke_u32(h, 0x0C, 0x3E);         /* machine_type: x86-64（与产品既有约定一致） */
    hda_poke_u64(h, 0x30, 0);            /* contract/pt：由 hda_header_set_contract_entry 写（hda_generate_image_ex 调用，缺入口即报错） */
    for (int k = 0; k < 4; k++) {
        hda_poke_u64(h, 0x38 + 8 * (size_t)k, 0);   /* hw/blueprint[0..3] */
    }
    hda_poke_u32(h, 0x58, 0);            /* sip/requirement */
    hda_poke_u8 (h, 0x5C, 0x03);         /* mode/support: 沙盒 + 架构师都可装载 */
    hda_poke_u8 (h, 0x5D, 0); hda_poke_u8(h, 0x5E, 0); hda_poke_u8(h, 0x5F, 0);
    hda_poke_u64(h, 0x60, 0);            /* act/flow offset */
    hda_poke_u64(h, 0x68, 0);            /* act/flow size   */
    hda_poke_u64(h, 0x70, 0);            /* mirror/state offset */
    hda_poke_u64(h, 0x78, 0);            /* mirror/state size   */
    memset(h + 0x80, 0, 32);             /* bridge/id（AethelID） */
    memset(h + 0xA0, 0, 0xFC - 0xA0);    /* 0xA0-0xFB 保留（v1 规范未定义，保持零） */
    hda_poke_u32(h, 0xFC, 0);            /* header/crc：最后计算 */
}

/**
 * 设置HDA设备信息
 */
void hda_header_set_device_info(AethelBinaryHeader *hdr,
                                uint32_t device_type_id,
                                uint32_t hw_fingerprint) {
    /* 设计规范里 HDA 头没有"设备类型"槽；与硬件身份有关的是 `hw/blueprint[4]`
     * （硬件逻辑特征指纹）。因此：blueprint[0] = 设备类型字，blueprint[1] = 指纹。 */
    if (!hdr) return;
    uint8_t *h = (uint8_t *)hdr;
    hda_poke_u64(h, 0x38, (uint64_t)device_type_id);
    hda_poke_u64(h, 0x40, (uint64_t)hw_fingerprint);
}

/**
 * 设置SIP要求（设计偏移 0x58）。
 *
 * 旧实现写 `format_specific[8]`，那是**结构体相对偏移 0x78** —— 落在
 * mirror/state 的 size 槽上。这些 setter 当时零调用者，所以错位没被发现；
 * 一旦被调用就会把 sip/requirement 写进另一个字段。现在一律按设计偏移写。
 */
void hda_header_set_sip_requirement(AethelBinaryHeader *hdr, uint32_t sip_level) {
    if (!hdr) return;
    hda_poke_u32((uint8_t *)hdr, 0x58, sip_level);
}

/**
 * 设置模式支持（设计偏移 0x5C）。旧实现写 `format_specific[12]` = 0x7C（错位）。
 */
void hda_header_set_mode_support(AethelBinaryHeader *hdr, uint16_t modes) {
    if (!hdr) return;
    hda_poke_u8((uint8_t *)hdr, 0x5C, (uint8_t)(modes & 0xFFu));
}

/**
 * 设置硬件契约入口（设计偏移 0x30 `contract/pt`）。
 *
 * 来源与 `.srv` 的 `srv/genesis` 是同一条链：真实 `@entry` 函数在行为流内的
 * 偏移（`AethelBinaryHeader::genesis_point`）。这是"硬件契约协商入口"，装载器
 * 靠它找到 `keybd/start` 这类函数；写 0 等于没有入口，契约永远无法被赋活。
 */
void hda_header_set_contract_entry(AethelBinaryHeader *hdr, uint64_t entry) {
    if (!hdr) return;
    hda_poke_u64((uint8_t *)hdr, 0x30, entry);   /* 设计的 contract/pt 在 0x30 */
}

/**
 * 设置 ActFlow 区（设计偏移 0x60/0x68）。
 */
void hda_header_set_act_flow(AethelBinaryHeader *hdr, uint64_t off, uint64_t size) {
    if (!hdr) return;
    hda_poke_u64((uint8_t *)hdr, 0x60, off);
    hda_poke_u64((uint8_t *)hdr, 0x68, size);
}

/**
 * 设置 MirrorState 区（设计偏移 0x70/0x78）。
 */
void hda_header_set_mirror_state(AethelBinaryHeader *hdr, uint64_t off, uint64_t size) {
    if (!hdr) return;
    hda_poke_u64((uint8_t *)hdr, 0x70, off);
    hda_poke_u64((uint8_t *)hdr, 0x78, size);
}

/**
 * 完整的HDA镜像生成（设计偏移版，全部输入显式）。
 */
int hda_generate_image_ex(const char *output_file,
                         const uint8_t *code, size_t code_size,
                         const uint8_t *mirror_data, size_t mirror_size,
                         const uint8_t *constant_data, size_t constant_size,
                         const HdaEmitOptions *opts) {
    if (!output_file || !code || code_size == 0) {
        fprintf(stderr, "[HDA] Error: Invalid parameters\n");
        return -1;
    }
    if (!opts) {
        fprintf(stderr, "[HDA] Error: missing HdaEmitOptions\n");
        return -1;
    }
    /* 与 `.srv` 同一条纪律：入口取不到就编译失败，绝不写 0 占位。
     * （偏移 0 只有在"入口函数就是行为流第一段"时才是合法值，所以判据是
     *  "存在 @entry/--entry 这个事实"，而不是"偏移非 0"。） */
    if (!opts->has_contract_entry) {
        fprintf(stderr,
                "[HDA] Error: contract/pt (design offset 0x30, the hardware contract "
                "negotiation entry) cannot be determined: the unit has no @entry "
                "function. Add `@entry` to the contract's negotiation entry (for the "
                "keyboard contract: `@entry func keybd/start(ctx: Context)`), or pass "
                "--entry. A zero contract/pt is not written as a placeholder.\n");
        return -1;
    }
    
    FILE *out = fopen(output_file, "wb");
    if (!out) {
        fprintf(stderr, "[HDA] Error: Cannot create output file '%s'\n", output_file);
        return -1;
    }
    
    /* 从输入数据直接构建 动作流 */
    if (!code || code_size == 0) {
        fprintf(stderr, "[HDA] Error: No code provided\n");
        fclose(out);
        return -1;
    }
    
    /* 构建HDA头部 */
    AethelBinaryHeader hdr;
    hda_header_init(&hdr);
    
    /* 计算各Zone的偏移和大小 */
    uint64_t current_offset = AETHEL_HEADER_SIZE;
    
    /* ActFlow Zone - 硬件控制行为（寄存器级操作序列）：设计的 act/flow 在 0x60/0x68 */
    hda_header_set_act_flow(&hdr, current_offset, (uint64_t)code_size);
    current_offset += code_size;
    
    /* MirrorState Zone - 硬件状态镜像 */
    if (mirror_data && mirror_size > 0) {
        hda_header_set_mirror_state(&hdr, current_offset, (uint64_t)mirror_size);
        current_offset += mirror_size;
    } else {
        hda_header_set_mirror_state(&hdr, 0, 0);
    }
    
    /* 设计规范的 HDA 头**没有** ConstantTruth 槽（0x80 是 bridge/id）。因此 v1 不再
     * 往头里写未定义字段；若有配置表数据，它紧随 MirrorState 之后写出，其位置可由
     * 装载器按 [act/flow, mirror/state] 两段推得。数据库规范补出字段前不臆造偏移。 */
    uint64_t constant_offset = current_offset;
    if (constant_data && constant_size > 0) {
        current_offset += constant_size;
    } else {
        constant_offset = 0;
    }
    
    /* 生成并设置AethelID */
    uint8_t payload[12];
    memset(payload, 0, 12);
    payload[0] = 0x48;  /* 'H' */
    payload[1] = 0x44;  /* 'D' */
    payload[2] = 0x41;  /* 'A' */
    
    AethelID driver_id = hda_generate_aethel_id("hardware", "generic", payload);
    memcpy(hdr.aethel_id, driver_id.bytes, AETHEL_ID_SIZE);
    
    /* D-79：零尾段（PulseMemory / BSS）声明，与 `.aetb`/`.aki` 同一对字段、同一
     * 偏移、同一语义：offset 恰等于本产物的文件长度（这段字节**不在文件里**），
     * size 是装载器必须在进入入口前零写的字节数。偏移取自权威常量头。 */
    if (opts->pulse_memory_size > 0xFFFFFFFFu) {
        fprintf(stderr, "[HDA] Error: zero tail %llu bytes does not fit the u32 "
                        "pulse/memory size field\n",
                (unsigned long long)opts->pulse_memory_size);
        fclose(out);
        return -1;
    }
    /* =====================================================================
     * CR-2: the zero tail (PulseMemory / BSS) starts exactly at the artifact's
     * FILE LENGTH (owner ruling D-79), and the loader maps that region page by
     * page.  A base that is not page aligned therefore gives every zero-tail
     * global a page SKEW: D-78 freezes "the character ring sits at +0x800 inside
     * its ring page", so the ring the kernel maps and the ring the artifact
     * declares silently differ (nothing on either side reports it).
     *
     * The emitted bytes are padded with an EXPLICIT zero run up to
     * AETB_PULSE_ALIGN (4 KiB) and the padded length is what goes into
     * pulse/off at 0xF0 -- so `pulse/off == file length` (D-79) still holds and
     * the pad is declared, not a hole.
     * ===================================================================== */
    uint64_t content_end = current_offset;
    uint64_t padded_end = (content_end + ((uint64_t)AETB_PULSE_ALIGN - 1)) &
                          ~((uint64_t)AETB_PULSE_ALIGN - 1);
    hda_poke_u64((uint8_t *)&hdr, HDA_OFF_PULSE, padded_end);                /* 0xF0 */
    hda_poke_u32((uint8_t *)&hdr, HDA_OFF_PULSE_SIZE,
                 (uint32_t)opts->pulse_memory_size);                          /* 0xF8 (u32) */

    /* 每个设计字段由**被真实调用**的 setter 写；输入一律来自 opts。 */
    hda_header_set_contract_entry(&hdr, opts->contract_entry);   /* 0x30 */
    hda_header_set_device_info(&hdr, opts->device_type_id, opts->hw_fingerprint); /* 0x38/0x40 */
    hda_header_set_sip_requirement(&hdr, opts->sip_requirement); /* 0x58 */
    hda_header_set_mode_support(&hdr, opts->mode_support);       /* 0x5C */

    /* bridge/id（0x80，AethelID）：v1 置零，表示"未要求特定内核桥接协议"。 */
    memset((uint8_t *)&hdr + 0x80, 0, 32);

    /* header/crc：设计规范在 **0xFC**，覆盖 0x00..0xFB。
     * 通用助手把 CRC 放在 0xD8，属另一套布局，这里必须自己算，否则按规范读校验的
     * 装载器永远验不过。 */
    hda_poke_u32((uint8_t *)&hdr, 0xFC, 0);
    uint32_t hda_crc = calculate_crc32((const uint8_t *)&hdr, 0xFC);
    hda_poke_u32((uint8_t *)&hdr, 0xFC, hda_crc);
    
    /* 写入头部 */
    if (aethel_header_write(out, &hdr) != 0) {
        fprintf(stderr, "[HDA] Error: Failed to write header\n");
        fclose(out);
        return -1;
    }
    
    /* 写入ActFlow段 - 硬件控制代码 */
    if (fwrite(code, 1, code_size, out) != code_size) {
        fprintf(stderr, "[HDA] Error: Failed to write ActFlow code\n");
        fclose(out);
        return -1;
    }
    
    /* 写入MirrorState段（若存在） */
    if (mirror_data && mirror_size > 0) {
        if (fwrite(mirror_data, 1, mirror_size, out) != mirror_size) {
            fprintf(stderr, "[HDA] Error: Failed to write MirrorState\n");
            fclose(out);
            return -1;
        }
    }
    
    /* 写出配置表段（不写进头的未定义字段；位置紧随 MirrorState） */
    if (constant_data && constant_size > 0 && constant_offset != 0) {
        if (fwrite(constant_data, 1, constant_size, out) != constant_size) {
            fprintf(stderr, "[HDA] Error: Failed to write ConstantTruth\n");
            fclose(out);
            return -1;
        }
    }
    
    /* CR-2: explicit zero pad up to the page boundary declared in pulse/off. */
    if (padded_end > content_end) {
        static const uint8_t zero_pad[64] = {0};
        uint64_t left = padded_end - content_end;
        while (left > 0) {
            size_t chunk = (left > sizeof(zero_pad)) ? sizeof(zero_pad) : (size_t)left;
            if (fwrite(zero_pad, 1, chunk, out) != chunk) {
                fprintf(stderr, "[HDA] Error: Failed to write the CR-2 page pad\n");
                fclose(out);
                return -1;
            }
            left -= chunk;
        }
    }

    fclose(out);
    
    fprintf(stderr, "[HDA] ✓ Generated: %s (hardware driver archive)\n", output_file);
    fprintf(stderr, "      ActFlow Control: %zu bytes\n", code_size);
    fprintf(stderr, "      MirrorState: %zu bytes\n", mirror_size);
    fprintf(stderr, "      ConstantTruth: %zu bytes\n", constant_size);
    fprintf(stderr, "      Total Size: %zu bytes\n", current_offset);
    fprintf(stderr, "      [HDA] header layout: contract/pt@0x30=0x%llX blueprint@0x38 sip@0x58 "
                    "mode@0x5C act/flow@0x60 mirror@0x70 bridge@0x80 crc@0xFC (=0x%08x)\n",
            (unsigned long long)opts->contract_entry, hda_crc);
    
    return 0;
}
