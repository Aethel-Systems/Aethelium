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
/* xxh3.c -- XXH3-32（XXH3-64 的低 32 位截断）自实现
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
 * 校验和字段的处理方式（契约 P5 / D-66，两个方向都一致）：
 *   计算时把该 4 字节字段**置 0，然后对整段全部字节哈希**；
 *   读取校验时**先把该字段清零再算**，然后与读到的值比较。
 *   "等价于跳过它"的旧说法已随 D-66 作废：置 0 整段哈希与"把被覆盖的
 *   区间拼接起来再哈希"**不等价**（后者长度更短、结果不同），本文件只承认
 *   前一种口径。aef_block_checksum_field() 就是"置 0 后整段哈希"的实现。
 *   （本行注释仅更正口径描述，不改变任何行为。）
 *
 * 算法与常量取自 xxHash（https://github.com/Cyan4973/xxHash，BSD-2-Clause）
 * 的公开规范；本文件为独立重写。期望值向量见 tests/run_tests.sh 与
 * AEF_XXH3_VECTORS（由官方 xxhash 3.6.0 产出并固化）。
 */

#include "common/serial.h"
#include "common/xxh3.h"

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

u32 aef_xxh3_32(const void *data, size_t len)
{
    return (u32)(xxh3_64(data, len) & 0xFFFFFFFFull);
}

u64 aef_xxh3_64(const void *data, size_t len)
{
    return xxh3_64(data, len);
}

u32 aef_block_checksum_field(const u8 *block, size_t block_size, size_t field_off)
{
    u8 *tmp = (u8 *)aef_alloc(block_size);
    u32 sum;
    memcpy(tmp, block, block_size);
    memset(tmp + field_off, 0, 4);   /* 契约 P5：该字段按 0 参与哈希 */
    sum = aef_xxh3_32(tmp, block_size);
    free(tmp);
    return sum;
}


/* ================================================================== *
 * 期望值向量与自检
 *
 * 下表由官方 xxhash Python 模块 3.6.0 产出后**固化**在此处，
 * 不依赖运行期是否装了任何 python 库，因此 CI 不会飘。
 * 输入填充模式：buf[i] = (i*7+3) & 0xFF
 * 定义：XXH3-32(x) := (u32)XXH3-64(x)，XXH3-64 为规范无 seed 版本。
 * 同一张表另存为 tests/xxh3-vectors.txt（含产出方版本，供离线复算）。
 * ================================================================== */

/* 长度 0..513 的 XXH3-32 期望值，下标即长度 */
static const u32 AEF_XXH3_PLAIN[514] = {
    0x38D394C2u, 0x156DEFEDu, 0x3943B86Cu, 0x485B481Cu, 0x6C8B1ED3u, 0x0E3A4B37u, 0xF1EDD356u, 0x89127E2Eu,
    0x30471163u, 0x61D723A8u, 0x862555C7u, 0x41C7F311u, 0xE0CC3199u, 0xABA7F824u, 0x89371E9Au, 0xA98231C1u,
    0xF030B585u, 0x8E79B80Fu, 0x8D469E48u, 0xEE9E5CEBu, 0x0EA32E06u, 0x6FA6B9CBu, 0x796B95F3u, 0xEC0D488Eu,
    0xDB6C309Du, 0x8EB5E5A3u, 0x806D00BAu, 0x63C6D48Fu, 0x19EA4133u, 0xBDBF115Fu, 0x9D92A34Fu, 0x3D0674B3u,
    0xD6BA1A55u, 0xD21679C8u, 0x697CF82Bu, 0x6CA894D1u, 0x3F063AB7u, 0x485E6B8Bu, 0x597C6BC1u, 0x6C98E2FDu,
    0x955DB15Au, 0x8AAE9BF5u, 0x94355096u, 0x8BA408B5u, 0xE29736C3u, 0x104F74F2u, 0x4556591Bu, 0xDD1D220Du,
    0xE0659691u, 0xB802F2A8u, 0xD23AD810u, 0x69A1393Au, 0x2F2CCBA2u, 0xEE1596BFu, 0x05625800u, 0xFC16533Au,
    0xBAD41D43u, 0xF6B5CD12u, 0x2EC2C98Eu, 0xD2973422u, 0xB17CB03Au, 0x8DC7DC92u, 0x5ECB0034u, 0xD0EBF7E1u,
    0x9E4BE2C1u, 0x4D798646u, 0xDA1AC96Bu, 0x007CD423u, 0x6EDEA3F9u, 0xB681DB40u, 0x68876230u, 0x86D3DF4Eu,
    0xF0492D09u, 0x3C9B9944u, 0x77C1805Au, 0xAEB08D91u, 0x15633D3Au, 0xC211C868u, 0xC1E0953Eu, 0xB23A4A47u,
    0xADCA8275u, 0x23D2A8C4u, 0x5E43A37Bu, 0x0427E8E3u, 0x49962147u, 0xE84C8041u, 0x0A1C739Du, 0x899B11E8u,
    0x4AA1CFF1u, 0x7F7638BDu, 0x9738B9BDu, 0xAC569599u, 0xDBB105ADu, 0x22B59B88u, 0x7A03B61Cu, 0x4DFBDB63u,
    0xBC624743u, 0x1A8E7B7Cu, 0xC4F88379u, 0xA2D3E53Bu, 0xF0D78C9Fu, 0x65A1AF8Du, 0xB19E6FFBu, 0xC336FA62u,
    0x96171219u, 0xA208C641u, 0x9C658545u, 0x49714CC8u, 0xC77652AAu, 0xCC6FCDFEu, 0x146DDC09u, 0x2BB62F01u,
    0x4553F1DAu, 0x9F056A88u, 0x93CFD749u, 0xEE912FD1u, 0x7C39CEA3u, 0x8269E6CFu, 0x0FF1D37Eu, 0xEEDE760Eu,
    0x34969009u, 0xBE23A5BCu, 0x6766B6DCu, 0x138E8E9Au, 0x742A6710u, 0xEDDEC3BAu, 0x5FEFC6CDu, 0x1FD78D0Bu,
    0x650261BFu, 0x11C6ABC4u, 0x569EEEABu, 0x7C827DEAu, 0xCF520E9Fu, 0xAD8B7F2Bu, 0xBD7644B4u, 0x833A8215u,
    0x4EACCBE9u, 0x14875B90u, 0xB39C30C4u, 0xCDCA5BBAu, 0x60AFEBC8u, 0xD697C6CDu, 0x7F2F942Eu, 0x705AF3A7u,
    0x700BB932u, 0x1FF9E519u, 0xEC67B807u, 0x20E5C47Bu, 0xA52566B7u, 0x821D86B8u, 0xFCA7EEE2u, 0x9040B832u,
    0xD735041Bu, 0xF5A632C6u, 0xFEBCA7D6u, 0x1B8911D6u, 0x85FDC7DFu, 0x82A37166u, 0x8BB5D1EFu, 0x354EFBB8u,
    0xE694B883u, 0x55D99356u, 0xAFE42179u, 0xD763C3D0u, 0x1FAC62C5u, 0xDA584C30u, 0xC7DC9DA5u, 0xD3E6191Fu,
    0xBDBB7E59u, 0x4103A638u, 0x5589ACCBu, 0x380C0C06u, 0x93EDA206u, 0x77B00FECu, 0xE805DCECu, 0xCDD8D2CFu,
    0xAA34F767u, 0x98E37335u, 0x74556E54u, 0xA4D6CEE4u, 0xC924325Eu, 0x66EC6448u, 0x5710C06Bu, 0x8AA92B98u,
    0x0232BE20u, 0xB25EE18Eu, 0xB8BAF43Cu, 0x77D78107u, 0x430DD1C4u, 0x63F9E01Fu, 0xD92F3D4Bu, 0x49F50FC0u,
    0xBE15802Fu, 0x30E59BBEu, 0xC31DB186u, 0xFAADD23Eu, 0x0ADC0F64u, 0x83DC1EC1u, 0xAC1FF442u, 0xA28E26BCu,
    0x5327BF5Bu, 0x45E364A8u, 0x77DBCB07u, 0x94B09DA5u, 0xEDA069BAu, 0xD64C53D9u, 0x43FA97F7u, 0x3CB78519u,
    0x87C2B313u, 0xA8415784u, 0x6ACD5A63u, 0x944C22D7u, 0xC4CF45E6u, 0x10BF2D4Au, 0x75E57927u, 0x216A456Cu,
    0x0C1EE053u, 0x7F72483Cu, 0x6AB812C5u, 0x7CAB7BDEu, 0x6241ACBAu, 0xE5DB3689u, 0x6E826B3Fu, 0x50A716A4u,
    0xEEE897A0u, 0x1E91807Cu, 0x31EF1FAEu, 0xD01F5CEAu, 0xF873C303u, 0x209F404Du, 0x35D14A81u, 0x7FDAEEA6u,
    0x35FB4E1Bu, 0xC43D0A38u, 0xB4BE0BCDu, 0xB766A731u, 0xFC0A8515u, 0xFC5E79B1u, 0xA4CE01B3u, 0xC1F3CAFAu,
    0xB462A6CFu, 0x8874FE17u, 0x9F40BC71u, 0x78B0F50Eu, 0xAEBE8859u, 0x5255E74Du, 0x6C686E17u, 0x7EEF1D5Cu,
    0x7560A284u, 0xE217F750u, 0xF5D5621Bu, 0x5631C104u, 0xBCC3343Du, 0xC11D630Fu, 0xF4E0C3A8u, 0xA76E6C39u,
    0x6D79C0DAu, 0x95738EA6u, 0xC7DBB1BCu, 0x9971824Fu, 0x4EBBFA8Fu, 0x4DD580A6u, 0x76A63F6Bu, 0x03A1AA91u,
    0x04773D8Bu, 0xCE286743u, 0x6F28C92Cu, 0xFC90FFCDu, 0x1EEBE74Cu, 0xF5607F2Bu, 0x006F2F23u, 0x2C7E94D3u,
    0x6BC5ED3Cu, 0x67D7A79Au, 0x1BB40214u, 0x3E3A7C11u, 0x72AA7841u, 0x9D0218ADu, 0x2E01F804u, 0x08BBF7EAu,
    0xD82DFD25u, 0x0BB05B91u, 0x6BEAE461u, 0xDB977C41u, 0x78B40591u, 0xDCFE367Fu, 0xCB438796u, 0x815C4E4Au,
    0x7EA97407u, 0x2D6E525Cu, 0x425538F9u, 0x995ECD44u, 0x66A315C3u, 0x5027A518u, 0x845DAB63u, 0xA9952FCAu,
    0xF85C9F16u, 0x73B35D82u, 0xCA94EF04u, 0xCE487FCCu, 0xD62E0227u, 0xADC9059Fu, 0xAD3E6DD4u, 0xF53ED89Eu,
    0x34514058u, 0xBCD0BFFFu, 0xDE6BA0B7u, 0x26EFD562u, 0x0CA8559Eu, 0xA58C2099u, 0x3C7202F7u, 0xAD8498FCu,
    0x62852DE6u, 0x37C9F6DAu, 0xF8A673CFu, 0x2A682F4Bu, 0x33BD35B0u, 0xD8295CF5u, 0x39191B43u, 0x4D1F18D5u,
    0xB4A45D45u, 0xB915E28Au, 0x5A953DE5u, 0x7EDC3F5Du, 0x35A8BF60u, 0x505A8ED1u, 0x6C0AD73Cu, 0x39877F8Du,
    0x02676C1Bu, 0xD3306D42u, 0x581C782Du, 0x2AAC86D8u, 0x5B6F93CDu, 0x6C44208Fu, 0x884BED81u, 0xD0146876u,
    0x509B59F5u, 0x208040E7u, 0xB4363EADu, 0xF0AD35ADu, 0xECA2D7F9u, 0xC1CC02A9u, 0x5E72CFD3u, 0x2C0425EBu,
    0x013810F1u, 0xED60BCE8u, 0xDD414EE7u, 0x39668FE3u, 0x55510191u, 0xA39437AAu, 0xED0DCA4Bu, 0x73413448u,
    0x46AADC8Fu, 0x0A32B620u, 0x55A705E3u, 0x0099BFC2u, 0x117942B4u, 0x5B6E8838u, 0x4BC1C56Cu, 0x546575F5u,
    0x7FF4AC4Cu, 0xB12872E1u, 0x3771CE8Eu, 0x02C51394u, 0x3FCF595Du, 0x72CB438Fu, 0xFDB88E2Au, 0x7C678797u,
    0x7C1B604Fu, 0xE0745177u, 0x7FCB1787u, 0xCF50BB7Fu, 0xEC4EE9F7u, 0x4EABC005u, 0x76FAEE73u, 0xD008BAFCu,
    0xB6C95EF9u, 0x0F4AD6E3u, 0x436A0C4Cu, 0x14C973C9u, 0x176CA593u, 0x4149DE38u, 0x9439DD42u, 0x08C4FE4Eu,
    0x9B4BA83Bu, 0x4963D84Fu, 0xFC12B2A8u, 0xE954D804u, 0xBB4DC377u, 0x59ED2425u, 0xED4876CBu, 0x9ADDF864u,
    0xCD749D90u, 0xA2513703u, 0xB8B0A5F8u, 0x121DBC89u, 0x5C909BB1u, 0x1C3855EEu, 0x5C4CB5FFu, 0x29CBB222u,
    0xA9D00DFEu, 0xE6F38ACBu, 0x12D3C627u, 0x43A1FC2Bu, 0x8850CF0Au, 0xE0378CC8u, 0xA3D8DF10u, 0x9D684159u,
    0xCF3FAA0Eu, 0x992E009Fu, 0x1D3A08B6u, 0x96B39E4Cu, 0xCA57B1FFu, 0xAD0FD16Fu, 0xA73A6F67u, 0xA28B6970u,
    0xAFE9195Du, 0xCD7CC9B8u, 0x156000CEu, 0xE914DB94u, 0xE2D0F258u, 0x27D9FBC5u, 0xEE5B3A18u, 0xEE2A819Fu,
    0x6CB3E6B7u, 0xAD447484u, 0x8DDC5CDCu, 0xB534970Cu, 0x55F980E9u, 0xC348ABF4u, 0xCDFD7ABFu, 0x96B1E369u,
    0x8B1D8BCFu, 0x37899F92u, 0x0D14F26Du, 0xC0F87F5Eu, 0x7D531CB6u, 0xDE63C895u, 0xB6F416D2u, 0x8BEB1C11u,
    0x6DB1C2EFu, 0xF2BCB536u, 0x5290B41Du, 0xABC42FF4u, 0x1F8A474Au, 0x72C39BD9u, 0xDAA96CF6u, 0xBD7D3AEAu,
    0xB9EB6EAAu, 0x7AD6BB50u, 0xD84F1B28u, 0xF9166318u, 0xB9362617u, 0x03362499u, 0xB19201F0u, 0x9DA123A4u,
    0x4539A9FBu, 0x5A85861Eu, 0x29B85692u, 0x2590F761u, 0x5CD6353Bu, 0x4979A0ECu, 0x0036697Fu, 0xDB68EF0Cu,
    0x31E2D297u, 0x4BC8D04Bu, 0xB95A8DEAu, 0x4459D325u, 0x66FB9AA3u, 0xED29AEFAu, 0xE3AED45Cu, 0x6FF7876Du,
    0xB6723DE0u, 0x5C74DAD5u, 0x4456F4EDu, 0x7A598B25u, 0xA80EBC07u, 0x165ADE53u, 0x7AD26DD9u, 0xA529DC12u,
    0xA4E45FB9u, 0xC58FDBA4u, 0x45F6D880u, 0x744BBB83u, 0x1A2BE2F6u, 0xB6E4286Eu, 0xFEA73423u, 0x17773B03u,
    0x43701E07u, 0x25E93D7Au, 0x3D986B85u, 0x6CCC39F0u, 0x551AE515u, 0x9769F201u, 0xCBC3A639u, 0xF48B4C77u,
    0x7A5292CBu, 0x90C5C26Au, 0x98EE3E7Fu, 0xAB6ABC0Fu, 0x83CE226Au, 0x21156DE0u, 0x9F6AD159u, 0x880DCB22u,
    0x8BE16C61u, 0x633DDEB4u, 0xD4B4133Fu, 0xBC3353C0u, 0x3B8BD4A7u, 0xDC9D591Cu, 0xCE2A200Bu, 0x7AA72E1Bu,
    0xD9019D1Du, 0x8C0A4286u,
};

/* 更长输入的期望值 */
static const struct { size_t len; u32 v; } AEF_XXH3_EXTRA[] = {
    { 1024, 0x641C72B1u },
    { 4092, 0x30C40BCBu },
    { 8192, 0xFC5719BAu },
};

/* 官方公开向量（XXH3-64 全 64 位） */
static const struct { const char *name; const char *data; u64 v; } AEF_XXH3_OFFICIAL[] = {
    { "empty", "", 0x2D06800538D394C2ull },
    { "abc", "abc", 0x78AF5F94892F3950ull },
    { "nobody", "Nobody inspects the spammish repetition", 0x6CB00603B5CC47E9ull },
};

#define ADL_ZEROED_EXPECT        0xD7DE51AFu
#define ADL_CONCAT_EXPECT        0x5DE3D657u
#define PARTENTRY_ZEROED_EXPECT  0x92D71EA0u
#define BLOCKTAIL_ZEROED_EXPECT  0x68878783u


int aef_xxh3_selftest(char *err, size_t errlen)
{
    static u8 buf[8193];
    size_t i;

    for (i = 0; i < sizeof(buf); i++) buf[i] = (u8)((i * 7u + 3u) & 0xFFu);

    /* 1. 长度 0..513 每一个 */
    for (i = 0; i <= 513; i++) {
        u32 got = aef_xxh3_32(buf, i);
        if (got != AEF_XXH3_PLAIN[i]) {
            snprintf(err, errlen, "长度 %lu 不符：实算 0x%08X，期望 0x%08X",
                     (unsigned long)i, got, AEF_XXH3_PLAIN[i]);
            return 0;
        }
    }

    /* 2. 长输入 */
    for (i = 0; i < sizeof(AEF_XXH3_EXTRA) / sizeof(AEF_XXH3_EXTRA[0]); i++) {
        u32 got = aef_xxh3_32(buf, AEF_XXH3_EXTRA[i].len);
        if (got != AEF_XXH3_EXTRA[i].v) {
            snprintf(err, errlen, "长度 %lu 不符：实算 0x%08X，期望 0x%08X",
                     (unsigned long)AEF_XXH3_EXTRA[i].len, got, AEF_XXH3_EXTRA[i].v);
            return 0;
        }
    }

    /* 3. 官方公开向量（全 64 位，不只是低 32 位） */
    for (i = 0; i < sizeof(AEF_XXH3_OFFICIAL) / sizeof(AEF_XXH3_OFFICIAL[0]); i++) {
        u64 got = aef_xxh3_64(AEF_XXH3_OFFICIAL[i].data,
                              strlen(AEF_XXH3_OFFICIAL[i].data));
        if (got != AEF_XXH3_OFFICIAL[i].v) {
            snprintf(err, errlen, "官方向量 %s 不符：实算 0x%016llX，期望 0x%016llX",
                     AEF_XXH3_OFFICIAL[i].name, (unsigned long long)got,
                     (unsigned long long)AEF_XXH3_OFFICIAL[i].v);
            return 0;
        }
    }

    /* 4. ADL Header 形态：整块 512 字节、校验和字段（0x58..0x5C）按 0 参与哈希。
     *    这是本工具与 LAYOUT.md 冻结的口径；它**不等于**把两段区间拼接后
     *    哈希（拼接长度 508，结果是另一个值），因此这里同时断言两种形态，
     *    避免任何一方实现错了却看不出来。 */
    {
        u8 block[512];
        u8 joined[508];
        u32 got;
        memcpy(block, buf, 512);
        memset(block + 0x58, 0, 4);
        got = aef_xxh3_32(block, 512);
        if (got != ADL_ZEROED_EXPECT) {
            snprintf(err, errlen,
                     "ADL 头部形态（字段置 0 后整块哈希）不符：实算 0x%08X，期望 0x%08X",
                     got, ADL_ZEROED_EXPECT);
            return 0;
        }
        memcpy(joined, buf, 0x58);
        memcpy(joined + 0x58, buf + 0x5C, 0x200 - 0x5C);
        if (aef_xxh3_32(joined, 508) != ADL_CONCAT_EXPECT) {
            snprintf(err, errlen, "区间拼接形态不符：期望 0x%08X", ADL_CONCAT_EXPECT);
            return 0;
        }
        if (got == ADL_CONCAT_EXPECT) {
            snprintf(err, errlen,
                     "ADL 头部形态与区间拼接形态结果相同（0x%08X）：长度或清零范围实现错了",
                     got);
            return 0;
        }
    }

    /* 5. 分区表项形态（1120 字节，校验和字段 0x45C..0x460 按 0 参与哈希） */
    {
        u8 *rec = (u8 *)aef_alloc(1120);
        u32 got;
        for (i = 0; i < 1120; i++) rec[i] = (u8)((i * 7u + 3u) & 0xFFu);
        memset(rec + 0x45C, 0, 4);
        got = aef_xxh3_32(rec, 1120);
        free(rec);
        if (got != PARTENTRY_ZEROED_EXPECT) {
            snprintf(err, errlen, "分区表项形态不符：实算 0x%08X，期望 0x%08X",
                     got, PARTENTRY_ZEROED_EXPECT);
            return 0;
        }
    }

    /* 6. 块尾形态（4096 字节块，末尾 4 字节按 0 参与哈希） */
    {
        u8 *b = (u8 *)aef_alloc(4096);
        u32 got;
        for (i = 0; i < 4096; i++) b[i] = (u8)((i * 7u + 3u) & 0xFFu);
        memset(b + 4092, 0, 4);
        got = aef_xxh3_32(b, 4096);
        free(b);
        if (got != BLOCKTAIL_ZEROED_EXPECT) {
            snprintf(err, errlen, "块尾形态不符：实算 0x%08X，期望 0x%08X",
                     got, BLOCKTAIL_ZEROED_EXPECT);
            return 0;
        }
    }

    /* 7. 恒定返回 0 的退化实现必须在这里被拦下 */
    if (aef_xxh3_32(buf, 100) == 0 || aef_xxh3_32(buf, 4096) == 0) {
        snprintf(err, errlen, "XXH3 对非空输入返回 0；实现已退化");
        return 0;
    }
    return 1;
}
