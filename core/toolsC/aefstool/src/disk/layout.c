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
#include "disk/layout.h"
#include "disk/blockio.h"
#include "common/serial.h"

#include <stdio.h>
#include <string.h>

/* 尾部 = 备份 Aethel 分区表（T 个扇区）+ 备份 ADL 头（1 个扇区）
 * T 由 ADL_ENTRY_COUNT x ADL_ENTRY_SIZE 算出，见 aefs_layout.h。 */
#define ADL_TAIL ((u64)ADL_TABLE_SECTORS + 1ull)

int geom_from_image_ex(u64 image_bytes, u64 min_esp_sectors, DiskGeom *g,
                       char *err, size_t errlen)
{
    u64 image_sectors = image_bytes / AEFS_SECTOR_SIZE;
    u64 m;
    u64 fixed_after_m;
    u64 min_logical;

    memset(g, 0, sizeof(*g));
    if (min_esp_sectors == 0) min_esp_sectors = ADL_DEFAULT_ESP_SECTORS;
    if (min_esp_sectors < ADL_MIN_ESP_SECTORS) min_esp_sectors = ADL_MIN_ESP_SECTORS;
    min_logical = 66ull + min_esp_sectors;

    if (image_sectors < min_logical + 2u * ADL_TAIL_SECTORS + AEFS_FIXED_META_BLOCKS) {
        u64 need = (min_logical + 2u * ADL_TAIL_SECTORS + AEFS_FIXED_META_BLOCKS)
                   * AEFS_SECTOR_SIZE;
        snprintf(err, errlen,
                 "镜像太小：%llu 扇区（%llu 字节）。配置 A + ESP 下限 %llu MB 需要至少 "
                 "%llu 字节（%llu MB）；用 \"aefstool info --minimal\" 看完整推导",
                 (unsigned long long)image_sectors, (unsigned long long)image_bytes,
                 (unsigned long long)(min_esp_sectors * AEFS_SECTOR_SIZE / (1024 * 1024)),
                 (unsigned long long)need,
                 (unsigned long long)(need / (1024 * 1024)));
        return 0;
    }

    g->image_bytes = image_bytes;
    g->image_sectors = image_sectors;
    g->last_lba = image_sectors - 1;

    /* M 之后固定占用：M+1 头部(1) + 主表(ADL_TABLE_SECTORS) + 池 + 尾巴(ADL_TAIL) */
    fixed_after_m = 1u + (u64)ADL_TABLE_SECTORS;

    /* 逻辑终点取"刚好装得下 GPT + ESP 最小值"的位置：
     * M 越小，留给池的物理空间越大，所以这就是唯一的最优解。
     * 但必须让池首落在 4KB 边界上（池内块按 4KB 寻址）：
     *   池首 = M + 2 + T，T=280 是 8 的倍数 => 需要 M ≡ 6 (mod 8)。
     * 这一步是确定性的，同一个镜像尺寸永远得到同一个 M。 */
    m = min_logical;
    while ((m % AEFS_SECTORS_PER_BLOCK) !=
           ((AEFS_SECTORS_PER_BLOCK - (ADL_POOL_FROM_M % AEFS_SECTORS_PER_BLOCK))
            % AEFS_SECTORS_PER_BLOCK)) {
        m++;
    }

    if (m + fixed_after_m >= image_sectors) {
        snprintf(err, errlen, "镜像太小：无法在 %llu 扇区内容纳配置 A 的固定结构",
                 (unsigned long long)image_sectors);
        return 0;
    }
    {
        u64 pool_first = m + ADL_POOL_FROM_M;
        u64 min_pool_sectors = AEFS_FIXED_META_BLOCKS * AEFS_SECTORS_PER_BLOCK;
        /* 池可用扇区上界（不含） */
        u64 usable_end = image_sectors - ADL_TAIL;
        if (pool_first + min_pool_sectors > usable_end) {
            snprintf(err, errlen,
                     "镜像太小：M=%llu 时池体只有 %llu 扇区，需要至少 %llu 扇区（%llu 块）",
                     (unsigned long long)m,
                     (unsigned long long)(usable_end > pool_first ? usable_end - pool_first : 0),
                     (unsigned long long)min_pool_sectors,
                     (unsigned long long)AEFS_FIXED_META_BLOCKS);
            return 0;
        }
    }

    g->m = m;
    g->esp_first = ADL_ESP_FIRST_LBA;
    g->esp_last = m - ADL_BACKUP_GPT_TABLE_FROM_M - 1;   /* M - 33 */
    if (g->esp_last < g->esp_first) {
        snprintf(err, errlen, "镜像太小：ESP 区间为空（M=%llu）", (unsigned long long)m);
        return 0;
    }
    g->esp_sectors = g->esp_last - g->esp_first + 1;

    g->primary_gpt_lba = ADL_PRIMARY_GPT_LBA;
    g->backup_gpt_table = m - ADL_BACKUP_GPT_TABLE_FROM_M;   /* M - 32 */
    g->backup_gpt_header = m;

    g->adl_primary_header = m + ADL_PRIMARY_HEADER_FROM_M;            /* M + 1 */
    g->adl_primary_table = m + ADL_PRIMARY_TABLE_FROM_M;             /* M + 2 */
    g->adl_table_sectors = ADL_TABLE_SECTORS;                        /* 280 */
    g->pool_first_lba = m + ADL_POOL_FROM_M;                         /* M + 282 */
    g->pool_last_lba = g->last_lba - ADL_TAIL;                       /* Last - 281 */
    g->adl_backup_table = g->last_lba - (u64)ADL_TABLE_SECTORS;      /* Last - 280 */
    g->adl_backup_header = g->last_lba;
    g->pool_sectors = g->pool_last_lba - g->pool_first_lba + 1;

    /* 池块几何 */
    g->pool_blocks = g->pool_sectors / AEFS_SECTORS_PER_BLOCK;
    /* 池至少要能容纳 段0/段1（元数据）+ 至少 1 个日志段，与 pool_initialize 的
     * 要求一致；否则建得出来却用不了。 */
    if (g->pool_blocks < (AEFS_LOG_SEGMENT_FIRST_INDEX + 1) * AEFS_BLOCKS_PER_SEGMENT) {
        snprintf(err, errlen,
                 "池体只有 %llu 块，不足 %llu 个段（%llu 块）",
                 (unsigned long long)g->pool_blocks,
                 (unsigned long long)(AEFS_LOG_SEGMENT_FIRST_INDEX + 1),
                 (unsigned long long)((AEFS_LOG_SEGMENT_FIRST_INDEX + 1) * AEFS_BLOCKS_PER_SEGMENT));
        return 0;
    }
    g->segment_count = g->pool_blocks / AEFS_BLOCKS_PER_SEGMENT;
    /* 日志段 = 段总数 - 池级元数据段（第一个段的前 128 块为固定元数据）。
     * 其余全部作为数据堆的两类用途：日志段区 + 数据堆区。 */
    g->log_segments = g->segment_count - 1;
    if (g->log_segments < 1) g->log_segments = 1;
    g->log_blocks = g->log_segments * AEFS_BLOCKS_PER_SEGMENT;
    g->data_first_block = AEFS_LOG_FIRST_BLOCK + g->log_blocks;
    g->data_blocks = (g->pool_blocks > g->data_first_block)
                     ? (g->pool_blocks - g->data_first_block) : 0;
    return 1;
}

int geom_from_image(u64 image_bytes, DiskGeom *g, char *err, size_t errlen)
{
    return geom_from_image_ex(image_bytes, 0, g, err, errlen);
}

u64 geom_min_image_bytes_for_esp(u64 min_esp_sectors, char *derivation, size_t dlen)
{
    /* 由布局推导：从"理论下界"起向上找第一个能构成合法几何的尺寸。
     * min_esp_sectors=0 时取 FAT32 硬下限（34 MiB）。 */
    u64 lo, hi;
    u64 n;
    DiskGeom g;
    char e2[256];

    if (min_esp_sectors == 0) min_esp_sectors = ADL_MIN_ESP_SECTORS;
    if (min_esp_sectors < ADL_MIN_ESP_SECTORS) min_esp_sectors = ADL_MIN_ESP_SECTORS;
    lo = 66ull + min_esp_sectors + 2u * ADL_TAIL + AEFS_FIXED_META_BLOCKS;
    hi = lo + (1u << 22);   /* 搜索上界：足够宽裕 */

    /* 从"理论下界"开始向上找第一个能构成合法几何的尺寸 */
    for (n = lo; n <= hi; n++) {
        if (geom_from_image_ex(n * AEFS_SECTOR_SIZE, min_esp_sectors, &g,
                               e2, sizeof(e2))) {
            if (derivation && dlen) {
                snprintf(derivation, dlen,
                         "保护性MBR 1 + 主GPT头 1 + 主GPT表 %u + ESP %llu 扇区"
                         "（FAT32 硬下限 %llu MB） + 备份GPT表 %u + 备份GPT头 1"
                         " + 主ADL头 1 + 主Aethel表 %llu"
                         " + 池(%llu 块 >= %llu 块) + 备份Aethel表 %llu + 备份ADL头 1"
                         "；逻辑终点 M=%llu、ESP=%llu 扇区、池=%llu 扇区、池首LBA=%llu"
                         "（M 已向上取到使池首 4KB 对齐）",
                         ADL_GPT_TABLE_SECTORS,
                         (unsigned long long)g.esp_sectors,
                         (unsigned long long)ADL_MIN_ESP_MB,
                         ADL_GPT_TABLE_SECTORS,
                         (unsigned long long)ADL_TABLE_SECTORS,
                         (unsigned long long)g.pool_blocks,
                         (unsigned long long)AEFS_FIXED_META_BLOCKS,
                         (unsigned long long)ADL_TABLE_SECTORS,
                         (unsigned long long)g.m,
                         (unsigned long long)g.esp_sectors,
                         (unsigned long long)g.pool_sectors,
                         (unsigned long long)g.pool_first_lba);
            }
            return n * AEFS_SECTOR_SIZE;
        }
    }
    if (derivation && dlen) snprintf(derivation, dlen, "（推导失败：搜索空间内无合法几何）");
    return 0;
}

u64 geom_min_image_bytes(char *derivation, size_t dlen)
{
    return geom_min_image_bytes_for_esp(0, derivation, dlen);
}

int geom_from_m(u64 image_bytes, u64 m, DiskGeom *g, char *err, size_t errlen)
{
    u64 image_sectors = image_bytes / AEFS_SECTOR_SIZE;
    u64 T = ADL_TABLE_SECTORS;

    memset(g, 0, sizeof(*g));
    if (m < 66ull + (u64)ADL_MIN_ESP_SECTORS) {
        snprintf(err, errlen, "逻辑终点 M=%llu 小于下限（GPT 66 扇区 + ESP 下限 %llu 扇区）",
                 (unsigned long long)m, (unsigned long long)ADL_MIN_ESP_SECTORS);
        return 0;
    }
    if (m + 1 + T + ADL_TAIL > image_sectors) {
        snprintf(err, errlen,
                 "逻辑终点 M=%llu 使固定结构越出镜像（%llu 扇区）",
                 (unsigned long long)m, (unsigned long long)image_sectors);
        return 0;
    }
    g->image_bytes = image_bytes;
    g->image_sectors = image_sectors;
    g->last_lba = image_sectors - 1;
    g->m = m;
    g->esp_first = ADL_ESP_FIRST_LBA;
    g->esp_last = m - ADL_BACKUP_GPT_TABLE_FROM_M - 1;
    if (g->esp_last < g->esp_first) {
        snprintf(err, errlen, "M=%llu 使 ESP 区间为空", (unsigned long long)m);
        return 0;
    }
    g->esp_sectors = g->esp_last - g->esp_first + 1;
    g->primary_gpt_lba = ADL_PRIMARY_GPT_LBA;
    g->backup_gpt_table = m - ADL_BACKUP_GPT_TABLE_FROM_M;
    g->backup_gpt_header = m;
    g->adl_primary_header = m + ADL_PRIMARY_HEADER_FROM_M;
    g->adl_primary_table = m + ADL_PRIMARY_TABLE_FROM_M;
    g->adl_table_sectors = T;
    g->adl_backup_table = g->last_lba - T;
    g->adl_backup_header = g->last_lba;
    g->pool_first_lba = m + ADL_POOL_FROM_M;
    g->pool_last_lba = g->last_lba - ADL_TAIL;
    if (g->pool_last_lba < g->pool_first_lba) {
        snprintf(err, errlen, "M=%llu 使池区为空", (unsigned long long)m);
        return 0;
    }
    g->pool_sectors = g->pool_last_lba - g->pool_first_lba + 1;
    g->pool_blocks = g->pool_sectors / AEFS_SECTORS_PER_BLOCK;
    g->segment_count = g->pool_blocks / AEFS_BLOCKS_PER_SEGMENT;
    g->log_segments = g->segment_count > AEFS_LOG_SEGMENT_FIRST_INDEX
                      ? g->segment_count - AEFS_LOG_SEGMENT_FIRST_INDEX : 0;
    g->log_blocks = g->log_segments * AEFS_BLOCKS_PER_SEGMENT;
    g->data_first_block = AEFS_LOG_FIRST_BLOCK + g->log_blocks;
    g->data_blocks = g->pool_blocks > g->data_first_block
                     ? g->pool_blocks - g->data_first_block : 0;
    return 1;
}

int geom_detect_from_gpt(Image *im, DiskGeom *g, char *err, size_t errlen)
{
    u8 sec[AEFS_SECTOR_SIZE];
    u64 image_sectors;

    image_sectors = img_size(im) / AEFS_SECTOR_SIZE;
    /* 权威来源：LBA 1 的主 GPT 头里的 AlternateLBA = M */
    if (img_read_sector(im, ADL_PRIMARY_HEADER_LBA, sec) &&
        memcmp(sec, GPT_SIGNATURE, GPT_SIGNATURE_LEN) == 0) {
        u64 alt = get_u64(sec, GPT_HEADER_OFF_BACKUP_LBA);
        if (alt > ADL_PRIMARY_HEADER_LBA && alt < image_sectors) {
            char e2[256];
            if (geom_from_m(img_size(im), alt, g, e2, sizeof(e2))) return 1;
            snprintf(err, errlen, "由主 GPT 头的 AlternateLBA=%llu 构造几何失败：%s",
                     (unsigned long long)alt, e2);
            return 0;
        }
    }
    /* 退路：按默认 ESP 推导（仅在 GPT 头不可读时使用） */
    return geom_from_image(img_size(im), g, err, errlen);
}

u64 geom_pool_block_lba(const DiskGeom *g, u64 pool_block)
{
    return g->pool_first_lba + pool_block * AEFS_SECTORS_PER_BLOCK;
}

u64 geom_pool_block_abs_block(const DiskGeom *g, u64 pool_block)
{
    return (geom_pool_block_lba(g, pool_block) * AEFS_SECTOR_SIZE) / AEFS_BLOCK_SIZE;
}

u64 geom_segment_of_block(u64 pool_block)
{
    return pool_block / AEFS_BLOCKS_PER_SEGMENT;
}

u64 geom_block_in_segment(u64 pool_block)
{
    return pool_block % AEFS_BLOCKS_PER_SEGMENT;
}
