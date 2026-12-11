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
/* blockio.h -- 镜像文件的介质读写层
 *
 * 只做三件事：按绝对字节偏移读写、按物理扇区读写、按 4KB 块读写。
 * 使用宿主 pread/pwrite，不做整文件映射（镜像可能很大）。
 * 术语纪律：本层不是任何"块设备"，它只是宿主文件上的定位读写。 */

#ifndef AEFSTOOL_BLOCKIO_H
#define AEFSTOOL_BLOCKIO_H

#include "common/util.h"

typedef struct {
    int   fd;
    char *path;
    u64   size;        /* 镜像字节数 */
    int   writable;
} Image;

/* 打开镜像。writable=0 时 O_RDONLY；不存在即报错返回 NULL（并已打印原因）。 */
Image *img_open(const char *path, int writable);
void   img_close(Image *im);

/* 取镜像尺寸（打开时已 stat） */
u64    img_size(const Image *im);
u64    img_sectors(const Image *im);

/* 绝对字节偏移读写。越界返回 0（调用方必须显式报错，不允许静默截断）。 */
int    img_read_at(Image *im, u64 off, void *buf, size_t n);
int    img_write_at(Image *im, u64 off, const void *buf, size_t n);

/* 按物理扇区（512B）。sector 为绝对 LBA。 */
int    img_read_sector(Image *im, u64 lba, void *buf /* 512 */);
int    img_write_sector(Image *im, u64 lba, const void *buf /* 512 */);

/* 按 AEFS 逻辑块（4096B）。block 为绝对块号（相对镜像起点）。 */
int    img_read_block(Image *im, u64 block, void *buf /* 4096 */);
int    img_write_block(Image *im, u64 block, const void *buf /* 4096 */);

int    img_flush(Image *im);

/* d_type 兼容判定：只有普通文件才允许作为镜像 */
int    aef_path_is_regular_file(const char *path);

/* 文件拷贝辅助：把宿主文件全部读入内存（用于 cp 注入）。
 * 上限 AEF_MAX_HOST_FILE_BYTES，超过即显式失败而不是悄悄截断。 */
#define AEF_MAX_HOST_FILE_BYTES (u64)(1024ull * 1024ull * 1024ull)  /* 1 GiB */
u8    *host_file_read_all(const char *path, u64 *out_len, char *err, size_t errlen);
int    host_file_write_all(const char *path, const u8 *data, u64 len,
                           char *err, size_t errlen);

#endif /* AEFSTOOL_BLOCKIO_H */
