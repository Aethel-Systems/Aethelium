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
/* ==========================================================================
 * aefs_layout.h -- AEFS / ADL v5.0 磁盘布局权威定义（宿主侧实现契约）
 *
 * 权威来源：AethelOS/docs/design/AEFS.md（288 行，唯一权威）
 *           AethelOS/docs/design/AethelOS VFS 架构与介质契约规范.md
 *           AethelOS/docs/MAINLINE.md（D-27..D-53）
 *
 * 本文件是「盘上字节」的唯一事实来源。运行期 AEFS 实现必须与本文件以及
 * 同目录的 LAYOUT.md 逐字节一致。
 *
 * 三条不可动摇的规矩：
 *   1. 一切多字节整数 === 小端（little-endian）。
 *   2. 落盘绝不使用 C 结构体内存布局；一律用显式偏移手工序列化
 *      （put_u32/put_u64/put_bytes）。原因：C 结构体有对齐填充、
 *      位域实现自由度、字节序随平台变化 —— 三者都会造成盘上格式漂移。
 *      本文件里的所有 *_OFF 常量就是唯一权威偏移表。
 *   3. 所有需要校验的块，其校验和字段在计算时以 0 占位，校验值写在
 *      该块末尾（"块尾"），见 AEFS.md §四.1。
 * ========================================================================== */

#ifndef AEFS_LAYOUT_H
#define AEFS_LAYOUT_H

#include <stdint.h>
#include <stddef.h>

/* --------------------------------------------------------------------------
 * 0. 标量与通用常量
 * -------------------------------------------------------------------------- */

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t  i32;
typedef int64_t  i64;

/* 物理扇区：512 字节（为 GPT/ESP 兼容性而选，AEFS.md §一.1 配置 A） */
#define AEFS_SECTOR_SIZE          512u
/* AEFS 逻辑块：4096 字节（= 8 个物理扇区） */
#define AEFS_BLOCK_SIZE           4096u
#define AEFS_SECTORS_PER_BLOCK    (AEFS_BLOCK_SIZE / AEFS_SECTOR_SIZE)   /* 8 */

/* 追加单位：2MB 物理段 Segment = 512 个 4KB 块 */
#define AEFS_SEGMENT_SIZE         (2u * 1024u * 1024u)                   /* 2097152 */
#define AEFS_BLOCKS_PER_SEGMENT   (AEFS_SEGMENT_SIZE / AEFS_BLOCK_SIZE)  /* 512 */

/* AethelID：256 位（32 字节），彻底取代 UUID/GUID */
#define AETHEL_ID_SIZE            32u
#define AETHEL_ID_HEX_SIZE        64u   /* 32 字节 -> 64 个十六进制字符 */

/* AEFS-LAYOUT.md §2.2 冻结：magic 字段的**盘上字节序列**是
 *   2F 41 45 54 48 45 4C 2F   （即 ASCII "/AETHEL/"）
 * 小端 u64 读数 = 0x2F4C45485445412F。
 * 读取时按字节序列比对；不比对 u64 数值，避免字节序误读。 */
#define ADL_MAGIC_BYTES           "\x2F\x41\x45\x54\x48\x45\x4C\x2F"
#define ADL_MAGIC_LEN             8u
#define ADL_MAGIC_U64             0x2F4C45485445412Full   /* 小端读数，仅供参考 */
#define ADL_MAGIC_TEXT            "/AETHEL/"

/* 版本（AEFS-LAYOUT.md §2.2 冻结：ADL version = 1） */
#define ADL_VERSION               1u
#define AEFS_POOL_VERSION         1u

/* --------------------------------------------------------------------------
 * 1. ADL Header —— 占 1 个物理扇区（512 字节）
 *
 * 逐字段偏移由 AethelOS/docs/AEFS-LAYOUT.md §2.2 冻结，本文件逐条对应。
 * 该契约 > AEFS.md 的字段顺序（AEFS.md 未给偏移）。
 * -------------------------------------------------------------------------- */

#define ADL_HEADER_SIZE           AEFS_SECTOR_SIZE            /* 512 */

#define ADL_OFF_MAGIC             0x00u  /* u64  magic/number（按字节序列比对） */
#define ADL_OFF_DISK_ID           0x08u  /* [32] disk/aethel/id             */
#define ADL_OFF_VERSION           0x28u  /* u32  version = 1                */
#define ADL_OFF_BLOCK_SIZE        0x2Cu  /* u32  block/size = 4096          */
#define ADL_OFF_TOTAL_BLOCKS      0x30u  /* u64  total/blocks（512B 块总数） */
#define ADL_OFF_TABLE_LBA         0x38u  /* u64  partition/table/lba        */
#define ADL_OFF_TABLE_BACKUP_LBA  0x40u  /* u64  partition/table/backup/lba */
#define ADL_OFF_MEDIA_PROFILE     0x48u  /* u32  media/profile              */
#define ADL_OFF_PARTITION_COUNT   0x4Cu  /* u32  partition/count（<=128）    */
#define ADL_OFF_TABLE_ENTRY_SIZE  0x50u  /* u32  partition/entry/size=1120  */
#define ADL_OFF_TABLE_SECTORS     0x54u  /* u32  partition/table/sectors=T  */
#define ADL_OFF_CHECKSUM          0x58u  /* u32  header/checksum            */
#define ADL_OFF_HEADER_SIZE       0x5Cu  /* u32  header/size = 512          */
#define ADL_OFF_RESERVED          0x60u  /* [416] reserved，**必须为 0**     */
#define ADL_RESERVED_BYTES        416u

/*
 * ADL Header 字段表（AEFS-LAYOUT.md §2.2）
 * ---------------------------------------------------------------------------
 * 偏移   宽   字段                      字节序  说明
 * 0x000  8   magic/number              N/A    字节序列 2F 41 45 54 48 45 4C 2F ("/AETHEL/")
 *                                            小端 u64 = 0x2F4C45485445412F
 * 0x008  32  disk/aethel/id            N/A    本盘 AethelID
 * 0x028  4   version                   LE     本契约 = 1
 * 0x02C  4   block/size                LE     AEFS 块 = 4096
 * 0x030  8   total/blocks              LE     512B 逻辑块总数 = Last + 1
 * 0x038  8   partition/table/lba       LE     主 Aethel 分区表起始 LBA = M + 2
 * 0x040  8   partition/table/backup/lba LE    备份表起始 LBA = Last - T
 * 0x048  4   media/profile             LE     0 NVMe / 1 SATA-SSD / 2 HDD / 3 RAM
 * 0x04C  4   partition/count           LE     有效表项数（<= 128）
 * 0x050  4   partition/entry/size      LE     单表项字节数 = 1120（不得硬编码）
 * 0x054  4   partition/table/sectors   LE     T = 280（= ceil(128*1120/512)）
 * 0x058  4   header/checksum           LE     XXH3-32 over [0x000,0x058) ∪ [0x05C,0x200)
 * 0x05C  4   header/size               LE     = 512
 * 0x060  416 reserved                  N/A    **必须为 0**；非 0 即由 fsck 报出
 * ---------------------------------------------------------------------------
 */

/* T = 280；ADL_TABLE_SECTORS 由 ADL_TABLE_BYTES 算出，见 §2.3 之后。 */

/* --------------------------------------------------------------------------
 * 2. Aethel Partition Table Entry —— 128 个固定大小表项
 *
 * AEFS.md §2.2 给出的字段顺序与宽度（紧凑排布，未给偏移）：
 *   [32] id, [32] type, u64 start, u64 end, u64 flags,
 *   u8 resilience, u8 member/count, [16 x ([32] id + u64 + u64)] members,
 *   [256] name, u32 checksum
 *
 * members 数组 = 16 * (32+8+8) = 16 * 48 = 768 字节，不是 512 字节
 * （所有者任务书里写的 16 组各含 AethelID+start+end 与本节一致）。
 * 合计 = 32+32+8+8+8+1+1+768+256+4 = 1118 字节。
 * 向上取整到 4 字节对齐（且足够容纳 16 条 48 字节成员描述符）=> 1120。
 *
 * GAP/LAYOUT：ALIGN_PAD 是 AEFS.md 未定义的对齐填充，永远写 0，
 * 且被校验和覆盖。旧的 mkiso 实现用的是 64 字节分区项，与本文不兼容，
 * 已按所有者裁定彻底弃用。
 * -------------------------------------------------------------------------- */

#define ADL_ENTRY_MEMBER_SLOTS    16u
#define ADL_ENTRY_MEMBER_SIZE     48u   /* 32 + 8 + 8 */
#define ADL_OFF_MEMBER_ID         0u
#define ADL_OFF_MEMBER_LBA_START  32u
#define ADL_OFF_MEMBER_LBA_END    40u

#define ADL_ENTRY_MEMBER_BYTES    (ADL_ENTRY_MEMBER_SLOTS * ADL_ENTRY_MEMBER_SIZE) /* 768 */
/* 表项宽度 = 32+32+8+8+8+1+1+2 + 768 + 256 + 4 = 1120（契约 §2.3 勘误结论） */
#define ADL_ENTRY_USED_BYTES      (ADL_ENTRY_OFF_CHECKSUM + 4u)   /* 1120 */
#define ADL_ENTRY_SIZE            1120u /* 0x460，固定表项宽度 */
#define ADL_ENTRY_COUNT           128u  /* 固定表项数量 */

#define ADL_ENTRY_OFF_ID          0u     /* [32]  partition/aethel/id      */
#define ADL_ENTRY_OFF_TYPE        32u    /* [32]  partition/type/aethel/id */
#define ADL_ENTRY_OFF_START_LBA   64u    /* u64   start/lba                */
#define ADL_ENTRY_OFF_END_LBA     72u    /* u64   end/lba                  */
#define ADL_ENTRY_OFF_FLAGS       80u    /* u64   flags                    */
#define ADL_ENTRY_OFF_RESILIENCE  88u    /* u8    resilience/policy        */
#define ADL_ENTRY_OFF_MEMBER_COUNT 89u   /* u8    member/count             */
#define ADL_ENTRY_OFF_RESERVED1   90u    /* [2]   保留，写 0                */
#define ADL_ENTRY_OFF_MEMBERS     92u    /* [768] 16 x 48 成员描述符        */
#define ADL_ENTRY_OFF_NAME        860u   /* [256] UTF-8 卷标签              */
#define ADL_ENTRY_OFF_CHECKSUM    1116u  /* u32   块尾 XXH3-32             */
#define ADL_ENTRY_OFF_ALIGN_PAD   1120u  /* 无（表项恰好 1120 字节，无尾填充）*/

/*
 * 分区表项字段表
 * ---------------------------------------------------------------------------
 * 偏移   宽    字段                       字节序  说明
 * 0      32   partition/aethel/id         N/A
 * 32     32   partition/type/aethel/id    N/A     AEFS/POOL|BOOT|SWAP
 * 64     8    start/lba                   LE
 * 72     8    end/lba                     LE      含
 * 80     8    flags                       LE
 * 88     1    resilience/policy           N/A     0 单盘 1 镜像 2 条带
 * 89     1    member/count                N/A     <=16
 * 90     2    reserved                    		写 0
 * 92     768  members[16]                N/A     每组: +0 [32] id, +32 u64 start, +40 u64 end
 * 860    256  name (UTF-8, NUL 填充)      N/A
 * 1116   4    entry/checksum              LE      XXH3-32(1120 字节，本字段以 0 占位)
 * ---------------------------------------------------------------------------
 *
 * 表总字节 = 1120 * 128 = 143360 字节 = 280 个 512B 扇区。
 *
 * GAP/LAYOUT（重要，已在 STATUS.md 登记）：
 * AEFS.md 的拓扑表把主 Aethel 分区表写作「LBA M+2 至 M+33」（32 扇区
 * = 16384 字节），但 128 个表项按 §2.2 的字段宽度最小也有 143360 字节。
 * 两个数字在设计文档里互相矛盾，属于设计缺口，不能靠"猜"消除。
 * 本实现采取的最保守解释：
 *   - 优先服从 §2.2 的字段宽度与「128 个固定大小表项」这一硬约束；
 *   - 表体从 LBA M+2 起，按实际大小连续占用（280 扇区）；
 *   - 池体紧接着表体之后开始，池首 LBA 写入 ADL Header 的
 *     pool/first/lba（扩展字段），运行期以该字段为唯一权威；
 *   - 若某实现选择"AEFS.md 表体 32 扇区优先"，则分区表项必须缩到
 *     <=128 字节（members 必须外置），本工具不采用该路线，并在 fsck
 *     的 --json 输出里显式报告表体实际几何。
 * -------------------------------------------------------------------------- */

/* 分区用途类型标识符（AethelID 形态，不是 16 字节 GUID）。
 * 规范字符串按 UTF-8 原文放进 AethelID 的前导字节，其余字节为 0，
 * 这样 info/ls 可以不查表直接打印出人类可读的类型。 */
#define ADL_TYPE_POOL             "AEFS/POOL"
#define ADL_TYPE_BOOT             "AEFS/BOOT"
#define ADL_TYPE_SWAP             "AEFS/SWAP"
#define ADL_TYPE_MAX_LEN          31u   /* 放进 32 字节 AethelID 的可见前缀上限 */

/* flags 位（AEFS.md §2.2 只点名了一个） */
#define ADL_FLAG_READONLY         0x0000000000000001ull

/* resilience/policy */
#define ADL_RESILIENCE_STANDALONE 0u
#define ADL_RESILIENCE_MIRROR     1u
#define ADL_RESILIENCE_STRIPE     2u

/* media/profile */
#define ADL_MEDIA_NVME            0u
#define ADL_MEDIA_SATA_SSD        1u
#define ADL_MEDIA_HDD             2u
#define ADL_MEDIA_RAM             3u

/* --------------------------------------------------------------------------
 * 3. 配置 A（运行时系统盘）的 LBA 拓扑
 *
 * AEFS.md §一.1 配置 A 原表 + 上文的表体几何修正。
 *   LBA 0                 保护性 MBR
 *   LBA 1                 主 GPT 头部（声明逻辑终点 M）
 *   LBA 2..33             主 GPT 分区表（128 x 128B = 32 扇区）
 *   LBA 34..M-33          ESP（FAT32）
 *   LBA M-32..M-1         备份 GPT 分区表
 *   LBA M                 备份 GPT 头部
 *   LBA M+1               主 ADL 头部
 *   LBA M+2..M+281        主 Aethel 分区表（128 x 1120B = 280 扇区）
 *   LBA M+282..Last-281   首个 AEFS 存储池
 *   LBA Last-280..Last-1  备份 Aethel 分区表
 *   LBA Last              备份 ADL 头部
 * -------------------------------------------------------------------------- */

#define ADL_PROTECTIVE_MBR_LBA    0ull
#define ADL_PRIMARY_HEADER_LBA    1ull
#define ADL_PRIMARY_GPT_LBA       2ull
#define ADL_GPT_ENTRY_COUNT       128u
#define ADL_GPT_ENTRY_SIZE        128u
#define ADL_GPT_TABLE_SECTORS     32u   /* 128*128/512 */
#define ADL_ESP_FIRST_LBA         34ull

/* 备份 GPT 相对逻辑终点 M 的位置（AEFS.md 配置 A） */
#define ADL_BACKUP_GPT_TABLE_FROM_M 32ull   /* 表始于 M-32 */
#define ADL_BACKUP_GPT_HEADER_FROM_M 0ull   /* 头位于 M */

/* 单个表项 1120 字节 / 512 => 2.1875 扇区；128 项 => 280 扇区 */
#define ADL_TABLE_BYTES           ((u64)ADL_ENTRY_SIZE * ADL_ENTRY_COUNT)      /* 143360 */
#define ADL_TABLE_SECTORS         ((ADL_TABLE_BYTES + AEFS_SECTOR_SIZE - 1) / AEFS_SECTOR_SIZE) /* 280 */

/* 主 ADL 头部相对 M 的固定偏移 */
#define ADL_PRIMARY_HEADER_FROM_M 1ull      /* LBA M+1 */
#define ADL_PRIMARY_TABLE_FROM_M  2ull      /* LBA M+2 */

/* 备份表起始 = Last - T（契约 §2.2 的 partition/table/backup/lba）；
 * 备份 ADL 头 = Last。尾部合计 = T + 1 个扇区。 */
#define ADL_TAIL_SECTORS          ((u64)ADL_TABLE_SECTORS + 1ull)   /* 281 */

/* 池首相对 M 的偏移 = 2 + 280 = 282 */
#define ADL_POOL_FROM_M           (ADL_PRIMARY_TABLE_FROM_M + ADL_TABLE_SECTORS) /* 282 */

/* ESP 尺寸下限（硬约束来自 FAT32 本身，不是我们的选择）：
 * FAT32 要求簇数 >= 65525，而簇最小 = 1 个 512B 扇区，
 * 因此数据区至少 65525 个扇区 ≈ 32 MiB，加上保留扇区与两份 FAT 约 34 MiB。
 * format 允许 --esp-mb 大于此值；默认给 64 MiB（留出固件与后续件余量）。 */
#define ADL_MIN_ESP_MB            34ull
#define ADL_DEFAULT_ESP_MB        64ull
#define ADL_MIN_ESP_SECTORS       (ADL_MIN_ESP_MB * 1024ull * 1024ull / AEFS_SECTOR_SIZE)
#define ADL_DEFAULT_ESP_SECTORS   (ADL_DEFAULT_ESP_MB * 1024ull * 1024ull / AEFS_SECTOR_SIZE)

/* 逻辑终点 M 的下限：容下 GPT(66) + ESP 下限 */
#define ADL_MIN_LOGICAL_SECTORS   (66ull + ADL_MIN_ESP_SECTORS)
/* 兼容别名：真正的下限由 geom_min_image_bytes() **推导**，不要硬编码使用本值 */
#define ADL_MIN_IMAGE_MB          ((ADL_MIN_LOGICAL_SECTORS + 2ull * ADL_TAIL_SECTORS \
                                    + AEFS_FIXED_META_BLOCKS) * AEFS_SECTOR_SIZE \
                                   / (1024ull * 1024ull))

/* --------------------------------------------------------------------------
 * 4. AEFS 存储池块类型与池级几何
 *
 * AEFS.md 指定了池内必须存在 Anchor Block / Checkpoint / SSA /
 * Æ-Node / 数据块 / Log Entry，但没有给出池内偏移与结构体宽度
 * （见 STATUS.md「待所有者裁定」）。本文件给出的是**本实现的**
 * 权威定义，且全部写进盘上，任何一致性检查都能自证。
 * -------------------------------------------------------------------------- */

/* 4.1 Anchor Block（池的第一个逻辑块，块尾带 XXH3-32） */
#define AEFS_ANCHOR_OFF_MAGIC        0u     /* [8]  "AEFS/ANC" 小端 0x434E412F53464541（8 字节，**不含**前导斜杠） */
#define AEFS_ANCHOR_OFF_VERSION      8u     /* u32  池格式版本 = 5 */
#define AEFS_ANCHOR_OFF_BLOCK_SIZE   12u    /* u32  = 4096 */
#define AEFS_ANCHOR_OFF_SEGMENT_SIZE 16u    /* u32  = 2097152 */
#define AEFS_ANCHOR_OFF_BLOCKS_PER_SEGMENT 20u /* u32 = 512 */
#define AEFS_ANCHOR_OFF_POOL_ID      24u    /* [32] 池 AethelID */
#define AEFS_ANCHOR_OFF_MEDIA_PROFILE 56u   /* u32  AASL 档案 */
#define AEFS_ANCHOR_OFF_TOTAL_BLOCKS 60u    /* u64  池总块数（含元数据块） */
#define AEFS_ANCHOR_OFF_SEGMENT_COUNT 68u   /* u64  段总数 */
#define AEFS_ANCHOR_OFF_SSA_FIRST_BLOCK 76u /* u64  SSA 首块号 = 4 */
#define AEFS_ANCHOR_OFF_LOG_FIRST_BLOCK 84u /* u64  日志段区首块号 = 128 */
#define AEFS_ANCHOR_OFF_LOG_SEGMENTS 92u    /* u64  日志段数量 */
#define AEFS_ANCHOR_OFF_DATA_FIRST_BLOCK 100u/* u64 数据堆首块号 */
#define AEFS_ANCHOR_OFF_DATA_BLOCKS  108u   /* u64  数据堆块数 */
#define AEFS_ANCHOR_OFF_ROOT_HUB_ID  116u   /* [32] 池根枢纽 AethelID */
#define AEFS_ANCHOR_OFF_ACTIVE_SEGMENT 148u /* u64  当前活跃段序号 */
#define AEFS_ANCHOR_OFF_APPEND_CURSOR 156u  /* u64  活跃段内下一个可用块（段内相对块号） */
#define AEFS_ANCHOR_OFF_LOG_SEQUENCE 164u   /* u64  已提交日志条目计数器 */
#define AEFS_ANCHOR_OFF_BTREE_ROOT   172u   /* u64  卷清单 B+ 树根块号 */
#define AEFS_ANCHOR_OFF_BTREE_NODES  180u   /* u64  已分配 B+ 树节点总数 */
#define AEFS_ANCHOR_OFF_SEQ_SLOT     188u   /* u64  本副本的单调序号（交替提交） */
#define AEFS_ANCHOR_OFF_POOL_LABEL   196u   /* [64] UTF-8 池语义标签（如 main/pool） */
#define AEFS_ANCHOR_OFF_NAME_BYTES   260u   /* u32  池标签有效字节数 */
#define AEFS_ANCHOR_OFF_CHECKSUM     4092u  /* u32  块尾 XXH3-32（覆盖 0..4091） */
#define AEFS_ANCHOR_USED_BYTES       264u
/* 264..4092 保留写 0 */

/* 池内各结构的 magic 一律**恰好 8 字节**（不含前导斜杠），
 * 落在偏移 0x00..0x08；偏移 0x08 起是 version。
 * 早期版本用 "/AEFS/XXX"（9 字节）会与 version 字段重叠，已废止。 */
#define AEFS_POOL_MAGIC_LEN          8u
#define AEFS_MAGIC_ANCHOR            "AEFS/ANC"
#define AEFS_MAGIC_CHECKPOINT        "AEFS/CKP"
#define AEFS_MAGIC_SSA               "AEFS/SSA"
#define AEFS_MAGIC_EXTENT            "AEFS/EXT"
#define AEFS_MAGIC_VOLREG            "AEFS/VOL"

/* 池语义标签的最大字节数（落在 Anchor 的 196..260 槽位） */
#define AEFS_ANCHOR_POOL_LABEL_MAX   64u

/* 池元数据块编号（池内相对块号） */
#define AEFS_ANCHOR_BLOCK_0          0ull   /* 主 Anchor */
#define AEFS_ANCHOR_BLOCK_1          1ull   /* 备份 Anchor（交替提交） */
#define AEFS_CHECKPOINT_BLOCK_FIRST  2ull   /* 检查点环：块 2 与块 3 */
#define AEFS_CHECKPOINT_BLOCK_COUNT  2ull
/* 池级固定元数据块分布（池内相对块号）：
 *   0   主 Anchor 副本
 *   1   备份 Anchor 副本
 *   2   检查点副本 0
 *   3   检查点副本 1
 *   4   内容块区段分配表
 *   5   卷清单记录块
 *   6   保留（写 0）
 *   7   保留（写 0）
 *   8..127  SSA 摘要区（第 s 条 = 第 s 段的摘要；每块 63 条）
 * 该分布由本契约冻结，写进 Anchor 的 ssa/first/block 字段。
 * GAP/LAYOUT：AEFS.md 未定义池内元数据块编号，本实现取"全部元数据集中在
 * 池首、日志段紧随其后"的最保守解释。 */
#define AEFS_EXTENT_MAP_BLOCK        4ull   /* 内容块的区段分配表（见下） */
#define AEFS_VOLUME_RECORD_BLOCK     5ull   /* 卷清单记录块（见下） */
#define AEFS_SSA_FIRST_BLOCK         8ull   /* SSA 摘要区首块 */
#define AEFS_LOG_FIRST_BLOCK         128ull /* 池级固定元数据区的块数上界 */
#define AEFS_FIXED_META_BLOCKS       128ull /* 0..127 为池级固定元数据区 */
/* SSA 区可容纳的段数上限 =（固定元数据块数 - SSA 首块）x 每块 63 条 */
#define AEFS_SSA_PER_BLOCK           63ull
#define AEFS_SSA_MAX_SEGMENTS \
    ((AEFS_FIXED_META_BLOCKS - AEFS_SSA_FIRST_BLOCK) * AEFS_SSA_PER_BLOCK)

/* 段 0（块 0..511）承载 0..127 的池级元数据；段 0 与段 1 保留给
 * 元数据与 SSA 扩区，日志段从段 2 开始。
 * GAP/LAYOUT：AEFS.md 未定义池内段编号语义，本实现取"元数据在前、
 * 日志段紧随其后"的最保守解释，并把全部数字写进 Anchor。 */
#define AEFS_LOG_SEGMENT_FIRST_INDEX 2ull

/* 4.2 Checkpoint（检查点，块尾带 XXH3-32） */
#define AEFS_CKPT_OFF_MAGIC          0u     /* [8]  "AEFS/CKP" 小端 0x504B432F53464541（8 字节，**不含**前导斜杠） */
#define AEFS_CKPT_OFF_VERSION        8u     /* u32 */
#define AEFS_CKPT_OFF_POOL_ID        12u    /* [32] */
#define AEFS_CKPT_OFF_SEQ            44u    /* u64  检查点序号 */
#define AEFS_CKPT_OFF_ACTIVE_SEGMENT 52u    /* u64 */
#define AEFS_CKPT_OFF_APPEND_CURSOR  60u    /* u64 */
#define AEFS_CKPT_OFF_LOG_SEQUENCE   68u    /* u64 */
#define AEFS_CKPT_OFF_BTREE_ROOT     76u    /* u64 */
#define AEFS_CKPT_OFF_BTREE_NODES    84u    /* u64 */
#define AEFS_CKPT_OFF_LIVE_ENTITIES  92u    /* u64  活跃实体计数（本工具的快照统计） */
#define AEFS_CKPT_OFF_USED_LOG_BLOCKS 100u  /* u64  已用日志块计数 */
#define AEFS_CKPT_OFF_CHECKSUM       4092u  /* u32  块尾 */
#define AEFS_CKPT_USED_BYTES         108u

/* 4.2b 内容块区段分配表（EXTENT MAP）
 *
 * GAP/LAYOUT：AEFS.md 说内容存放于"数据区"，但未定义数据区的分配结构。
 * 本实现取最保守解释：在池级元数据区用 1 个块放一张定长区段表，
 * 记录"内容区已用到哪里"以及每段内容块所属的实体，便于 fsck 核对
 * 悬空内容块。表本身块尾带 XXH3-32。 */

/* 字段偏移与记录宽度统一定义在 aefs.h 的 AEFS_EXT_OFF_* / AEFS_EXT_REC_*，
 * 以免两处漂移。块尾校验和为 4092。 */

/* 4.2c 卷清单记录块（VOLUME REGISTRY）
 *
 * GAP/LAYOUT：AEFS.md §三.2 说卷清单存放在 B+ 树索引 registry.bax，
 * 但未定义节点布局。本实现取最保守解释：卷记录按固定宽度顺序存放在
 * 池级元数据区的一个整块里，读取时线性扫描；LAYOUT.md 给出了与
 * "B+ 树叶记录"完全一致的记录布局，将来换成真正的 B+ 树节点时
 * 记录本身逐字节不变（只换存放容器）。 */

/* 字段偏移与上限统一定义在 aefs.h 的 AEFS_VREG_OFF_* / AEFS_VREG_REC_MAX。 */

/* 4.3 SSA（Segment Summary Area；每个段一条 64 字节摘要） */
#define AEFS_SSA_ENTRY_SIZE          64u
#define AEFS_SSA_OFF_MAGIC           0u     /* [8] "AEFS/SSA" 小端 0x4153532F53464541（8 字节，**不含**前导斜杠） */
#define AEFS_SSA_OFF_GENERATION      8u     /* u64  段代际 */
#define AEFS_SSA_OFF_LOG_SEQUENCE    16u    /* u64  段内最后一个条目的日志序号 */
#define AEFS_SSA_OFF_USED_BLOCKS     24u    /* u64  已用块数（含 SSA 块自身） */
#define AEFS_SSA_OFF_INVALID_BLOCKS  32u    /* u64  被墓碑/覆盖失效的块数 */
#define AEFS_SSA_OFF_ENTRY_COUNT     40u    /* u64  段内日志条目数 */
#define AEFS_SSA_OFF_STATE           48u    /* u32  0 空闲 1 活跃 2 已满 3 待回收 */
#define AEFS_SSA_OFF_RESERVED        52u    /* 8 字节保留 */
#define AEFS_SSA_OFF_CHECKSUM        60u    /* u32  XXH3-32(64 字节，本字段 0 占位) */

#define AEFS_SSA_STATE_FREE          0u
#define AEFS_SSA_STATE_ACTIVE        1u
#define AEFS_SSA_STATE_FULL          2u
#define AEFS_SSA_STATE_RECLAIM       3u

/* 段内块 0 = 该段的 SSA 块；块 1..511 = 日志/数据区（"SSA 在段首"） */
#define AEFS_SEGMENT_SSA_BLOCK       0ull
#define AEFS_SEGMENT_FIRST_DATA_BLOCK 1ull
#define AEFS_SEGMENT_LAST_BLOCK      (AEFS_BLOCKS_PER_SEGMENT - 1ull) /* 511 */

/* 4.4 数据块（块尾 XXH3-32；有效载荷 4092 字节） */
#define AEFS_BLOCK_PAYLOAD_SIZE      (AEFS_BLOCK_SIZE - 4u)   /* 4092 */
#define AEFS_BLOCK_CHECKSUM_OFF      (AEFS_BLOCK_SIZE - 4u)   /* 4092 */

/* 4.5 Log Entry（日志条目头，共 72 字节，后紧跟载荷）
 *
 * 条目头宽度取 72 而不是 64：64 字节会被"magic..payload/len (32B) +
 * entity/id (32B)"正好占满，校验和字段无处安放（早期版本把它放在 60，
 * 与 entity/id 的最后 4 字节重叠，是明确的布局缺陷，已废止）。
 * 72 = 32 + 32 + 4(保留) + 4(校验和)，8 字节对齐。
 *
 * 三个数字只在这里定义一次，写入方与读取方都只能引用本常量：
 *   (1) 条目头字节数      = AEFS_LOG_HEADER_SIZE          = 72
 *   (2) 载荷首字节的偏移  = AEFS_LOG_HEADER_SIZE          = 72
 *   (3) total/len         = AEFS_LOG_HEADER_SIZE + payload/len
 * 逐字节可执行表述（与 LAYOUT.md §3.10 同一句话）：
 *   载荷写在条目第 72 字节（+0x48）起；
 *   total/len（+0x18）恒等于 72 + payload/len（+0x1C）；
 *   entry/checksum（+0x44）= XXH3-32(条目起始起 total/len 字节，其中 +0x44 置 0)。
 * 读取方**不得**用 total/len - payload/len 反推头宽，必须直接用本常量；
 * 两条不相等即为不一致（旧 64 字节头镜像），必须显式拒绝而不是错位解析。 */
#define AEFS_LOG_HEADER_SIZE         72u
/* 历史名，语义与 AEFS_LOG_HEADER_SIZE 完全相同（同一数值，不是第二处定义）。 */
#define AEFS_LOG_ENTRY_HEADER_SIZE   AEFS_LOG_HEADER_SIZE
#define AEFS_LOG_OFF_MAGIC           0u     /* [4]  字节序列 4C 4F 47 45 = "LOGE" */
#define AEFS_LOG_OFF_VERSION         4u     /* u16  = 1 */
#define AEFS_LOG_OFF_TYPE            6u     /* u8   见条目类型 */
#define AEFS_LOG_OFF_FLAGS           7u     /* u8   保留，写 0 */
#define AEFS_LOG_OFF_SEQUENCE        8u     /* u64  日志序号 */
#define AEFS_LOG_OFF_TX_ID           16u    /* u64  事务号（= 日志序号） */
#define AEFS_LOG_OFF_TOTAL_LEN       24u    /* u32  恒 = AEFS_LOG_HEADER_SIZE + payload/len */
#define AEFS_LOG_OFF_PAYLOAD_LEN     28u    /* u32  载荷字节数（= total/len - AEFS_LOG_HEADER_SIZE） */
#define AEFS_LOG_OFF_ENTITY_ID       32u    /* [32] 目标实体 AethelID（完整，不截断） */
#define AEFS_LOG_OFF_RESERVED        64u    /* [4]  保留，写 0 */
#define AEFS_LOG_OFF_CHECKSUM        68u    /* u32  XXH3-32(条目起始起 total/len 字节；本字段置 0 后计算) */
#define AEFS_LOG_MAGIC_U32           0x45474F4Cu   /* "LOGE" 小端 */

/* 载荷块 0 的公共前缀（"载荷头"，352 字节），其后紧跟 1 条 256 字节的
 * 实体记录，再其后是该条目携带的内联数据。
 * 本工具只用其中前 96 字节；其余为规范未定义字段，写 0 并参与校验，
 * 运行期实现只需忽略它们即可保持字节兼容。 */
#define AEFS_PAY_OFF_PARENT_ID       0u     /* [32] 父枢纽 AethelID */
#define AEFS_PAY_OFF_SELF_ID         32u    /* [32] 实体自身 AethelID */
#define AEFS_PAY_OFF_KIND            64u    /* u8   实体种类 */
#define AEFS_PAY_OFF_NAME_BYTES      65u    /* u8   名字有效字节数（<=255） */
#define AEFS_PAY_OFF_UNUSED          66u    /* [2]  保留 */
#define AEFS_PAY_OFF_SIZE_BYTES      68u    /* u64  实体字节数 */
#define AEFS_PAY_OFF_CONTENT_BLOCKS  76u    /* u64  内容块数 */
#define AEFS_PAY_OFF_FIRST_BLOCK     84u    /* u64  内容首块（池内相对块号） */
#define AEFS_PAY_OFF_RESERVED        92u    /* [4]  保留 */
#define AEFS_PAY_OFF_NAME            96u    /* [64] UTF-8 名字（NUL 填充） */
#define AEFS_PAY_OFF_RESERVED2       160u   /* [192] 保留写 0 */
#define AEFS_PAY_HEADER_SIZE         352u   /* 96 + 64 + 192 */
#define AEFS_PAY_ENTITY_REC_OFF      352u   /* 紧随其后的 256 字节实体记录 */
#define AEFS_PAY_INLINE_DATA_OFF     608u   /* 608 = 352 + 256，内联数据起点 */

/* 实体种类 */
#define AEFS_KIND_HUB                1u     /* 枢纽（容器） */
#define AEFS_KIND_ENTITY             2u     /* 数字实体（数据） */
#define AEFS_KIND_VOLUME             3u     /* 卷容器 */

/* 日志条目类型 */
#define AEFS_LOG_TYPE_NONE           0u
#define AEFS_LOG_TYPE_INLINE         1u     /* 小文件： Nexus + 实体 + 内联数据 打包 */
#define AEFS_LOG_TYPE_CONTENT        2u     /* 大文件内容块 */
#define AEFS_LOG_TYPE_TOMBSTONE      3u     /* 墓碑（删除） */
#define AEFS_LOG_TYPE_BOOTSTRAP      4u     /* 池根枢纽（format 时写入） */
#define AEFS_LOG_TYPE_VOLUME         5u     /* 新建卷容器 */

/* 4.6 卷清单 B+ 树节点（registry 索引；每节点占 1 个 4KB 块）
 *
 * GAP/LAYOUT：AEFS.md 只说"卷清单 B+ 树索引 (registry.bax)"，未给阶数、
 * 键宽、记录宽、节点布局。本实现取最保守解释并全部落在盘上：
 *   - 键 = 32 字节 AethelID（与 AEFS.md"寻址只识别 AethelID"一致）；
 *   - 节点容量由 4092 字节载荷反推（见下），不假设 32 阶；
 *   - 卷记录固定 168 字节：32 主名 + 32 上级卷 + 64 标签 + 4 标签长
 *     + 24 别名 + 4 别名长 + 8 属性 = 168。
 * 4092 - 576(节点头) = 3516；3516 / 168 = 20（余 156）。
 * 因此扇出 = 20，记录区 = 20 * 168 = 3360 字节，块内用 576+3360 = 3936，
 * 余下 156 字节保留写 0，校验和在块尾 4092。 */

#define AEFS_BTREE_MAGIC             0x4E545242u  /* "BRTN" 小端 */
#define AEFS_BTREE_KEY_SIZE          32u
#define AEFS_BTREE_REC_SIZE          168u
#define AEFS_BTREE_FANOUT            20u
#define AEFS_BTREE_ORDER             AEFS_BTREE_FANOUT  /* 实际阶数，别名 */

#define AEFS_BTREE_OFF_MAGIC         0u    /* u32 */
#define AEFS_BTREE_OFF_VERSION       4u    /* u16  1 */
#define AEFS_BTREE_OFF_LEVEL         6u    /* u16  0 = 叶 */
#define AEFS_BTREE_OFF_KEY_COUNT     8u    /* u16  本节点记录数 */
#define AEFS_BTREE_OFF_FLAGS         10u   /* u16  位0 = 根 */
#define AEFS_BTREE_OFF_POOL_ID       12u   /* [32] 所属池 AethelID */
#define AEFS_BTREE_OFF_NEXT          44u   /* u64  叶链下一节点（块号，0 = 无） */
#define AEFS_BTREE_OFF_NODE_NO       52u   /* u64  本节点自身的块号（自证） */
#define AEFS_BTREE_OFF_RESERVED      60u   /* [4]  写 0 */
#define AEFS_BTREE_OFF_KEYS          64u   /* [32 x 20] = 640 字节（键数组） */
#define AEFS_BTREE_OFF_RECORDS       704u  /* [168 x 20] = 3360 字节（记录区） */
#define AEFS_BTREE_USED_BYTES        4064u /* 704 + 3360 */
#define AEFS_BTREE_OFF_CHECKSUM      4092u /* u32 块尾 XXH3-32（覆盖 0..4091） */
/* 4064..4092 保留写 0（28 字节） */

/* 卷记录（AEFS_BTREE_REC_SIZE = 168 字节）字段表
 * ---------------------------------------------------------------------------
 * 偏移  宽   字段               说明
 * 0     32   卷 AethelID        卷的绝对物理身份
 * 32    32   上级卷 AethelID     0 = 直属池（卷中卷时非 0）
 * 64    64   语义标签           卷名（UTF-8，NUL 填充）
 * 128   4    标签字节数
 * 132   24   别名               >:别名 指向本卷
 * 156   4    别名字节数
 * 160   8    属性位             bit0 = 安全擦除候选（见 AEFS.md §三.2.1）
 * --------------------------------------------------------------------------- */
#define AEFS_VREC_OFF_ID             0u
#define AEFS_VREC_OFF_PARENT_ID      32u
#define AEFS_VREC_OFF_LABEL          64u
#define AEFS_VREC_OFF_LABEL_BYTES    128u
#define AEFS_VREC_OFF_ALIAS          132u
#define AEFS_VREC_OFF_ALIAS_BYTES    156u
#define AEFS_VREC_OFF_FLAGS          160u
#define AEFS_VREC_LABEL_MAX          64u
#define AEFS_VREC_ALIAS_MAX          24u
#define AEFS_VREC_FLAG_EPHEMERAL     0x1ull  /* 0000-0002 系 / FFFF 系临时卷 */

/* --------------------------------------------------------------------------
 * 5. GPT（标准 UEFI 分区表，配置 A 的"边界压缩"载体）
 *
 * 这里只放本工具真正需要读写的字段偏移。GPT 是业界既有格式，
 * 本工具不发明任何东西，只按 UEFI 规范写标准字节。
 * -------------------------------------------------------------------------- */

#define GPT_SIGNATURE             "EFI PART"
#define GPT_SIGNATURE_LEN         8u
#define GPT_HEADER_SIZE           92u   /* GPT 头规范长度 */
#define GPT_HEADER_OFF_REVISION   8u
#define GPT_HEADER_OFF_HEADER_SIZE 12u
#define GPT_HEADER_OFF_CRC32      16u
#define GPT_HEADER_OFF_RESERVED   20u
#define GPT_HEADER_OFF_CURRENT_LBA 24u
#define GPT_HEADER_OFF_BACKUP_LBA 32u
#define GPT_HEADER_OFF_FIRST_USABLE 40u
#define GPT_HEADER_OFF_LAST_USABLE 48u
#define GPT_HEADER_OFF_DISK_ID    56u   /* 16 字节 GPT GUID（介质本身的既有格式，  */
                                        /* 不是 AethelID；ADL 的 AethelID 才是身份）*/
#define GPT_HEADER_OFF_ENTRIES_LBA 72u
#define GPT_HEADER_OFF_ENTRY_COUNT 80u
#define GPT_HEADER_OFF_ENTRY_SIZE 84u
#define GPT_HEADER_OFF_ENTRIES_CRC32 88u
#define GPT_HEADER_DISK_ID_SIZE   16u

#define GPT_ENTRY_OFF_TYPE_GUID   0u
#define GPT_ENTRY_OFF_UNIQUE_GUID 16u
#define GPT_ENTRY_OFF_FIRST_LBA   32u
#define GPT_ENTRY_OFF_LAST_LBA    40u
#define GPT_ENTRY_OFF_ATTRIBUTES  48u
#define GPT_ENTRY_OFF_NAME        56u   /* 72 字节 UTF-16LE */

/* ESP 分区类型 GUID（业界既有 GUID，非 AethelID）:
 * C12A7328-F81F-11D2-BA4B-00A0C93EC93B，按 GPT 的混合字节序落盘 */
#define GPT_TYPE_ESP_BYTES \
    { 0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, \
      0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B }

#endif /* AEFS_LAYOUT_H */
