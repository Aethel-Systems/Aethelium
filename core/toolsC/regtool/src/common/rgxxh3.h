/* rgxxh3.h -- XXH3-64 / XXH3-32 的最小声明面（regtool 私有副本的头）
 *
 * 权威：docs/AEFS-LAYOUT.md §0 P5 + docs/MAINLINE.md D-66 / D-67。
 *   XXH3-32(x) := (u32)XXH3-64(x)，XXH3-64 是规范 XXH3（无 seed，默认 kSecret）。
 *   带校验字段的块：**先把该字段置 0，再对整块全部字节哈希**（D-66）。
 *
 * 实现出处：`src/common/xxh3.c` 是兄弟工具 aefstool 同名文件的逐字节副本
 * （仅改头文件名、三个入口命名、以及 scratch 由调用方提供）。本工具不假定它
 * 正确：tests/run_tests.sh 用官方 python xxhash 对**每一个长度**现算现比。
 *
 * 本头只做一件事：给这份副本提供它需要的定宽整型（副本的作者用的是 u8/u32/u64）。
 */

#ifndef REGTOOL_RGXXH3_H
#define REGTOOL_RGXXH3_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "regf_layout.h"   /* u8/u16/u32/u64 的唯一定义点 */

/* 规范 XXH3-64（无 seed） */
u64 rgXxh364(const void *data, size_t len);
/* XXH3-32 = 上者取低 32 位 */
u32 rgXxh332(const void *data, size_t len);
/* 校验字段（field_off 起 4 字节）置 0 后对整块哈希；scratch 至少 block_size 字节 */
u32 rgBlockChecksumField(const u8 *block, size_t block_size, size_t field_off,
                         u8 *scratch);

#endif /* REGTOOL_RGXXH3_H */
