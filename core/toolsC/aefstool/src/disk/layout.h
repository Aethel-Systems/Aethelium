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
/* layout.h -- 由镜像尺寸推导的完整物理几何（配置 A：运行时系统盘）
 *
 * 这是"边界压缩"的算术中心：GPT 声明逻辑终点 LBA M，M 之后是 AEFS 的
 * 独占现实。所有其他模块只读这里的字段，不各自重算。 */

#ifndef AEFSTOOL_LAYOUT_H
#define AEFSTOOL_LAYOUT_H

#include "aefs_layout.h"
#include "disk/blockio.h"

typedef struct {
    u64 image_bytes;         /* 镜像字节数 */
    u64 image_sectors;       /* 物理扇区总数 = Last/LBA + 1 */
    u64 last_lba;            /* image_sectors - 1 */

    u64 m;                   /* 逻辑终点 LBA M（写入 GPT Header） */
    u64 esp_first;           /* 34 */
    u64 esp_last;            /* M - 33 */
    u64 esp_sectors;

    u64 primary_gpt_lba;     /* 2 */
    u64 backup_gpt_table;    /* M - 32 */
    u64 backup_gpt_header;   /* M */

    u64 adl_primary_header;  /* M + 1 */
    u64 adl_primary_table;   /* M + 2 */
    u64 adl_table_sectors;   /* 280 */
    u64 pool_first_lba;      /* M + 2 + 280 */
    u64 pool_last_lba;       /* Last - 281 */
    u64 adl_backup_table;    /* Last - 280 */
    u64 adl_backup_header;   /* Last */
    u64 pool_sectors;

    /* 块几何（4096 字节块） */
    u64 pool_blocks;         /* 池总块数（含池级元数据块） */
    u64 segment_count;       /* 2MB 段数量 */
    u64 log_segments;        /* 日志段数量 */
    u64 log_blocks;
    u64 data_first_block;
    u64 data_blocks;
} DiskGeom;

/* 由镜像尺寸计算几何。失败（尺寸不合法）返回 0 并打印原因。
 * min_esp_sectors 给出 ESP 的下限（0 = 用 ADL_DEFAULT_ESP_SECTORS）。 */
int  geom_from_image_ex(u64 image_bytes, u64 min_esp_sectors, DiskGeom *g,
                        char *err, size_t errlen);
/* 等价于 geom_from_image_ex(..., 0) */
int  geom_from_image(u64 image_bytes, DiskGeom *g, char *err, size_t errlen);

/* 由布局**推导**出的最小可用镜像字节数（不是硬编码）。
 * 推导过程写入 derivation（可为 NULL）：
 *   保护性 MBR 1 + 主 GPT 头 1 + 主 GPT 表 32 + ESP(>=64MiB) + 备份 GPT 表 32
 *   + 备份 GPT 头 1 + 主 ADL 头 1 + 主 Aethel 表 280 + 池(>=128 块)
 *   + 备份 Aethel 表 280 + 备份 ADL 头 1，并把 M 向上取到 4KB 对齐。 */
u64  geom_min_image_bytes_for_esp(u64 min_esp_sectors, char *derivation, size_t dlen);
u64  geom_min_image_bytes(char *derivation, size_t dlen);

/* 由"逻辑终点 M"直接构造几何（不依赖 ESP 大小的假设）。
 * 这是**读取路径的正确入口**：M 的权威来源是主 GPT 头的 AlternateLBA。 */
int  geom_from_m(u64 image_bytes, u64 m, DiskGeom *g, char *err, size_t errlen);

/* 从镜像自身确定几何：先读 LBA 1 的主 GPT 头，取 AlternateLBA 作为 M，
 * 再据此构造全部布局。读不到 GPT 头时退回 geom_from_image（默认 ESP）。
 * 这样无论 format 时用了多大的 ESP，读取方都能定位到 ADL 头部。 */
int  geom_detect_from_gpt(Image *im, DiskGeom *g, char *err, size_t errlen);

/* 池内相对块号 -> 绝对 LBA（扇区）与字节偏移 */
u64  geom_pool_block_lba(const DiskGeom *g, u64 pool_block);
u64  geom_pool_block_abs_block(const DiskGeom *g, u64 pool_block);

/* 池内相对块号 -> 该块所在段与段内块号 */
u64  geom_segment_of_block(u64 pool_block);
u64  geom_block_in_segment(u64 pool_block);

#endif /* AEFSTOOL_LAYOUT_H */
