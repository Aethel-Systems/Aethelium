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
/* adl.h -- Aethel Disk Layout：ADL Header 与 Aethel 分区表
 *
 * 逐字段偏移由 AethelOS/docs/AEFS-LAYOUT.md §2.2 / §2.3 冻结。
 * 本模块只做序列化、校验与读写，不做策略判断。
 * 读取方一律从 ADL Header 读 partition/entry/size 与 partition/table/sectors，
 * 不得硬编码 1120 / 280。 */

#ifndef AEFSTOOL_ADL_H
#define AEFSTOOL_ADL_H

#include "common/aethelid.h"
#include "disk/blockio.h"
#include "disk/layout.h"

/* ---- ADL Header（1 个物理扇区 = 512 字节） ---- */
typedef struct {
    u64      magic;               /* 按字节序列比对，见 ADL_MAGIC_BYTES */
    AethelId disk_id;             /* 0x08 */
    u32      version;             /* 0x28 = 1 */
    u32      block_size;          /* 0x2C = 4096 */
    u64      total_blocks;        /* 0x30 = Last + 1 */
    u64      table_lba;           /* 0x38 = M + 2 */
    u64      table_backup_lba;    /* 0x40 = Last - T */
    u32      media_profile;       /* 0x48 */
    u32      partition_count;     /* 0x4C 有效表项数 */
    u32      table_entry_size;    /* 0x50 = 1120 */
    u32      table_sectors;       /* 0x54 = T = 280 */
} AdlHeader;

void adl_header_init(AdlHeader *h, const DiskGeom *g, const AethelId *disk_id,
                     u32 media_profile, u32 partition_count);
void adl_header_serialize(const AdlHeader *h, u8 out[ADL_HEADER_SIZE]);
int  adl_header_deserialize(const u8 in[ADL_HEADER_SIZE], AdlHeader *h,
                            char *err, size_t errlen);
/* 契约 §2.2：XXH3-32 over [0x000,0x058) ∪ [0x05C,0x200) */
u32  adl_header_checksum(const u8 sector[ADL_HEADER_SIZE]);
/* 保留区必须为 0（fsck 用；发现非 0 时把首字节偏移写进 *first_nonzero） */
int  adl_header_reserved_is_zero(const u8 sector[ADL_HEADER_SIZE],
                                 u32 *first_nonzero);

/* 读写主（LBA M+1）/ 备份（LBA Last）ADL 头部 */
int  adl_write_headers(Image *im, const DiskGeom *g, const AdlHeader *h);
int  adl_read_header_at(Image *im, u64 lba, AdlHeader *h, char *err, size_t errlen);

/* 只用契约字段（total/blocks、partition/table/lba、table/sectors）从 ADL
 * 头部还原几何——运行期读取器必须走这条路，不得硬编码。 */
int  adl_derive_geometry(u64 image_bytes, const AdlHeader *h, DiskGeom *g,
                         char *err, size_t errlen);

/* ---- 分区表项（1120 字节） ---- */
typedef struct {
    AethelId id;                  /* 0x000 */
    AethelId type;                /* 0x020 */
    u64      start_lba;           /* 0x040 */
    u64      end_lba;             /* 0x048 */
    u64      flags;               /* 0x050 */
    u8       resilience;          /* 0x058 */
    u8       member_count;        /* 0x059 */
    struct {
        AethelId id;              /* +0  */
        u64      start_lba;       /* +32 */
        u64      end_lba;         /* +40 */
    } members[ADL_ENTRY_MEMBER_SLOTS];   /* 0x05C, 768 字节 */
    char     name[257];           /* 0x35C, 256 字节零填充 */
    int      used;
} AdlEntry;

void adl_entry_zero(AdlEntry *e);
void adl_entry_serialize(const AdlEntry *e, u8 out[ADL_ENTRY_SIZE]);
int  adl_entry_deserialize(const u8 in[ADL_ENTRY_SIZE], AdlEntry *e,
                           char *err, size_t errlen);
int  adl_entry_verify_checksum(const u8 in[ADL_ENTRY_SIZE], char *err, size_t errlen);

int  adl_table_read_entry(Image *im, u64 table_lba, u32 entry_size, u32 index,
                          u8 *out /* entry_size 字节 */);
int  adl_table_write_entry(Image *im, u64 table_lba, u32 entry_size, u32 index,
                           const u8 *in);
int  adl_table_find_free(Image *im, u64 table_lba, u32 entry_size, u32 *out_index,
                         char *err, size_t errlen);
int  adl_table_write_both(Image *im, const DiskGeom *g, u32 entry_size, u32 index,
                          const u8 *in);
int  adl_table_scan(Image *im, u64 table_lba, u32 entry_size, AdlEntry *out, u32 max,
                    u32 *out_count, char *err, size_t errlen);
/* 统计非空表项数（用于写 AdlHeader.partition_count） */
int  adl_table_count(Image *im, u64 table_lba, u32 entry_size, u32 *out_count,
                     char *err, size_t errlen);

void adl_entry_make_pool(AdlEntry *e, const AethelId *id, const AethelId *type,
                         u64 start_lba, u64 end_lba, const char *name,
                         u8 resilience);

#endif /* AEFSTOOL_ADL_H */
