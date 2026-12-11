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
#include "common/aethelid.h"
#include "common/serial.h"
#include "common/xxh3.h"

#include <stdio.h>

#if defined(__APPLE__)
#include <stdlib.h>   /* arc4random_buf */
#elif defined(__linux__)
#include <sys/random.h>
#include <errno.h>
#else
#include <stdio.h>
#endif

void aid_zero(AethelId *id) { memset(id->b, 0, sizeof(id->b)); }

int aid_is_zero(const AethelId *id)
{
    size_t i;
    for (i = 0; i < AETHEL_ID_SIZE; i++) if (id->b[i]) return 0;
    return 1;
}

int aid_equal(const AethelId *a, const AethelId *b)
{
    return memcmp(a->b, b->b, AETHEL_ID_SIZE) == 0;
}

void aid_copy(AethelId *dst, const AethelId *src) { memcpy(dst->b, src->b, AETHEL_ID_SIZE); }

int aid_compare(const AethelId *a, const AethelId *b)
{
    return memcmp(a->b, b->b, AETHEL_ID_SIZE);
}

/* 契约冻结的前缀常量（AEFS.md §3.2.1 前缀约定） */
#define AEF_PREFIX_SYSTEM   "0000"   /* 系统级核心卷 */
#define AEF_PREFIX_HOME     "1001"   /* 主用户主目录 */
#define AEF_PREFIX_DOCS     "1002"   /* 用户个人文档 */
#define AEF_PREFIX_TEMP     "FFFF"   /* 可安全抹除的临时卷 */

void aid_set_prefix(AethelId *id, const char *prefix)
{
    size_t i;
    for (i = 0; i < AEF_ID_PREFIX_BYTES; i++) {
        char c = (prefix && prefix[i]) ? prefix[i] : '0';
        if (c < '0' || c > '9') c = '0';
        id->b[i] = (u8)c;   /* 大端：字节 0 是人类读到的最左字符 */
    }
    (void)AEF_PREFIX_SYSTEM; (void)AEF_PREFIX_HOME;
    (void)AEF_PREFIX_DOCS; (void)AEF_PREFIX_TEMP;
}

void aid_get_prefix(const AethelId *id, char out[8])
{
    size_t i;
    for (i = 0; i < AEF_ID_PREFIX_BYTES; i++) {
        if (id->b[i] < '0' || id->b[i] > '9') { out[0] = 0; return; }
        out[i] = (char)id->b[i];
    }
    out[AEF_ID_PREFIX_BYTES] = 0;
}

void aid_random(AethelId *id)
{
#if defined(__APPLE__)
    arc4random_buf(id->b + AEF_ID_PREFIX_BYTES, AEF_ID_ENTROPY_BYTES);
#elif defined(__linux__)
    if (getrandom(id->b + AEF_ID_PREFIX_BYTES, AEF_ID_ENTROPY_BYTES, 0) != (ssize_t)AEF_ID_ENTROPY_BYTES) {
        FILE *f = fopen("/dev/urandom", "rb");
        if (!f || fread(id->b + AEF_ID_PREFIX_BYTES, 1, AEF_ID_ENTROPY_BYTES, f) != AEF_ID_ENTROPY_BYTES) {
            if (f) fclose(f);
            fprintf(stderr, "aefstool: 错误: 无法从宿主取得密码学随机源\n");
            exit(AEF_EXIT_FAIL);
        }
        fclose(f);
    }
#else
    {
        FILE *f = fopen("/dev/urandom", "rb");
        if (!f || fread(id->b + AEF_ID_PREFIX_BYTES, 1, AEF_ID_ENTROPY_BYTES, f) != AEF_ID_ENTROPY_BYTES) {
            if (f) fclose(f);
            fprintf(stderr, "aefstool: 错误: 无法从宿主取得密码学随机源\n");
            exit(AEF_EXIT_FAIL);
        }
        fclose(f);
    }
#endif
    /* 全零在 ADL 里语义为"空表项"，随机碰撞概率可忽略，但仍显式规避 */
    if (aid_is_zero(id)) id->b[0] = 0x01;
}

/* 确定性混合：同一 (根种子, 域, 序号, 链号) 永远得到同一 u64。
 * 说明：这不是密码学 KDF，只是"确定性可复现"的构建期标识派生。
 * 需要不可伪造身份时一律走 aid_random() 的 CSPRNG 通道。 */
static u64 aid_mix(const u8 root_seed[32], const char *domain,
                   u64 index, u32 lane)
{
    u8 buf[32 + 64 + 8 + 8 + 2];
    size_t dl = strlen(domain);
    size_t n;
    u32 hi, lo;

    if (dl > 64) dl = 64;
    memcpy(buf, root_seed, 32);
    memcpy(buf + 32, domain, dl);
    put_u64(buf, 32 + dl, index);
    put_u64(buf, 32 + dl + 8, (u64)lane);
    n = 32 + dl + 16;
    /* 两个半边必须都依赖 (index, lane)，否则不同 lane 的低位会重复。
     * 这里对同一段字节取两个不同长度的哈希，再各改一字节，保证互不相同。 */
    buf[n] = (u8)(lane + 1);
    hi = aef_xxh3_32(buf, n + 1);
    buf[n + 1] = (u8)(0xA5u ^ (u8)(index >> 8));
    lo = aef_xxh3_32(buf, n + 2);
    return ((u64)hi << 32) | (u64)lo;
}

void aid_derive(AethelId *id, const u8 root_seed[32], const char *domain, u64 index)
{
    /* 只写后 28 字节熵区；前 4 字节前缀由 aid_set_prefix 显式设定，
     * 默认全 0（即未落入任何前缀约定）。 */
    u32 lane;
    for (lane = 0; lane < 4; lane++) {
        u32 byte_off = AEF_ID_PREFIX_BYTES + lane * 7u;   /* 4*7 = 28 */
        u32 n = (lane == 3) ? 7u : 7u;
        u64 v = aid_mix(root_seed, domain, index, lane);
        u32 k;
        for (k = 0; k < n; k++) id->b[byte_off + k] = (u8)((v >> (8 * (k % 8))) & 0xFF);
    }
    if (aid_is_zero(id)) id->b[AETHEL_ID_SIZE - 1] = 0x01;
}

void aid_root_seed_from_u64(u8 root_seed[32], u64 seed)
{
    const char *domain = "aefstool/root-seed";
    u64 i;
    for (i = 0; i < 4; i++) {
        put_u64(root_seed, (size_t)i * 8,
                aid_mix(root_seed, domain, seed, (u32)(i * 0x9E3779B9u + 1u)));
    }
    if (!root_seed[0]) root_seed[0] = 1;
}

void aid_root_seed_random(u8 root_seed[32])
{
    AethelId t;
    aid_random(&t);
    memcpy(root_seed, t.b, 32);
}

void aid_to_hex(const AethelId *id, char out[AETHEL_ID_HEX_SIZE + 1])
{
    aef_hex_encode(id->b, AETHEL_ID_SIZE, out);
}

int aid_from_hex(AethelId *id, const char *hex)
{
    if (strlen(hex) != AETHEL_ID_HEX_SIZE) return 0;
    return aef_hex_decode(hex, id->b, AETHEL_ID_SIZE);
}

void aid_from_type_name(AethelId *id, const char *type_name)
{
    size_t n = strlen(type_name);
    aid_zero(id);
    if (n > AETHEL_ID_SIZE) n = AETHEL_ID_SIZE;
    memcpy(id->b, type_name, n);
}

void aid_type_name(const AethelId *id, char out[AETHEL_ID_SIZE + 1])
{
    size_t i, n = 0;
    for (i = 0; i < AETHEL_ID_SIZE; i++) {
        if (id->b[i] == 0) break;
        if (id->b[i] < 0x20 || id->b[i] > 0x7E) { out[0] = 0; return; }
        n++;
    }
    if (n == 0) { out[0] = 0; return; }
    /* 若其后仍非全零，说明不是纯类型形态 */
    for (i = n; i < AETHEL_ID_SIZE; i++) if (id->b[i]) { out[0] = 0; return; }
    memcpy(out, id->b, n);
    out[n] = 0;
}

void aid_to_short(const AethelId *id, char out[32])
{
    char hex[AETHEL_ID_HEX_SIZE + 1];
    aid_to_hex(id, hex);
    snprintf(out, 32, "%.8s\u2026%.4s", hex, hex + AETHEL_ID_HEX_SIZE - 4);
}
