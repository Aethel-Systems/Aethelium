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
#include "disk/blockio.h"
#include "disk/layout.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#if defined(_WIN32)
#  include <io.h>
static ssize_t aef_pread(int fd, void *buf, size_t count, off_t offset)
{
    if (_lseeki64(fd, (__int64)offset, SEEK_SET) < 0) return -1;
    if (count > INT_MAX) count = INT_MAX;
    return (ssize_t)_read(fd, buf, (unsigned int)count);
}

static ssize_t aef_pwrite(int fd, const void *buf, size_t count, off_t offset)
{
    if (_lseeki64(fd, (__int64)offset, SEEK_SET) < 0) return -1;
    if (count > INT_MAX) count = INT_MAX;
    return (ssize_t)_write(fd, buf, (unsigned int)count);
}
#  define AEF_PREAD  aef_pread
#  define AEF_PWRITE aef_pwrite
#else
#  define AEF_PREAD  pread
#  define AEF_PWRITE pwrite
#endif

int aef_path_is_regular_file(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISREG(st.st_mode) ? 1 : 0;
}

Image *img_open(const char *path, int writable)
{
    Image *im;
    struct stat st;
    int flags = writable ? (O_RDWR) : (O_RDONLY);

    if (stat(path, &st) != 0) {
        aef_fail("无法访问镜像 \"%s\": %s", path, strerror(errno));
        return NULL;
    }
    if (!S_ISREG(st.st_mode)) {
        aef_fail("\"%s\" 不是普通文件；本工具只操作镜像文件，不做任何宿主接入", path);
        return NULL;
    }
    {
        /* 下限由布局**推导**（geom_min_image_bytes），不是硬编码常数 */
        u64 need = geom_min_image_bytes(NULL, 0);
        if (need && (u64)st.st_size < need) {
            aef_fail("镜像 \"%s\" 只有 %llu 字节，小于由布局推导的最小值 %llu 字节"
                     "（%llu MiB）。用 \"aefstool info --minimal\" 查看推导",
                     path, (unsigned long long)st.st_size, (unsigned long long)need,
                     (unsigned long long)(need / (1024 * 1024)));
            return NULL;
        }
    }

    im = (Image *)aef_alloc(sizeof(Image));
    im->fd = open(path, flags);
    if (im->fd < 0) {
        aef_fail("无法打开镜像 \"%s\"（writable=%d）: %s", path, writable, strerror(errno));
        free(im);
        return NULL;
    }
    im->path = aef_strdup(path);
    im->size = (u64)st.st_size;
    im->writable = writable;
    return im;
}

void img_close(Image *im)
{
    if (!im) return;
    if (im->fd >= 0) close(im->fd);
    free(im->path);
    free(im);
}

u64 img_size(const Image *im) { return im->size; }

u64 img_sectors(const Image *im) { return im->size / AEFS_SECTOR_SIZE; }

int img_read_at(Image *im, u64 off, void *buf, size_t n)
{
    size_t done = 0;
    if (off + n > im->size) {
        aef_fail("读越界：偏移 %llu + %zu 字节 > 镜像 %llu 字节",
                 (unsigned long long)off, n, (unsigned long long)im->size);
        return 0;
    }
    while (done < n) {
        ssize_t r = AEF_PREAD(im->fd, (u8 *)buf + done, n - done, (off_t)(off + done));
        if (r < 0) {
            if (errno == EINTR) continue;
            aef_fail("读镜像 \"%s\" 偏移 %llu 失败: %s", im->path,
                     (unsigned long long)(off + done), strerror(errno));
            return 0;
        }
        if (r == 0) {
            aef_fail("读镜像 \"%s\" 时提前遇到文件末尾（偏移 %llu）", im->path,
                     (unsigned long long)(off + done));
            return 0;
        }
        done += (size_t)r;
    }
    return 1;
}

int img_write_at(Image *im, u64 off, const void *buf, size_t n)
{
    size_t done = 0;
    if (!im->writable) {
        aef_fail("镜像 \"%s\" 以只读方式打开，拒绝写入", im->path);
        return 0;
    }
    if (off + n > im->size) {
        aef_fail("写越界：偏移 %llu + %zu 字节 > 镜像 %llu 字节",
                 (unsigned long long)off, n, (unsigned long long)im->size);
        return 0;
    }
    while (done < n) {
        ssize_t r = AEF_PWRITE(im->fd, (const u8 *)buf + done, n - done, (off_t)(off + done));
        if (r < 0) {
            if (errno == EINTR) continue;
            aef_fail("写镜像 \"%s\" 偏移 %llu 失败: %s", im->path,
                     (unsigned long long)(off + done), strerror(errno));
            return 0;
        }
        if (r == 0) {
            aef_fail("写镜像 \"%s\" 返回 0 字节（偏移 %llu）", im->path,
                     (unsigned long long)(off + done));
            return 0;
        }
        done += (size_t)r;
    }
    return 1;
}

int img_read_sector(Image *im, u64 lba, void *buf)
{
    return img_read_at(im, lba * AEFS_SECTOR_SIZE, buf, AEFS_SECTOR_SIZE);
}

int img_write_sector(Image *im, u64 lba, const void *buf)
{
    return img_write_at(im, lba * AEFS_SECTOR_SIZE, buf, AEFS_SECTOR_SIZE);
}

int img_read_block(Image *im, u64 block, void *buf)
{
    return img_read_at(im, block * AEFS_BLOCK_SIZE, buf, AEFS_BLOCK_SIZE);
}

int img_write_block(Image *im, u64 block, const void *buf)
{
    return img_write_at(im, block * AEFS_BLOCK_SIZE, buf, AEFS_BLOCK_SIZE);
}

int img_flush(Image *im)
{
#if defined(_WIN32)
    return _commit(im->fd) == 0;
#else
    if (fsync(im->fd) != 0) {
        aef_fail("fsync 镜像 \"%s\" 失败: %s", im->path, strerror(errno));
        return 0;
    }
    return 1;
#endif
}

u8 *host_file_read_all(const char *path, u64 *out_len, char *err, size_t errlen)
{
    FILE *f = fopen(path, "rb");
    u8 *buf;
    long sz;

    if (!f) {
        snprintf(err, errlen, "无法打开宿主文件 \"%s\": %s", path, strerror(errno));
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        snprintf(err, errlen, "宿主文件 \"%s\" 不支持定位", path);
        fclose(f);
        return NULL;
    }
    sz = ftell(f);
    if (sz < 0) {
        snprintf(err, errlen, "无法取得宿主文件 \"%s\" 的长度", path);
        fclose(f);
        return NULL;
    }
    if ((u64)sz > AEF_MAX_HOST_FILE_BYTES) {
        snprintf(err, errlen, "宿主文件 \"%s\" 为 %ld 字节，超过本工具上限 %llu 字节",
                 path, sz, (unsigned long long)AEF_MAX_HOST_FILE_BYTES);
        fclose(f);
        return NULL;
    }
    rewind(f);
    buf = (u8 *)aef_alloc((size_t)sz + 1);
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        snprintf(err, errlen, "读取宿主文件 \"%s\" 失败: %s", path, strerror(errno));
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_len = (u64)sz;
    return buf;
}

int host_file_write_all(const char *path, const u8 *data, u64 len,
                        char *err, size_t errlen)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        snprintf(err, errlen, "无法创建宿主文件 \"%s\": %s", path, strerror(errno));
        return 0;
    }
    if (len && fwrite(data, 1, (size_t)len, f) != (size_t)len) {
        snprintf(err, errlen, "写入宿主文件 \"%s\" 失败: %s", path, strerror(errno));
        fclose(f);
        return 0;
    }
    if (fclose(f) != 0) {
        snprintf(err, errlen, "关闭宿主文件 \"%s\" 失败: %s", path, strerror(errno));
        return 0;
    }
    return 1;
}
