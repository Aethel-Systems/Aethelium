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
 * HDA (Hardware Driver Archive) Format Header
 * 
 * 硬件驱动二进制格式定义
 * HDA是对硬件行为的"描述文件"，不是传统驱动程序
 * 
 * 包含：
 * - Header (256字节)
 * - [Full Structure]:
 *   1. ActFlow Zone: 寄存器级操作序列、硬件控制行为
 *   2. MirrorState Zone: 硬件状态镜像
 *   3. ConstantTruth Zone: 硬件特定配置表、契约元数据
 */

#ifndef AETHELC_COMPILER_FORMATS_HDA_H
#define AETHELC_COMPILER_FORMATS_HDA_H

#include "../common/format_common.h"
#include <stdint.h>
#include <stdio.h>

/* HDA 魔数定义 */
#define MAGIC_HDA           0x21414448  /* "HDA!" */

/* ============================================================================
 * HDA头部格式定义 (基于AethelBinaryHeader的扩展)
 * ============================================================================ */

/**
 * HDA特定的头部扩展字段
 * 
 * 在AethelBinaryHeader的format_specific区域（0x70-0x7F）和
 * extended_metadata区域（0x80-0xD7）中的布局：
 */
typedef struct {
    /* 0x70-0x73: 硬件设备类型ID */
    uint32_t device_type_id;
    
    /* 0x74-0x77: 硬件特征指纹（用于验证硬件） */
    uint32_t hw_fingerprint;
    
    /* 0x78-0x7B: 最低SIP保护等级 */
    uint32_t sip_requirement;
    
    /* 0x7C-0x7D: 模式支持位图 (Bit0: 沙盒, Bit1: 架构师) */
    uint16_t mode_support;
    
    /* 0x7E-0x7F: 保留 */
    uint16_t reserved_0;
    
    /* 0x80-0x87: 硬件契约协商入口点 */
    uint64_t contract_entry;
    
    /* 0x88-0x8F: 硬件初始化入口 */
    uint64_t hw_init_entry;
} HDA_SpecificHeader;

/* ============================================================================
 * HDA 生成接口 - 工业级完整实现
 * ============================================================================ */

/**
 * 初始化HDA头部
 */
void hda_header_init(AethelBinaryHeader *hdr);

/**
 * 生成硬件驱动的AethelID
 * 类型标记格式：Aethel/Driver/Category/Type
 */
AethelID hda_generate_aethel_id(const char *category, const char *type,
                               const uint8_t *payload);

/**
 * 设置HDA的硬件类型和指纹
 */
void hda_header_set_device_info(AethelBinaryHeader *hdr,
                                uint32_t device_type_id,
                                uint32_t hw_fingerprint);

/**
 * 设置HDA的SIP要求
 */
void hda_header_set_sip_requirement(AethelBinaryHeader *hdr, uint32_t sip_level);

/**
 * 设置硬件驱动支持的模式
 */
void hda_header_set_mode_support(AethelBinaryHeader *hdr, uint16_t modes);

/**
 * 设置硬件契约入口（设计偏移 0x30 `contract/pt`）。
 *
 * `contract_entry` 是**行为流内的入口偏移**，来源与 `.srv` 的 `srv/genesis`
 * 完全同一条链（`aethelc_main.c` 的 genesis 计算）：真实 `@entry` 函数的
 * `genesis_point`。取不到就由 `hda_generate_image_ex()` 显式报错，绝不写 0。
 */
void hda_header_set_contract_entry(AethelBinaryHeader *hdr, uint64_t entry);

/* 逐字段 setter —— 每个都在 hda_generate_image_ex() 里被真实调用，且一律用
 * 设计偏移显式写字节（绝不用 `format_specific[]` 之类结构体相对偏移：旧版
 * `hda_header_set_sip_requirement` 写 `format_specific[8]` = 0x78，
 * `hda_header_set_mode_support` 写 `[12]` = 0x7C，都是**旧布局的错位**）。 */
void hda_header_set_act_flow(AethelBinaryHeader *hdr, uint64_t off, uint64_t size);      /* 0x60/0x68 */
void hda_header_set_mirror_state(AethelBinaryHeader *hdr, uint64_t off, uint64_t size);  /* 0x70/0x78 */

/* ============================================================================
 * HDA 生成的全部输入。
 *
 * 与 `SrvEmitOptions` 同构：每个字段都有明确来源；无法从输入得到的必须由调用方
 * 显式给出（哪怕是"确认为 0"），绝不在生成器里留下"没人写"的槽。
 * ========================================================================= */
typedef struct {
    uint64_t contract_entry;     /* design 0x30 contract/pt：行为流内的真实入口偏移 */
    int      has_contract_entry; /* 0 → 显式报错（无法确定硬件契约协商入口） */
    uint32_t device_type_id;     /* design 0x38 hw/blueprint[0]（无输入时显式 0） */
    uint32_t hw_fingerprint;     /* design 0x40 hw/blueprint[1]（无输入时显式 0） */
    uint32_t sip_requirement;    /* design 0x58 sip/requirement（0 = 最低要求） */
    uint16_t mode_support;       /* design 0x5C mode/support（沙盒|架构师 = 0x03） */
    /* D-79: the zero tail (PulseMemory / BSS) length.  The generator writes the
     * shared `pulse/memory` pair at 0xF0/0xF8: offset = the artifact's file size
     * (the bytes are NOT in the file), size = this value.  0 = no zero tail. */
    uint64_t pulse_memory_size;  /* design 0xF8 pulse/memory size */
} HdaEmitOptions;

/**
 * 从编译产生的二进制生成HDA镜像（设计偏移版）。
 *
 * 完整的[Full Structure]实现：
 * - ActFlow Zone: 寄存器级操作 + 硬件控制行为
 * - MirrorState Zone: 硬件运行时状态（可选）
 * - 尾随配置表 Zone: 硬件配置表、契约元数据（可选；HDA v1 头里没有 ConstantTruth 槽）
 *
 * @param output_file     输出HDA文件路径
 * @param code            编译产生的ActFlow硬件操作码
 * @param code_size       ActFlow大小
 * @param mirror_data     MirrorState数据 (NULL表示无)
 * @param mirror_size     MirrorState大小
 * @param constant_data   尾随配置表数据 (NULL表示无)
 * @param constant_size   尾随配置表大小
 * @param opts            全部真实输入；`has_contract_entry == 0` → 返回非 0 并打印原因
 * @return                成功返回0，失败返回非0
 */
int hda_generate_image_ex(const char *output_file,
                         const uint8_t *code, size_t code_size,
                         const uint8_t *mirror_data, size_t mirror_size,
                         const uint8_t *constant_data, size_t constant_size,
                         const HdaEmitOptions *opts);

#endif
