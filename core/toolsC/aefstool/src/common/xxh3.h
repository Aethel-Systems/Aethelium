#ifndef AEFSTOOL_XXH3_H
#define AEFSTOOL_XXH3_H

#include "common/util.h"

/* XXH3-32 = (u32)XXH3-64(x)，见 xxh3.c 顶部说明与 LAYOUT.md。 */
u32 aef_xxh3_32(const void *data, size_t len);
/* 规范 XXH3-64（无 seed）；供测试与交叉验证直接使用 */
u64 aef_xxh3_64(const void *data, size_t len);

/* 在已知校验字段偏移的块上计算校验值（该字段以 0 占位） */
u32 aef_block_checksum_field(const u8 *block, size_t block_size, size_t field_off);

/* 自检：与固化的官方期望值逐长度比对（0..513 全长度 + 1024/4092/8192
 * + 官方公开的 64 位向量 + ADL 头 / 分区表项 / 块尾三种形态）。
 * 任何一项不符返回 0，并给出可核对的原因。 */
int aef_xxh3_selftest(char *err, size_t errlen);

#endif /* AEFSTOOL_XXH3_H */
