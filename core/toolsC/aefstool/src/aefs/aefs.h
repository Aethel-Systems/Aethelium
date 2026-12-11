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
/* aefs.h -- AEFS 存储池：Anchor / Checkpoint / SSA / Log Entry / 实体与枢纽
 *
 * 盘上布局权威定义见 aefs_layout.h 与 LAYOUT.md。
 *
 * 术语纪律：卷（Volume）、枢纽（Nexus）、数字实体（Digital Entity）、
 * 存储池（Pool）、起源锚点（Origin Anchor `>|`）、段（Segment）、
 * 日志条目（Log Entry）、墓碑（Tombstone）、检查点（Checkpoint）、
 * 段摘要区（SSA）。不使用任何 Unix 概念词。 */

#ifndef AEFSTOOL_AEFS_H
#define AEFSTOOL_AEFS_H

#include "common/aethelid.h"
#include "disk/adl.h"
#include "disk/blockio.h"
#include "disk/layout.h"

/* ---- 池内实体种类与记录结构 ---- */

/* 盘上实体记录（256 字节，块尾 XXH3-32） */
#define AEFS_ENT_REC_SIZE          256u
#define AEFS_ENT_OFF_MAGIC         0u    /* u32  "ENT/" 小端（= 0x2F544E45，见 aefs.c；实际 4 字节，**不含** "/AEFS/" 前缀） */
#define AEFS_ENT_OFF_VERSION       4u    /* u16  */
#define AEFS_ENT_OFF_KIND          6u    /* u8   1 枢纽 2 数字实体 3 卷 */
#define AEFS_ENT_OFF_FLAGS         7u    /* u8   见下 */
#define AEFS_ENT_OFF_ID            8u    /* [32] 实体 AethelID */
#define AEFS_ENT_OFF_PARENT_HUB    40u   /* [32] 父枢纽 AethelID（起源锚点直属为 0） */
#define AEFS_ENT_OFF_BODY_VOL      72u   /* [32] 实体物理身体所在卷 AethelID */
#define AEFS_ENT_OFF_NAME          104u  /* [64] 名字 */
#define AEFS_ENT_OFF_NAME_BYTES    168u  /* u32  */
#define AEFS_ENT_OFF_SIZE_BYTES    172u  /* u64  内容字节数 */
#define AEFS_ENT_OFF_CONTENT_BLOCKS 180u /* u64  内容块数 */
#define AEFS_ENT_OFF_FIRST_BLOCK   188u  /* u64  内容首块（池内块号） */
#define AEFS_ENT_OFF_INLINE_BYTES  196u  /* u64  随实体记录内联的字节数 */
#define AEFS_ENT_OFF_CREATED       204u  /* u64  创建时间（纳秒，宿主时钟/AethelOS 纪元） */
#define AEFS_ENT_OFF_MODIFIED      212u  /* u64  修改时间 */
#define AEFS_ENT_OFF_TX            220u  /* u64  产生本记录的日志序号 */
#define AEFS_ENT_OFF_RESERVED      228u  /* [24] 保留写 0 */
#define AEFS_ENT_OFF_CHECKSUM      252u  /* u32  块尾 XXH3-32 */

#define AEFS_ENT_FLAG_TOMBSTONE    0x01u
#define AEFS_ENT_FLAG_INLINE       0x02u
#define AEFS_ENT_FLAG_EPHEMERAL    0x04u

/* 盘上枢纽连接记录（192 字节，块尾 XXH3-32）。它把"父枢纽 + 名字"钉到
 * "子实体 AethelID"，是名字到身份的唯一定序映射（B+ 树的可核对替身，
 * 见 STATUS.md 的设计缺口登记）。 */
#define AEFS_LNK_REC_SIZE          192u
#define AEFS_LNK_OFF_MAGIC         0u    /* u32  "LNK/" 小端（= 0x2F4B4E4C，见 aefs.c；实际 4 字节，**不含** "/AEFS/" 前缀） */
#define AEFS_LNK_OFF_VERSION       4u    /* u16 */
#define AEFS_LNK_OFF_STATE         6u    /* u8   1 存活 2 墓碑 */
#define AEFS_LNK_OFF_RESERVED0     7u    /* u8 */
#define AEFS_LNK_OFF_PARENT_HUB    8u    /* [32] 父枢纽 AethelID */
#define AEFS_LNK_OFF_CHILD         40u   /* [32] 子实体 AethelID */
#define AEFS_LNK_OFF_NAME          72u   /* [64] 子实体在父枢纽下的名字 */
#define AEFS_LNK_OFF_NAME_BYTES    136u  /* u32 */
#define AEFS_LNK_OFF_CHILD_KIND    140u  /* u8 */
#define AEFS_LNK_OFF_RESERVED1     141u  /* [7] 保留写 0 */
#define AEFS_LNK_OFF_BODY_VOL      148u  /* [32] 子实体身体所在卷 */
#define AEFS_LNK_OFF_TX            180u  /* u64 */
#define AEFS_LNK_OFF_CHECKSUM      188u  /* u32 块尾 */

#define AEFS_LNK_STATE_LIVE        1u
#define AEFS_LNK_STATE_TOMBSTONE   2u

/* ---- 卷记录（B+ 树叶记录 / 也可独立落盘） ---- */
#define AEFS_VOL_REC_SIZE          AEFS_BTREE_REC_SIZE   /* 168 */

/* ---- 内容块区段记录（落在池级区段分配表块内） ---- */
#define AEFS_EXT_REC_SIZE          56u
#define AEFS_EXT_REC_OFF_OWNER     0u    /* [32] 拥有者实体 AethelID */
#define AEFS_EXT_REC_OFF_FIRST     32u   /* u64  首块（池内块号） */
#define AEFS_EXT_REC_OFF_BLOCKS    40u   /* u64  块数 */
#define AEFS_EXT_REC_OFF_TX        48u   /* u64  产生它的日志序号 */

/* ---- 池级区段分配表块的头部偏移 ---- */
#define AEFS_EXT_OFF_MAGIC_       0u    /* [8] "AEFS/EXT"（8 字节，**不含**前导斜杠） */
#define AEFS_EXT_OFF_VERSION_     8u    /* u32 */
#define AEFS_EXT_OFF_NEXT_FREE_   12u   /* u64 下一个未分配的内容块 */
#define AEFS_EXT_OFF_USED_BLOCKS_ 20u   /* u64 已分配内容块总数 */
#define AEFS_EXT_OFF_REC_COUNT_   28u   /* u32 已登记区段数 */
#define AEFS_EXT_OFF_RESERVED_    32u   /* 到 40 保留，写 0 */
#define AEFS_EXT_OFF_REC_OFF_     40u   /* 区段记录数组起点 */
#define AEFS_EXT_OFF_CHECKSUM_    4092u /* u32 块尾 */

#define AEFS_EXT_REC_MAX \
    ((AEFS_BLOCK_PAYLOAD_SIZE - AEFS_EXT_OFF_REC_OFF_) / AEFS_EXT_REC_SIZE)  /* 72 */

/* ---- 池级卷清单块的头部偏移 ---- */
#define AEFS_VREG_OFF_MAGIC_      0u
#define AEFS_VREG_OFF_VERSION_    8u
#define AEFS_VREG_OFF_COUNT_      12u
#define AEFS_VREG_OFF_REC_OFF_    24u
#define AEFS_VREG_OFF_CHECKSUM_   4092u
#define AEFS_VREG_REC_MAX     ((AEFS_BLOCK_PAYLOAD_SIZE - AEFS_VREG_OFF_REC_OFF_) / AEFS_VOL_REC_SIZE) /* 24 */

/* ---- 检查点记录 ---- */
typedef struct {
    u64 seq;
    u64 active_segment_index;
    u64 append_cursor;
    u64 log_sequence;
    u64 btree_root;
    u64 btree_nodes;
    u64 live_entities;
    u64 used_log_blocks;
} AefCheckpoint;

/* ---- 枢纽连接记录（Nexus Link）：把"父枢纽 + 名字"钉到"子实体 AethelID" ---- */
typedef struct AefLinkRec {
    AethelId parent_hub;
    AethelId child;
    char     name[65];
    u32      name_bytes;
    u8       child_kind;
    u8       state;             /* 1 存活 2 墓碑 */
    AethelId body_vol;
    u64      tx;
} AefLinkRec;

void aef_lnk_serialize(const AefLinkRec *l, u8 out[AEFS_LNK_REC_SIZE]);
int  aef_lnk_deserialize(const u8 *in, AefLinkRec *l, char *err, size_t errlen);

/* ---- 卷清单记录（AEFS.md §三.2 的 registry 记录；本契约冻结其字段宽度） ---- */
typedef struct {
    AethelId id;                                   /* 卷 AethelID（绝对身份） */
    AethelId parent_id;                            /* 上级卷；全 0 = 直属池 */
    char     label[AEFS_VREC_LABEL_MAX + 1];       /* 语义标签（卷名） */
    u32      label_bytes;
    char     alias[AEFS_VREC_ALIAS_MAX + 1];       /* 别名软指针 */
    u32      alias_bytes;
    u64      flags;
    int      used;
} AefVolumeRec;

/* ---- 池句柄 ---- */
typedef struct {
    Image   *im;
    DiskGeom geom;
    u64      pool_first_lba;      /* 池首 LBA */
    u64      pool_blocks;         /* 池总块数 */
    u64      partition_start;     /* 池所属 ADL 分区项 start/lba */
    u64      partition_end;
    u32      partition_index;     /* ADL 分区表项下标 */

    AethelId pool_id;
    AethelId root_hub_id;
    char     pool_label[65];
    u32      media_profile;

    u64      active_segment_index; /* 池内段序号（0 与 1 为元数据段） */
    u64      append_cursor;        /* 活跃段内下一个可用块（段内相对，从 1 起） */
    u64      log_sequence;
    u64      checkpoint_block;     /* 本句柄使用的检查点块（2 或 3，交替） */
    u64      log_segments;
    u64      segment_count;
    u64      btree_root;
    u64      btree_nodes;

    u32      anchor_seq_0;         /* Anchor 副本 0 的序号 */
    u32      anchor_seq_1;         /* Anchor 副本 1 的序号 */
    int      anchor0_ok;           /* 打开时副本 0 是否通过校验 */
    int      anchor1_ok;           /* 打开时副本 1 是否通过校验 */
    int      checkpoint_uses_first;
    u64      checkpoint_seq;
    u64      checkpoint_at_block;

    /* 内容块区段分配表（池级元数据块 AEFS_EXTENT_MAP_BLOCK） */
    u64      ext_next_free;        /* 下一个未分配的内容块（池内块号） */
    u64      ext_used_blocks;      /* 已分配内容块总数 */
    struct AefExtent *exts;
    size_t   ext_count, ext_cap;

    /* 卷清单（池级元数据块 AEFS_VOLUME_RECORD_BLOCK） */
    AefVolumeRec *vols;
    size_t   vol_count, vol_cap;

    /* 内存目录（打开时由日志重建；仅用于查询，权威在介质） */
    struct AefEntity  *ents;
    size_t            ent_count, ent_cap;
    struct AefLinkRec *links;
    size_t            link_count, link_cap;
    u64               live_entities;
    u64               log_entries_seen;
    u64               log_blocks_used;
} AefPool;

typedef struct AefEntity {
    AethelId id;
    AethelId parent_hub;
    AethelId body_vol;
    char     name[65];
    u32      name_bytes;
    u8       kind;
    u8       flags;
    u64      size_bytes;
    u64      content_blocks;
    u64      first_block;      /* 池内块号（内容起始）或者内联时指向持有它的段 */
    u64      inline_bytes;
    u64      tx;
} AefEntity;

typedef struct AefExtent {
    AethelId owner;        /* 拥有这些内容块的实体/卷 */
    u64      first_block;  /* 池内块号 */
    u64      blocks;
    u64      tx;           /* 产生它的日志序号 */
} AefExtent;

/* 供 format 场景构造 Anchor Block 的字节（不写盘，只序列化）。
 * cursor 是活跃段内的追加游标，seq_slot 是本副本的单调序号。 */
void aef_anchor_build_for_format(const AefPool *p, u64 seq_slot, u64 cursor,
                                 u8 out[AEFS_BLOCK_SIZE]);

/* ---- 打开 / 关闭 ---- */
/* 打开镜像上的某个 AEFS 池（按 ADL 分区表项下标）。校验 Anchor 与 Checkpoint。 */
AefPool *aef_pool_open(const char *img_path, const char *pool_label_or_null,
                       char *err, size_t errlen);
void     aef_pool_close(AefPool *p);

/* 扫描全池日志，重建内存目录；返回 0 表示发现不一致（err 说明） */
int aef_pool_load(AefPool *p, char *err, size_t errlen);

/* ---- 查询 ---- */
AefEntity *aef_entity_by_id(AefPool *p, const AethelId *id);
AefEntity *aef_entity_by_name(AefPool *p, const AethelId *parent_hub, const char *name);
AefLinkRec *aef_link_by_name(AefPool *p, const AethelId *parent_hub, const char *name);
size_t     aef_children_of(AefPool *p, const AethelId *hub, AefLinkRec **out);

void aef_vrec_zero(AefVolumeRec *v);
void aef_vrec_serialize(const AefVolumeRec *v, u8 out[AEFS_VOL_REC_SIZE]);
int  aef_vrec_deserialize(const u8 in[AEFS_VOL_REC_SIZE], AefVolumeRec *v,
                          char *err, size_t errlen);
AefVolumeRec *aef_volume_by_label(AefPool *p, const char *label);
AefVolumeRec *aef_volume_by_id(AefPool *p, const AethelId *id);
size_t aef_volumes(AefPool *p, AefVolumeRec **out);
/* 直接从池级卷清单块读取全部卷记录（权威来源，不依赖日志重建） */
int aef_volume_registry_load(AefPool *p, char *err, size_t errlen);
/* 把一条卷记录追加进池级卷清单块 */
int aef_volume_registry_append(AefPool *p, const AefVolumeRec *v, char *err, size_t errlen);

/* ---- 写入（全部顺序追加 + 日志条目化；删除写墓碑） ---- */
int aef_write_entity(AefPool *p, const AethelId *parent_hub, const char *name,
                     u8 kind, const AethelId *body_vol,
                     const u8 *content, u64 content_len,
                     const AethelId *preferred_id,
                     AethelId *out_id, char *err, size_t errlen);
int aef_write_tombstone(AefPool *p, const AethelId *parent_hub, const AethelId *child,
                        char *err, size_t errlen);
int aef_write_volume(AefPool *p, const AefVolumeRec *v, char *err, size_t errlen);

/* 读取一个实体的内容（拼接内联与内容块）。out 由调用方释放。 */
int aef_read_entity(AefPool *p, const AefEntity *e, u8 **out, u64 *out_len,
                    char *err, size_t errlen);

/* ---- 一致性检查 ---- */
typedef struct {
    int  anchor0_ok, anchor1_ok;
    int  checkpoint_ok;
    int  ssa_ok;
    int  blocks_checked;
    u64  blocks_bad;
    u64  ssa_entries_bad;
    u64  entities_bad;
    u64  links_bad;
    u64  orphans;               /* 未提交/悬空的日志条目 */
    u64  tombstones;
    u64  live_entities;
    u64  log_bytes;
    u64  content_bytes;
    u64  content_blocks;
    int  reports;               /* 报告条数 */
} AefsReport;

/* 全池一致性检查。img_path 由本函数自行以只读方式打开；
 * g 可为 NULL（此时仅由 ADL 头部字段推出池几何，需要 img_path 的 ADL 可读）。 */
int aefs_check(const char *img_path, const DiskGeom *g, u32 adl_index,
               u64 part_start, u64 part_end,
               AefsReport *rep, char *err, size_t errlen, int json);

/* 小工具 */
u64 aef_pool_block_lba(const AefPool *p, u64 pool_block);
/* 池内块号 -> 镜像内绝对逻辑块地址（4096B 单位），用于 dump/fsck 输出 */
u64 aef_pool_block_abs(const AefPool *p, u64 pool_block);

/* Anchor / Checkpoint 的当前指针（供 dump 输出位置与结论） */
typedef struct {
    int  anchor0_ok, anchor1_ok;
    u32  anchor_seq_0, anchor_seq_1;   /* 只用低 32 位展示 */
    u64  active_segment_index;
    u64  append_cursor;
    u64  log_sequence;
    u64  segment_count, log_segments;
    int  checkpoint_ok;
    u64  checkpoint_block;             /* 最近一次提交使用的检查点块 */
    u64  checkpoint_seq;
} AefLocations;
void aef_pool_locations(const AefPool *p, AefLocations *out);
/* 只读校验：把一块字节按 Anchor 解析（不改状态）。成功返回 1 并回填序号。 */
int  aef_anchor_verify(const u8 blk[AEFS_BLOCK_SIZE], AefPool *scratch,
                       u64 *seq_slot, char *err, size_t errlen);
/* 只读校验：读并解析池内某个 Checkpoint 块（不改状态）。 */
int  aef_checkpoint_verify_at(AefPool *p, u64 *block_io, u64 *seq_out);

#endif /* AEFSTOOL_AEFS_H */
