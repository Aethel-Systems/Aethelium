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
 * SRV (System Service Archive) Generation Implementation
 *
 * 工业级实现 —— 严格按《AethelOS 二进制及目录结构.txt》第四部分（SRV 头）的
 * **逐字段偏移**写字节。
 *
 * 为什么不再用 `AethelBinaryHeader` 的成员赋值：那个通用结构把
 * `format_specific[]`（0x70 起）与 `extended_metadata[]`（0x80 起）当作各格式的
 * 自留地，于是旧实现把 sip/policy 写到 0x78、privilege 写到 0x7C、mode 写到 0x7E、
 * genesis 写到 0x80 —— **整体错位**，任何按设计读 .srv 的装载器都会读到垃圾；
 * 更糟的是 srv_id/srv_type/sip_policy/priv_level 恒 0、mode 写死 0x02、
 * AethelID 由字面量 "system"/"service" 派生，5 个 setter 零调用者。
 *
 * 本文件与上一轮修好的 `formats/hda/hda_gen.c` 用同一套做法：
 *   1. 头部一律用显式偏移的 poke 助手写字节（不靠结构体布局决定线格式）；
 *   2. 每个字段都有真实来源（CLI/AECF/行为流头部），无法得到的字段**显式报错**；
 *   3. AethelID 由调用方给出的 domain/function 派生；
 *   4. crc 在 0xFC，覆盖 0x00..0xFB，用标准 CRC32 复算一致。
 */

#include "srv.h"
/* The SRV header offsets have exactly one authority; including it here keeps
 * this emitter and the assembly weaver on the same numbers. */
#include "srv_layout.h"
#include <string.h>
#include <stdio.h>

/* ---- 显式偏移写入助手（线格式由偏移决定，绝不由结构体布局决定） ---- */
static void srv_poke_u8(uint8_t *h, size_t off, uint8_t v)   { h[off] = v; }
static void srv_poke_u32(uint8_t *h, size_t off, uint32_t v) { memcpy(h + off, &v, 4); }
static void srv_poke_u64(uint8_t *h, size_t off, uint64_t v) { memcpy(h + off, &v, 8); }

/* 设计偏移（docs/design/AethelOS 二进制及目录结构.txt 第四部分） */

/**
 * 生成系统服务的AethelID
 * 类型标记格式：Aethel/Srv/Domain/Function
 */
AethelID srv_generate_aethel_id(const char *domain, const char *function,
                               const uint8_t *payload) {
    char id_type_buf[128];
    snprintf(id_type_buf, sizeof(id_type_buf), "Aethel/Srv/%s/%s",
             (domain && domain[0]) ? domain : "unnamed",
             (function && function[0]) ? function : "unnamed");
    return aethel_id_generate(id_type_buf, payload, NULL);
}

/**
 * 初始化SRV头部：按设计偏移逐字段清零，magic/version 就位。
 */
void srv_header_init(AethelBinaryHeader *hdr) {
    if (!hdr) return;

    aethel_header_init(hdr, MAGIC_SRV);

    uint8_t *h = (uint8_t *)hdr;
    srv_poke_u32(h, SRV_OFF_MAGIC, MAGIC_SRV);
    srv_poke_u32(h, SRV_OFF_VERSION, FORMAT_VERSION_V1);
    srv_poke_u32(h, SRV_OFF_FLAGS, 0);                 /* 产品约定字段（同 .hda） */
    srv_poke_u32(h, SRV_OFF_MACHINE_TYPE, SRV_MACHINE_TYPE_X86_64);
    memset(h + SRV_OFF_SPHERE_ID, 0, 32);              /* sphere/id：由 setter 填 */
    srv_poke_u64(h, SRV_OFF_GENESIS, 0);
    srv_poke_u64(h, SRV_OFF_SIP_POLICY, 0);
    srv_poke_u64(h, SRV_OFF_ACT_FLOW_OFF, 0);
    srv_poke_u64(h, SRV_OFF_ACT_FLOW_SIZE, 0);
    srv_poke_u64(h, SRV_OFF_MIRROR_OFF, 0);
    srv_poke_u64(h, SRV_OFF_MIRROR_SIZE, 0);
    srv_poke_u64(h, SRV_OFF_SCHEMA_OFF, 0);
    srv_poke_u64(h, SRV_OFF_SCHEMA_SIZE, 0);
    srv_poke_u32(h, SRV_OFF_PRIVILEGE, 0);
    srv_poke_u8(h, SRV_OFF_MODE, SRV_MODE_SHARED);
    /* 0x75..0xFB：设计未定义，保持零（不臆造字段） */
    memset(h + SRV_OFF_MODE + 1, 0, SRV_OFF_CRC - (SRV_OFF_MODE + 1));
    srv_poke_u32(h, SRV_OFF_CRC, 0);                   /* 最后计算 */
}

/* ---- 逐字段 setter -------------------------------------------------------- */

void srv_header_set_sphere_id(AethelBinaryHeader *hdr, const AethelID *id) {   /* 0x10 */
    if (!hdr || !id) return;
    memcpy((uint8_t *)hdr + SRV_OFF_SPHERE_ID, id->bytes, AETHEL_ID_SIZE);
}

void srv_header_set_machine_type(AethelBinaryHeader *hdr, uint32_t mt) {       /* 0x0C */
    if (!hdr) return;
    srv_poke_u32((uint8_t *)hdr, SRV_OFF_MACHINE_TYPE, mt);
}

void srv_header_set_genesis(AethelBinaryHeader *hdr, uint64_t genesis) {       /* 0x30 */
    if (!hdr) return;
    srv_poke_u64((uint8_t *)hdr, SRV_OFF_GENESIS, genesis);
}

void srv_header_set_sip_policy(AethelBinaryHeader *hdr, uint64_t policy) {     /* 0x38 */
    if (!hdr) return;
    srv_poke_u64((uint8_t *)hdr, SRV_OFF_SIP_POLICY, policy);
}

void srv_header_set_act_flow(AethelBinaryHeader *hdr, uint64_t off, uint64_t size) {     /* 0x40/0x48 */
    if (!hdr) return;
    srv_poke_u64((uint8_t *)hdr, SRV_OFF_ACT_FLOW_OFF, off);
    srv_poke_u64((uint8_t *)hdr, SRV_OFF_ACT_FLOW_SIZE, size);
}

void srv_header_set_mirror_state(AethelBinaryHeader *hdr, uint64_t off, uint64_t size) { /* 0x50/0x58 */
    if (!hdr) return;
    srv_poke_u64((uint8_t *)hdr, SRV_OFF_MIRROR_OFF, off);
    srv_poke_u64((uint8_t *)hdr, SRV_OFF_MIRROR_SIZE, size);
}

void srv_header_set_schema_nexus(AethelBinaryHeader *hdr, uint64_t off, uint64_t size) { /* 0x60/0x68 */
    if (!hdr) return;
    srv_poke_u64((uint8_t *)hdr, SRV_OFF_SCHEMA_OFF, off);
    srv_poke_u64((uint8_t *)hdr, SRV_OFF_SCHEMA_SIZE, size);
}

void srv_header_set_privilege_level(AethelBinaryHeader *hdr, uint32_t level) { /* 0x70 */
    if (!hdr) return;
    srv_poke_u32((uint8_t *)hdr, SRV_OFF_PRIVILEGE, level);
}

/* D-79: 零尾段（PulseMemory / BSS）声明 —— 与 `.aetb`/`.aeb`、`.aki`、`.hda`
 * 同一对字段、同一偏移、同一语义。`off` 恰等于本产物文件长度（这段字节不在文件
 * 里），`size` 是装载器进入入口前必须零写的字节数。 */
void srv_header_set_pulse_memory(AethelBinaryHeader *hdr, uint64_t off, uint64_t size) {
    if (!hdr) return;
    srv_poke_u64((uint8_t *)hdr, SRV_OFF_PULSE, off);                 /* 0xF0 (u64) */
    srv_poke_u32((uint8_t *)hdr, SRV_OFF_PULSE_SIZE, (uint32_t)size); /* 0xF8 (u32) */
}

void srv_header_set_mode_behavior(AethelBinaryHeader *hdr, uint8_t behavior) { /* 0x74 */
    if (!hdr) return;
    srv_poke_u8((uint8_t *)hdr, SRV_OFF_MODE, behavior);
}

/* ============================================================================
 * 完整的SRV镜像生成（设计偏移版）
 * ============================================================================ */
int srv_generate_image_ex(const char *output_file,
                          const uint8_t *code, size_t code_size,
                          const uint8_t *mirror_data, size_t mirror_size,
                          const uint8_t *schema_data, size_t schema_size,
                          const SrvEmitOptions *opts) {
    if (!output_file || !code || code_size == 0) {
        fprintf(stderr, "[SRV] Error: Invalid parameters (output/code required)\n");
        return -1;
    }
    /* E-0.4/D-47：每一个字段都必须有真实来源；得不到就报错，不写占位。 */
    if (!opts) {
        fprintf(stderr, "[SRV] Error: no SrvEmitOptions supplied\n");
        return -1;
    }
    if (!opts->domain || !opts->domain[0] || !opts->function || !opts->function[0]) {
        fprintf(stderr,
                "[SRV] Error: sphere/id needs a real identity: pass --srv-domain <D> and "
                "--srv-function <F> (the id decrypts to Aethel/Srv/Domain/Function). "
                "The old literal-derived \"system\"/\"service\" id was a placeholder and has "
                "been removed.\n");
        return -1;
    }
    if (!opts->has_genesis) {
        fprintf(stderr,
                "[SRV] Error: srv/genesis (design offset 0x30, the service life point) cannot "
                "be derived: the source has no @entry function. Give the service an entry "
                "point rather than shipping a zero life point.\n");
        return -1;
    }
    if (opts->mode_behavior > SRV_MODE_SHARED) {
        fprintf(stderr, "[SRV] Error: mode/behavior must be 0 (sandbox), 1 (architect) or 2 (shared), got %u\n",
                (unsigned)opts->mode_behavior);
        return -1;
    }

    FILE *out = fopen(output_file, "wb");
    if (!out) {
        fprintf(stderr, "[SRV] Error: Cannot create output file '%s'\n", output_file);
        return -1;
    }

    AethelBinaryHeader hdr;
    srv_header_init(&hdr);

    /* 1. sphere/id：由调用方给出的 domain/function 派生（真实来源，非字面量） */
    uint8_t payload[12];
    memset(payload, 0, 12);
    /* 12 字节加密负载：前若干字节是 "Srv\0" + domain/function 的 FNV-1a 指纹，
     * 其余为零。它是身份派生材料，不是随机占位。 */
    {
        size_t dlen = strlen(opts->domain);
        size_t flen = strlen(opts->function);
        uint32_t h = 0x811C9DC5u;   /* FNV-1a 32 */
        size_t i;
        for (i = 0; i < dlen; i++) { h ^= (uint8_t)opts->domain[i]; h *= 0x01000193u; }
        for (i = 0; i < flen; i++) { h ^= (uint8_t)opts->function[i]; h *= 0x01000193u; }
        payload[0] = 'S'; payload[1] = 'r'; payload[2] = 'v'; payload[3] = 0;
        payload[4] = (uint8_t)(h & 0xFF);
        payload[5] = (uint8_t)((h >> 8) & 0xFF);
        payload[6] = (uint8_t)((h >> 16) & 0xFF);
        payload[7] = (uint8_t)((h >> 24) & 0xFF);
    }
    AethelID sphere = srv_generate_aethel_id(opts->domain, opts->function, payload);

    /* 2. 各 Zone 的偏移/大小 */
    uint64_t current_offset = AETHEL_HEADER_SIZE;   /* 0x100 */
    uint64_t act_off = current_offset;
    uint64_t act_size = (uint64_t)code_size;
    current_offset += code_size;

    uint64_t mirror_off = 0, mirror_sz = 0;
    if (mirror_data && mirror_size > 0) {
        mirror_off = current_offset;
        mirror_sz = (uint64_t)mirror_size;
        current_offset += mirror_size;
    }

    uint64_t schema_off = 0, schema_sz = 0;
    if (schema_data && schema_size > 0) {
        schema_off = current_offset;
        schema_sz = (uint64_t)schema_size;
        current_offset += schema_size;
    }

    /* 3. 每个字段都经 setter 落位（setter 全部被真实调用，恒 0 占位已消灭） */
    srv_header_set_machine_type(&hdr, opts->machine_type ? opts->machine_type : (uint32_t)SRV_MACHINE_TYPE_X86_64);
    srv_header_set_sphere_id(&hdr, &sphere);
    srv_header_set_genesis(&hdr, opts->genesis);
    srv_header_set_sip_policy(&hdr, opts->sip_policy);
    srv_header_set_act_flow(&hdr, act_off, act_size);
    srv_header_set_mirror_state(&hdr, mirror_off, mirror_sz);
    srv_header_set_schema_nexus(&hdr, schema_off, schema_sz);
    srv_header_set_privilege_level(&hdr, opts->privilege_level);
    srv_header_set_mode_behavior(&hdr, opts->mode_behavior);
    /* D-79：零尾段。CRC 覆盖 0x00..0xFB（含 0xF0/0xF8），所以必须在算 CRC 之前写。 */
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
    srv_header_set_pulse_memory(&hdr, padded_end, opts->pulse_memory_size);

    /* 4. header/crc：设计在 0xFC，覆盖 0x00..0xFB。通用助手把 CRC 放在 0xD8
     *（那是另一套布局），因此这里必须自己按设计偏移算，否则按规范校验的装载器
     * 永远验不过。 */
    srv_poke_u32((uint8_t *)&hdr, SRV_OFF_CRC, 0);
    uint32_t srv_crc = calculate_crc32((const uint8_t *)&hdr, SRV_OFF_CRC);
    srv_poke_u32((uint8_t *)&hdr, SRV_OFF_CRC, srv_crc);

    if (aethel_header_write(out, &hdr) != 0) {
        fprintf(stderr, "[SRV] Error: Failed to write header\n");
        fclose(out);
        return -1;
    }
    if (fwrite(code, 1, code_size, out) != code_size) {
        fprintf(stderr, "[SRV] Error: Failed to write ActFlow\n");
        fclose(out);
        return -1;
    }
    if (mirror_sz > 0 && fwrite(mirror_data, 1, mirror_size, out) != mirror_size) {
        fprintf(stderr, "[SRV] Error: Failed to write MirrorState\n");
        fclose(out);
        return -1;
    }
    if (schema_sz > 0 && fwrite(schema_data, 1, schema_size, out) != schema_size) {
        fprintf(stderr, "[SRV] Error: Failed to write schema/nexus\n");
        fclose(out);
        return -1;
    }

    /* CR-2: explicit zero pad up to the page boundary declared in pulse/off. */
    if (padded_end > content_end) {
        static const uint8_t zero_pad[64] = {0};
        uint64_t left = padded_end - content_end;
        while (left > 0) {
            size_t chunk = (left > sizeof(zero_pad)) ? sizeof(zero_pad) : (size_t)left;
            if (fwrite(zero_pad, 1, chunk, out) != chunk) {
                fprintf(stderr, "[SRV] Error: Failed to write the CR-2 page pad\n");
                fclose(out);
                return -1;
            }
            left -= chunk;
        }
    }

    fclose(out);

    fprintf(stderr, "[SRV] ✓ Generated: %s (system service archive)\n", output_file);
    fprintf(stderr, "      sphere/id: Aethel/Srv/%s/%s\n", opts->domain, opts->function);
    fprintf(stderr, "      ActFlow: %llu bytes @0x%llX\n",
            (unsigned long long)act_size, (unsigned long long)act_off);
    fprintf(stderr, "      MirrorState: %llu bytes @0x%llX\n",
            (unsigned long long)mirror_sz, (unsigned long long)mirror_off);
    fprintf(stderr, "      schema/nexus: %llu bytes @0x%llX\n",
            (unsigned long long)schema_sz, (unsigned long long)schema_off);
    fprintf(stderr, "      srv/genesis=0x%llX sip/policy=0x%llX privilege=%u mode=%u\n",
            (unsigned long long)opts->genesis, (unsigned long long)opts->sip_policy,
            (unsigned)opts->privilege_level, (unsigned)opts->mode_behavior);
    fprintf(stderr, "      [SRV] header layout: sphere@0x10 genesis@0x30 sip@0x38 act/flow@0x40 "
                    "mirror@0x50 schema@0x60 privilege@0x70 mode@0x74 crc@0xFC (=0x%08x)\n",
            srv_crc);

    return 0;
}
