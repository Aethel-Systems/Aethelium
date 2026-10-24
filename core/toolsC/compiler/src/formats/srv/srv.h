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
 * SRV (System Service Archive) Format Header
 *
 * 系统服务二进制格式定义。SRV 是提供功能接口的逻辑实体，无用户概念，仅有调用权限。
 *
 * 头部布局的**唯一权威**是
 *   `docs/design/AethelOS 二进制及目录结构.txt` 第四部分（SRV 头 0x00-0xFF）：
 *
 *   0x00 magic "SRV!"   0x04 version   0x08 flags   0x0C machine_type
 *   0x10 sphere/id      (AethelID, 32B)  —— 解密：Aethel/Srv/Domain/Function
 *   0x30 srv/genesis    (u64)            —— 服务生命点（行为流内的入口偏移）
 *   0x38 sip/policy     (u64)            —— SIP 策略位图（哪些 AethelID 可调用）
 *   0x40 act/flow       (u64[2])         —— 行为逻辑 [偏移, 大小]
 *   0x50 mirror/state   (u64[2])         —— 运行时状态 [偏移, 大小]
 *   0x60 schema/nexus   (u64[2])         —— AethelA 反射枢纽（接口与参数）[偏移, 大小]
 *   0x70 privilege/lvl  (u32)
 *   0x74 mode/behavior  (u8: 0 仅沙盒 / 1 仅架构师 / 2 共有)
 *   0xFC header/crc     (u32)            —— 覆盖 0x00..0xFB 的标准 CRC32
 *
 * `0x08`/`0x0C` 在 `.txt` 设计里没有命名；沿用上一轮 `.hda` 冻结的产品约定
 * （flags=0、machine_type=x86-64/ARM64），**不臆造新字段**。
 */

#ifndef AETHELC_COMPILER_FORMATS_SRV_H
#define AETHELC_COMPILER_FORMATS_SRV_H

#include "../common/format_common.h"
#include <stdint.h>
#include <stdio.h>

/* SRV 魔数定义 */
#define MAGIC_SRV           0x21565253  /* "SRV!" */

/* 设计里 mode/behavior 的三个取值 */
#define SRV_MODE_SANDBOX_ONLY    0u
#define SRV_MODE_ARCHITECT_ONLY  1u
#define SRV_MODE_SHARED          2u

/* `machine_type` 契约值（与 aki/hda 使用同一张机器契约表） */
#define SRV_MACHINE_TYPE_X86_64  0x3Eu
#define SRV_MACHINE_TYPE_ARM64   0xB7u

/* ============================================================================
 * SRV 生成接口 - 工业级完整实现
 * ============================================================================ */

/* 生成 .srv 所需的一切输入。每个字段都有**明确来源**；任何无法从输入得到的
 * 字段一律显式报错，绝不留下恒 0 占位（E-0.4 / D-47）。 */
typedef struct {
    const char *domain;        /* sphere/id 派生：Aethel/Srv/<domain>/<function> —— 必填 */
    const char *function;      /* 同上 —— 必填 */
    uint64_t    sip_policy;    /* design 0x38；调用方给出（缺省 0 = 默认拒绝） */
    uint32_t    privilege_level; /* design 0x70 */
    uint8_t     mode_behavior; /* design 0x74（0/1/2） */
    uint64_t    genesis;       /* design 0x30：行为流内的入口偏移 */
    int         has_genesis;   /* 0 → 报错：无法确定服务生命点 */
    uint32_t    machine_type;  /* design 0x0C（产品约定字段） */
    /* D-79: the zero tail (PulseMemory / BSS) length; written to the shared
     * `pulse/memory` pair at 0xF0/0xF8 (offset = artifact file size). */
    uint64_t    pulse_memory_size;
} SrvEmitOptions;

/**
 * 初始化SRV头部（按设计偏移逐字段写零，magic/version 就位）
 */
void srv_header_init(AethelBinaryHeader *hdr);

/**
 * 生成系统服务的AethelID
 * 类型标记格式：Aethel/Srv/Domain/Function
 */
AethelID srv_generate_aethel_id(const char *domain, const char *function,
                               const uint8_t *payload);

/* 逐字段 setter —— 每个都在 srv_generate_image_ex() 里被真实调用 */
void srv_header_set_sphere_id(AethelBinaryHeader *hdr, const AethelID *id);   /* 0x10 */
void srv_header_set_machine_type(AethelBinaryHeader *hdr, uint32_t mt);       /* 0x0C */
void srv_header_set_genesis(AethelBinaryHeader *hdr, uint64_t genesis);       /* 0x30 */
void srv_header_set_sip_policy(AethelBinaryHeader *hdr, uint64_t policy);     /* 0x38 */
void srv_header_set_act_flow(AethelBinaryHeader *hdr, uint64_t off, uint64_t size);      /* 0x40/0x48 */
void srv_header_set_mirror_state(AethelBinaryHeader *hdr, uint64_t off, uint64_t size);  /* 0x50/0x58 */
void srv_header_set_schema_nexus(AethelBinaryHeader *hdr, uint64_t off, uint64_t size);  /* 0x60/0x68 */
void srv_header_set_privilege_level(AethelBinaryHeader *hdr, uint32_t level); /* 0x70 */
void srv_header_set_mode_behavior(AethelBinaryHeader *hdr, uint8_t behavior); /* 0x74 */
void srv_header_set_pulse_memory(AethelBinaryHeader *hdr, uint64_t off, uint64_t size); /* 0xF0/0xF8, D-79 */

/**
 * 从编译产生的二进制生成SRV镜像（设计偏移版）。
 *
 * [Full Structure]（设计第四部分）：
 * - ActFlow Zone    -> act/flow     (0x40/0x48)
 * - MirrorState Zone-> mirror/state (0x50/0x58)
 * - 反射/元数据段    -> schema/nexus (0x60/0x68)  ← 设计里 SRV **没有** ConstantTruth 槽
 *
 * @param output_file     输出SRV文件路径
 * @param code            ActFlow 业务代码
 * @param code_size       ActFlow 大小
 * @param mirror_data     MirrorState 数据 (NULL 表示无)
 * @param mirror_size     MirrorState 大小
 * @param schema_data     schema/nexus 数据 (NULL 表示无)
 * @param schema_size     schema/nexus 大小
 * @param opts            全部真实输入；缺失必填项 → 返回 -1 并打印原因
 * @return                成功返回0，失败返回非0
 */
int srv_generate_image_ex(const char *output_file,
                          const uint8_t *code, size_t code_size,
                          const uint8_t *mirror_data, size_t mirror_size,
                          const uint8_t *schema_data, size_t schema_size,
                          const SrvEmitOptions *opts);

#endif
