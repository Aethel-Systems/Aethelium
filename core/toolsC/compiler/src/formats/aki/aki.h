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
 * AKI (Aethel Kernel Image) Format Header
 * 
 * AKI 包含：
 * - Header (256字节) - 标准AethelBinaryHeader + AKI特定扩展
 * - [Full Structure]:
 *   1. ActFlow Zone: x86-64机器码 + vCore调度器、SIP实时拦截逻辑
 *   2. TruthStatic Zone: 系统预设的AethelID字典、配置表
 *   3. AethelA Compiler Engine: SourceInterpretor、SipWeaver、TargetMorpher等
 *   4. IdentityNexus: AethelID 与内核入口/区段/引擎组件的强绑定表
 */

#ifndef AETHEL_FORMAT_AKI_H
#define AETHEL_FORMAT_AKI_H

#include "../common/format_common.h"
#include <stdint.h>
#include <stdio.h>

/* AKI 魔数定义 */
#define MAGIC_AKI           0x21494B41  /* "AKI!" */

/* ============================================================================
 * AKI头部格式定义 (基于AethelBinaryHeader的扩展)
 * ============================================================================ */

/**
 * AKI特定的头部扩展字段
 *
 * 在AethelBinaryHeader的format_specific区域（0x70-0x7F）和
 * extended_metadata区域（0x80-0xD7）中的布局。
 *
 * 每个成员的绝对偏移由 `formats/aki_layout.h`（AKI_OFF_*）冻结，并由该文件的
 * `_Static_assert` 逐条绑定到本结构体上 —— 这里曾经写成 mode@0x80、
 * aethela_flags@0x88、reserved_0@0x90，但结构体的自然对齐根本给不出这些位置，
 * 于是"注释里的布局"和"编译器看到的布局"是两张皮。现在只有一张。
 */
typedef struct {
    /* 0x70-0x77: SIP核心权限向量 */
    uint64_t sip_vector;
    
    /* 0x78-0x7F: 物理加载原点 (通常0x100000) */
    uint64_t genesis_point;
    
    /* 0x80: 模式亲和度 (0=强制沙盒, 1=架构师优先) */
    uint8_t mode_affinity;
    
    /* 0x81: AethelA编译器标记 */
    uint8_t aethela_flags;
    
    /* 0x82-0x8F: 保留 (14 字节，补齐到 0x90) */
    uint8_t reserved_0[14];
    
    /* 0x90-0x97: IdentityNexus blob 在文件中的偏移（0 = 无）
     * 这是 AKI 扩展字段：`.let -> .aki` 织造路径真的会写出这块 Nexus，
     * 因此必须有一个可读的落点。共享头视图把 0x90 起记为"预留"，
     * 该预留段的第一条 8 字节即此字段。 */
    uint64_t nexus_offset;
    
    /* 0x98-0x9F: 保留 */
    uint8_t reserved_1[8];
    
    /* 0xA0-0xA7: vCore调度器偏移 */
    uint64_t vcore_scheduler_offset;
    
    /* 0xA8-0xAF: AethelA引擎入口点 */
    uint64_t aethela_engine_entry;
} AKI_SpecificHeader;

/* ============================================================================
 * AKI 生成接口 - 工业级完整实现
 * ============================================================================ */

/**
 * 初始化AKI头部
 */
void aki_header_init(AethelBinaryHeader *hdr);

/**
 * 生成内核的AethelID
 * 类型标记：Aethel/Kernel/Origin
 */
AethelID aki_generate_aethel_id(const uint8_t *payload);

/**
 * 设置AKI头部的SIP向量
 * SIP向量决定全局权限基准
 */
void aki_header_set_sip_vector(AethelBinaryHeader *hdr, uint64_t sip_vector);

/**
 * 设置AKI头部的Genesis Point
 * 物理加载原点，通常为0x100000
 */
void aki_header_set_genesis_point(AethelBinaryHeader *hdr, uint64_t genesis_point);

/**
 * 设置AKI的模式亲和度
 * 0: 强制沙盒  1: 架构师优先
 */
void aki_header_set_mode_affinity(AethelBinaryHeader *hdr, uint8_t affinity);

/**
 * 设置vCore调度器偏移
 */
void aki_header_set_vcore_scheduler(AethelBinaryHeader *hdr, uint64_t offset);

/**
 * 设置AethelA编译引擎入口点
 */
void aki_header_set_aethela_engine(AethelBinaryHeader *hdr, uint64_t entry);

/**
 * 从编译产生的二进制生成AKI镜像
 * 
 * 完整的[Full Structure]实现：
 * - ActFlow Zone: x86-64机器码 + vCore调度器 + SIP拦截逻辑
 * - TruthStatic Zone: AethelID字典、预设元数据（可选附加payload）
 * - AethelA Logic Zone: SourceInterpretor / SipWeaver / TargetMorpher manifest
 * - IdentityNexus: AethelID 与区段/组件目标偏移的绑定记录
 * 
 * @param output_file     输出AKI文件路径
 * @param code            编译产生的ActFlow机器码
 * @param code_size       ActFlow大小
 * @param mirror_data     TruthStatic附加数据 (NULL表示无)
 * @param mirror_size     TruthStatic附加数据大小
 * @param constant_data   AethelA Logic附加数据 (NULL表示无)
 * @param constant_size   AethelA Logic附加数据大小
 * @return                成功返回0，失败返回非0
 */
int aki_generate_image(const char *output_file,
                       const uint8_t *code, size_t code_size,
                       const uint8_t *mirror_data, size_t mirror_size,
                       const uint8_t *constant_data, size_t constant_size,
                       uint64_t genesis_point,
                       uint64_t pulse_memory_size);

/**
 * 从AETB中提取纯机器码（如果输入是AETB格式）
 */
int aki_extract_code_from_aetb(const uint8_t *input, size_t input_size,
                                const uint8_t **output, size_t *output_size);

#endif /* AETHEL_FORMAT_AKI_H */
