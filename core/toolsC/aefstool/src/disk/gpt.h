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
/* gpt.h -- 标准 UEFI 分区表（含保护性 MBR）与 FAT32 ESP 的建立与校验
 *
 * 配置 A 的"边界压缩"就落在这里：GPT Header 里的逻辑终点被声明为 LBA M，
 * 因此外部系统只看到 LBA 0..M，绝不会触碰 M+1 之后的 ADL/AEFS 现实。
 *
 * 这一层是通用工业格式（UEFI 规范 + FAT32 规范），不发明任何东西。 */

#ifndef AEFSTOOL_GPT_H
#define AEFSTOOL_GPT_H

#include "common/aethelid.h"
#include "disk/blockio.h"
#include "disk/layout.h"

typedef struct {
    u8  type_guid[16];
    u8  unique_guid[16];
    u64 first_lba;
    u64 last_lba;
    u64 attributes;
    char name[37];       /* UTF-16LE 存 36 个 UCS-2 码元，此处按 ASCII 子集写 */
} GptEntry;

typedef struct {
    u64 current_lba;
    u64 backup_lba;
    u64 first_usable;
    u64 last_usable;
    u8  disk_guid[16];
    u64 entries_lba;
    u32 entry_count;
    u32 entry_size;
    u32 entries_crc32;
} GptHeader;

u32  gpt_crc32(const u8 *data, size_t len);

void gpt_entry_zero(GptEntry *e);
void gpt_entry_serialize(const GptEntry *e, u8 out[128]);
int  gpt_entry_deserialize(const u8 in[128], GptEntry *e, char *err, size_t errlen);
int  gpt_entry_is_empty(const GptEntry *e);

void gpt_header_serialize(const GptHeader *h, u8 out[GPT_HEADER_SIZE]);
int  gpt_header_deserialize(const u8 in[GPT_HEADER_SIZE], GptHeader *h,
                            char *err, size_t errlen);

/* 建立保护性 MBR + 主/备份 GPT（含 ESP 表项），全部扇区与 CRC 自洽。 */
int  gpt_create(Image *im, const DiskGeom *g, const AethelId *disk_id,
                const char *esp_label, char *err, size_t errlen);

/* 校验主/备份 GPT：magic、头 CRC32、表 CRC32、LBA 自洽、ESP 落在 M 之内。 */
typedef struct {
    int primary_ok;
    int backup_ok;
    int entries_crc_ok;
    int esp_present;
    u64 esp_first, esp_last;
    u64 declared_last_usable;
    char primary_err[256];
    char backup_err[256];
} GptVerify;

int  gpt_verify(Image *im, const DiskGeom *g, GptVerify *v);

/* 建立 FAT32 EFI 系统分区（ESP）。region 为 LBA 区间（含端点）。 */
int  fat32_create(Image *im, u64 first_lba, u64 last_lba, const char *label,
                  char *err, size_t errlen);
int  fat32_verify(Image *im, u64 first_lba, u64 last_lba, char *err, size_t errlen);

#endif /* AEFSTOOL_GPT_H */
