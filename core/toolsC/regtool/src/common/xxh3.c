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
/* xxh3.c -- XXH3-32（XXH3-64 的低 32 位截断）实现
 *
 * 出处：本文件是 Aethelium 兄弟工具 aefstool 的 src/common/xxh3.c 的**逐字节副本**
 * （该实现已对官方 xxhash 3.6.0 的 0..513 全长度向量 + 1024/4092/8192 固化值逐条
 * 比对通过）。本工具另有一份独立的运行期交叉验证，见 tests/run_tests.sh 的
 * `xxh3-vectors` 用例：对每个长度用官方 python xxhash 现算现比（D-67 要求的
 * "对官方向量逐长度一致"证明）。改动仅限于：头文件名、三个入口的命名、
 * 以及 block/checksum 辅助函数改为调用方提供 scratch（不向宿主申请内存）。
 *
 * 裁定（所有者，AEFS-LAYOUT.md P5 注释）：
 *     XXH3-32(x) := (u32)XXH3-64(x)
 * 其中 XXH3-64 必须是**规范 XXH3-64**（无 seed；secret = 默认 kSecret）。
 *
 * 本文件是 xxHash 规范 XXH3-64 的独立 C11 重写，语义与
 * xxHash v0.8.2 的 XXH3_64bits(input, length) 逐位等价：
 *   - 累加器初值 = XXH3_INIT_ACC（8 个固定常量，不是 secret 派生）
 *   - 短路径 0..16：XXH3_len_0to16_64b 的 1to3 / 4to8 / 9to16 三条
 *   - 中路径 17..128：XXH3_len_17to128_64b（secret 步进 32*i）
 *   - 中路径 129..240：XXH3_len_129to240_64b（MIDSIZE_STARTOFFSET=3,
 *     MIDSIZE_LASTOFFSET=17，先 avalanche 前半再合并后半）
 *   - 长路径 >240：hashLong_internal_loop（每 1024 字节一个 block、
 *     每 block 16 条 stripe 后 scramble）+ 末条带 + mergeAccs
 *
 * 校验和字段的处理方式（契约 P5，两个方向都一致）：
 *   计算时把该 4 字节字段**按 0 参与哈希**（等价于跳过它）；
 *   读取校验时**先把该字段清零再算**，然后与读到的值比较。
 *   aef_block_checksum_field() 就是这个"清零后整段哈希"的实现。
 *
 * 算法与常量取自 xxHash（https://github.com/Cyan4973/xxHash，BSD-2-Clause）
 * 的公开规范；本文件为独立重写。期望值向量见 tests/run_tests.sh 与
 * AEF_XXH3_VECTORS（由官方 xxhash 3.6.0 产出并固化）。
 */

#include "common/rgxxh3.h"

#define XXH_PRIME32_1 0x9E3779B1u
#define XXH_PRIME32_2 0x85EBCA77u
#define XXH_PRIME32_3 0xC2B2AE3Du

#define XXH_PRIME64_1 0x9E3779B185EBCA87ull
#define XXH_PRIME64_2 0xC2B2AE3D27D4EB4Full
#define XXH_PRIME64_3 0x165667B19E3779F9ull
#define XXH_PRIME64_4 0x85EBCA77C2B2AE63ull
#define XXH_PRIME64_5 0x27D4EB2F165667C5ull

#define XXH_PRIME_MX1 0x165667919E3779F9ull
#define XXH_PRIME_MX2 0x9FB21C651E98DF25ull

#define XXH3_SECRET_SIZE_MIN 136u
#define XXH3_SECRET_DEFAULT_SIZE 192u
#define XXH3_SECRET_CONSUME_RATE 8u
#define XXH_STRIPE_LEN 64u
#define XXH_ACC_NB 8u
#define XXH3_MIDSIZE_MAX 240u
#define XXH3_MIDSIZE_STARTOFFSET 3u
#define XXH3_MIDSIZE_LASTOFFSET 17u
#define XXH_SECRET_LASTACC_START 7u
#define XXH_SECRET_MERGEACCS_START 11u

/* 规范累加器初值（XXH3_INIT_ACC），与 secret 无关 */
static const u64 XXH3_INIT_ACC[8] = {
    XXH_PRIME32_3, XXH_PRIME64_1, XXH_PRIME64_2, XXH_PRIME64_3,
    XXH_PRIME64_4, XXH_PRIME32_2, XXH_PRIME64_5, XXH_PRIME32_1
};

static const u8 XXH3_SECRET_DEFAULT[XXH3_SECRET_DEFAULT_SIZE] = {
    0xB8, 0xFE, 0x6C, 0x39, 0x23, 0xA4, 0x4B, 0xBE, 0x7C, 0x01, 0x81, 0x2C,
    0xF7, 0x21, 0xAD, 0x1C, 0xDE, 0xD4, 0x6D, 0xE9, 0x83, 0x90, 0x97, 0xDB,
    0x72, 0x40, 0xA4, 0xA4, 0xB7, 0xB3, 0x67, 0x1F, 0xCB, 0x79, 0xE6, 0x4E,
    0xCC, 0xC0, 0xE5, 0x78, 0x82, 0x5A, 0xD0, 0x7D, 0xCC, 0xFF, 0x72, 0x21,
    0xB8, 0x08, 0x46, 0x74, 0xF7, 0x43, 0x24, 0x8E, 0xE0, 0x35, 0x90, 0xE6,
    0x81, 0x3A, 0x26, 0x4C, 0x3C, 0x28, 0x52, 0xBB, 0x91, 0xC3, 0x00, 0xCB,
    0x88, 0xD0, 0x65, 0x8B, 0x1B, 0x53, 0x2E, 0xA3, 0x71, 0x64, 0x48, 0x97,
    0xA2, 0x0D, 0xF9, 0x4E, 0x38, 0x19, 0xEF, 0x46, 0xA9, 0xDE, 0xAC, 0xD8,
    0xA8, 0xFA, 0x76, 0x3F, 0xE3, 0x9C, 0x34, 0x3F, 0xF9, 0xDC, 0xBB, 0xC7,
    0xC7, 0x0B, 0x4F, 0x1D, 0x8A, 0x51, 0xE0, 0x4B, 0xCD, 0xB4, 0x59, 0x31,
    0xC8, 0x9F, 0x7E, 0xC9, 0xD9, 0x78, 0x73, 0x64, 0xEA, 0xC5, 0xAC, 0x83,
    0x34, 0xD3, 0xEB, 0xC3, 0xC5, 0x81, 0xA0, 0xFF, 0xFA, 0x13, 0x63, 0xEB,
    0x17, 0x0D, 0xDD, 0x51, 0xB7, 0xF0, 0xDA, 0x49, 0xD3, 0x16, 0x55, 0x26,
    0x29, 0xD4, 0x68, 0x9E, 0x2B, 0x16, 0xBE, 0x58, 0x7D, 0x47, 0xA1, 0xFC,
    0x8F, 0xF8, 0xB8, 0xD1, 0x7A, 0xD0, 0x31, 0xCE, 0x45, 0xCB, 0x3A, 0x8F,
    0x95, 0x16, 0x04, 0x28, 0xAF, 0xD7, 0xFB, 0xCA, 0xBB, 0x4B, 0x40, 0x7E,
};


/* ---------------------------------------------------------------- *
 * 基础位运算与读取
 * ---------------------------------------------------------------- */

static inline u64 rotl64(u64 x, int r)
{
    return r == 0 ? x : ((x << r) | (x >> (64 - r)));
}

static inline u64 xorshift64(u64 x, int s) { return x ^ (x >> s); }

static inline u64 swap64(u64 x)
{
    return ((x << 56) & 0xFF00000000000000ull) |
           ((x << 40) & 0x00FF000000000000ull) |
           ((x << 24) & 0x0000FF0000000000ull) |
           ((x <<  8) & 0x000000FF00000000ull) |
           ((x >>  8) & 0x00000000FF000000ull) |
           ((x >> 24) & 0x0000000000FF0000ull) |
           ((x >> 40) & 0x000000000000FF00ull) |
           ((x >> 56) & 0x00000000000000FFull);
}

static inline u64 read64le(const u8 *p)
{
    return (u64)p[0] | ((u64)p[1] << 8) | ((u64)p[2] << 16) | ((u64)p[3] << 24) |
           ((u64)p[4] << 32) | ((u64)p[5] << 40) | ((u64)p[6] << 48) | ((u64)p[7] << 56);
}

static inline u32 read32le(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

/* 128 位乘法：返回高 64 位与低 64 位的异或。用 32 位分片实现，保持纯 C11。 */
static inline u64 mul128_fold64(u64 a, u64 b)
{
    u64 a_lo = a & 0xFFFFFFFFull, a_hi = a >> 32;
    u64 b_lo = b & 0xFFFFFFFFull, b_hi = b >> 32;
    u64 ll = a_lo * b_lo;
    u64 lh = a_lo * b_hi;
    u64 hl = a_hi * b_lo;
    u64 hh = a_hi * b_hi;
    u64 cross = (ll >> 32) + (lh & 0xFFFFFFFFull) + (hl & 0xFFFFFFFFull);
    u64 lo = (ll & 0xFFFFFFFFull) | (cross << 32);
    u64 hi = hh + (lh >> 32) + (hl >> 32) + (cross >> 32);
    return lo ^ hi;
}

/* ---------------------------------------------------------------- *
 * 两个 avalanche
 * ---------------------------------------------------------------- */

static inline u64 xxh64_avalanche(u64 h)
{
    h ^= h >> 33;
    h *= XXH_PRIME64_2;
    h ^= h >> 29;
    h *= XXH_PRIME64_3;
    h ^= h >> 32;
    return h;
}

static inline u64 xxh3_avalanche(u64 h)
{
    h = xorshift64(h, 37);
    h *= XXH_PRIME_MX1;
    h = xorshift64(h, 32);
    return h;
}

static inline u64 xxh3_rrmxmx(u64 h, u64 len)
{
    h ^= rotl64(h, 49) ^ rotl64(h, 24);
    h *= XXH_PRIME_MX2;
    h ^= (h >> 35) + len;
    h *= XXH_PRIME_MX2;
    h ^= h >> 28;
    return h;
}

/* ---------------------------------------------------------------- *
 * 短路径（0..16）
 * ---------------------------------------------------------------- */

static u64 xxh3_len_1to3(const u8 *input, size_t len, const u8 *secret)
{
    u8 c1 = input[0];
    u8 c2 = input[len >> 1];
    u8 c3 = input[len - 1];
    u32 combined = ((u32)c1 << 16) | ((u32)c2 << 24) |
                   ((u32)c3 << 0) | ((u32)len << 8);
    u64 bitflip = (u64)(read32le(secret) ^ read32le(secret + 4));
    u64 keyed = (u64)combined ^ bitflip;
    return xxh64_avalanche(keyed);
}

static u64 xxh3_len_4to8(const u8 *input, size_t len, const u8 *secret)
{
    u32 input1 = read32le(input);
    u32 input2 = read32le(input + len - 4);
    u64 bitflip = read64le(secret + 8) ^ read64le(secret + 16);
    u64 input64 = (u64)input2 + ((u64)input1 << 32);
    u64 keyed = input64 ^ bitflip;
    return xxh3_rrmxmx(keyed, (u64)len);
}

static u64 xxh3_len_9to16(const u8 *input, size_t len, const u8 *secret)
{
    u64 bitflip1 = read64le(secret + 24) ^ read64le(secret + 32);
    u64 bitflip2 = read64le(secret + 40) ^ read64le(secret + 48);
    u64 input_lo = read64le(input) ^ bitflip1;
    u64 input_hi = read64le(input + len - 8) ^ bitflip2;
    u64 acc = (u64)len + swap64(input_lo) + input_hi + mul128_fold64(input_lo, input_hi);
    return xxh3_avalanche(acc);
}

static u64 xxh3_len_0to16(const u8 *input, size_t len, const u8 *secret)
{
    if (len > 8) return xxh3_len_9to16(input, len, secret);
    if (len >= 4) return xxh3_len_4to8(input, len, secret);
    if (len) return xxh3_len_1to3(input, len, secret);
    return xxh64_avalanche(read64le(secret + 56) ^ read64le(secret + 64));
}

/* ---------------------------------------------------------------- *
 * 中路径（17..240）
 * ---------------------------------------------------------------- */

static inline u64 xxh3_mix16b(const u8 *input, const u8 *secret)
{
    u64 input_lo = read64le(input);
    u64 input_hi = read64le(input + 8);
    return mul128_fold64(input_lo ^ read64le(secret), input_hi ^ read64le(secret + 8));
}

static u64 xxh3_len_17to128(const u8 *input, size_t len, const u8 *secret)
{
    u64 acc = (u64)len * XXH_PRIME64_1;
    if (len > 32) {
        if (len > 64) {
            if (len > 96) {
                acc += xxh3_mix16b(input + 48, secret + 96);
                acc += xxh3_mix16b(input + len - 64, secret + 112);
            }
            acc += xxh3_mix16b(input + 32, secret + 64);
            acc += xxh3_mix16b(input + len - 48, secret + 80);
        }
        acc += xxh3_mix16b(input + 16, secret + 32);
        acc += xxh3_mix16b(input + len - 32, secret + 48);
    }
    acc += xxh3_mix16b(input + 0, secret + 0);
    acc += xxh3_mix16b(input + len - 16, secret + 16);
    return xxh3_avalanche(acc);
}

static u64 xxh3_len_129to240(const u8 *input, size_t len, const u8 *secret)
{
    u64 acc = (u64)len * XXH_PRIME64_1;
    u64 acc_end;
    unsigned int nb_rounds = (unsigned int)(len / 16);
    unsigned int i;

    for (i = 0; i < 8; i++) {
        acc += xxh3_mix16b(input + 16 * i, secret + 16 * i);
    }
    acc_end = xxh3_mix16b(input + len - 16,
                          secret + XXH3_SECRET_SIZE_MIN - XXH3_MIDSIZE_LASTOFFSET);
    acc = xxh3_avalanche(acc);
    for (i = 8; i < nb_rounds; i++) {
        acc_end += xxh3_mix16b(input + 16 * i,
                               secret + 16 * (i - 8) + XXH3_MIDSIZE_STARTOFFSET);
    }
    return xxh3_avalanche(acc + acc_end);
}

/* ---------------------------------------------------------------- *
 * 长路径（> 240）
 * ---------------------------------------------------------------- */

static void xxh3_scalar_round(u64 *acc, const u8 *input, const u8 *secret, size_t lane)
{
    u64 data_val = read64le(input + lane * 8);
    u64 data_key = data_val ^ read64le(secret + lane * 8);
    acc[lane ^ 1] += data_val;                                  /* 相邻通道交换 */
    acc[lane] += (data_key & 0xFFFFFFFFull) * (data_key >> 32);
}

static void xxh3_accumulate_512(u64 *acc, const u8 *input, const u8 *secret)
{
    size_t i;
    for (i = 0; i < XXH_ACC_NB; i++) xxh3_scalar_round(acc, input, secret, i);
}

static void xxh3_accumulate(u64 *acc, const u8 *input, const u8 *secret, size_t nb_stripes)
{
    size_t n;
    for (n = 0; n < nb_stripes; n++) {
        xxh3_accumulate_512(acc, input + n * XXH_STRIPE_LEN, secret + n * XXH3_SECRET_CONSUME_RATE);
    }
}

static void xxh3_scramble_acc(u64 *acc, const u8 *secret)
{
    size_t i;
    for (i = 0; i < XXH_ACC_NB; i++) {
        u64 key64 = read64le(secret + 8 * i);
        u64 acc64 = acc[i];
        acc64 = xorshift64(acc64, 47);
        acc64 ^= key64;
        acc64 *= XXH_PRIME32_1;
        acc[i] = acc64;
    }
}

static u64 xxh3_mix2accs(const u64 *acc, const u8 *secret)
{
    return mul128_fold64(acc[0] ^ read64le(secret), acc[1] ^ read64le(secret + 8));
}

static u64 xxh3_merge_accs(const u64 *acc, const u8 *secret, u64 start)
{
    u64 result64 = start;
    size_t i;
    for (i = 0; i < 4; i++) {
        result64 += xxh3_mix2accs(acc + 2 * i, secret + 16 * i);
    }
    return xxh3_avalanche(result64);
}

static u64 xxh3_hash_long(const u8 *input, size_t len, const u8 *secret, size_t secret_size)
{
    u64 acc[8];
    size_t const nb_stripes_per_block = (secret_size - XXH_STRIPE_LEN) / XXH3_SECRET_CONSUME_RATE;
    size_t const block_len = XXH_STRIPE_LEN * nb_stripes_per_block;
    size_t const nb_blocks = (len - 1) / block_len;
    size_t n;

    memcpy(acc, XXH3_INIT_ACC, sizeof(acc));

    for (n = 0; n < nb_blocks; n++) {
        xxh3_accumulate(acc, input + n * block_len, secret, nb_stripes_per_block);
        xxh3_scramble_acc(acc, secret + secret_size - XXH_STRIPE_LEN);
    }
    {
        size_t const nb_stripes = ((len - 1) - (block_len * nb_blocks)) / XXH_STRIPE_LEN;
        xxh3_accumulate(acc, input + nb_blocks * block_len, secret, nb_stripes);
        /* 最后一条 stripe 用 secret 尾部的错位起点（不与累加器/扰乱器对齐） */
        xxh3_accumulate_512(acc, input + len - XXH_STRIPE_LEN,
                            secret + secret_size - XXH_STRIPE_LEN - XXH_SECRET_LASTACC_START);
    }
    return xxh3_merge_accs(acc, secret + XXH_SECRET_MERGEACCS_START,
                           (u64)len * XXH_PRIME64_1);
}

/* ---------------------------------------------------------------- *
 * 入口
 * ---------------------------------------------------------------- */

static u64 xxh3_64(const void *data, size_t len)
{
    const u8 *p = (const u8 *)data;
    const u8 *secret = XXH3_SECRET_DEFAULT;

    if (len <= 16)  return xxh3_len_0to16(p, len, secret);
    if (len <= 128) return xxh3_len_17to128(p, len, secret);
    if (len <= XXH3_MIDSIZE_MAX) return xxh3_len_129to240(p, len, secret);
    return xxh3_hash_long(p, len, secret, XXH3_SECRET_DEFAULT_SIZE);
}

u32 rgXxh332(const void *data, size_t len)
{
    return (u32)(xxh3_64(data, len) & 0xFFFFFFFFull);
}

u64 rgXxh364(const void *data, size_t len)
{
    return xxh3_64(data, len);
}

/* 校验字段按 0 参与哈希（D-66 / AEFS-LAYOUT.md P5 的统一口径）：
 * 调用方提供 scratch（至少 block_size 字节），本函数不向宿主申请内存。 */
u32 rgBlockChecksumField(const u8 *block, size_t block_size, size_t field_off,
                         u8 *scratch)
{
    u32 sum;
    memcpy(scratch, block, block_size);
    memset(scratch + field_off, 0, 4);
    sum = rgXxh332(scratch, block_size);
    return sum;
}
