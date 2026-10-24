# aefstool — AethelOS 宿主侧磁盘工具

直接操作磁盘镜像文件（`.img` / 裸镜像 `.iso`）的宿主侧命令行工具，**不需要在宿主上做任何接入**。
形态与易用性对齐 `mtools` / `gdisk`。

- 语言：**纯 C11**，除 libc 外**无依赖**
- 产物：`Aethelium/build/output/aefstool`
- 构建：`make aefstool`（或 `make tools` / `make all`）

## 权威依据

| 文档 | 作用 |
| :--- | :--- |
| `AethelOS/docs/design/AEFS.md` | 设计权威（288 行） |
| `AethelOS/docs/AEFS-LAYOUT.md` | 字节级契约 v1：物理几何 / ADL 头 / 分区表 / 引导链 |
| `aefstool/LAYOUT.md` | **本文档**：池内部结构（Anchor / Checkpoint / SSA / 日志条目 / 实体 / 卷 / 区段表）的位级冻结 |
| `AethelOS/docs/MAINLINE.md` | 工程约定与术语禁令（D-27…D-53） |

`tests/check-layout.sh` 会**机器核对** `LAYOUT.md` 与头文件 `include/aefs_layout.h` + `src/aefs/aefs.h` 的每一个偏移，
三者不允许漂移。

## 命令一览

```
aefstool format  <img> [--size-mb N] [--esp-mb N] [--pool-mb N] [--label <池名>] [--force] [--seed N] [--json]
aefstool mkpool  <img> --label <池名> [--size-mb N] [--from-mb N] [--media-profile P] [--seed N] [--json]
aefstool mkvol   <img> --pool <池名> --label <卷名> [--alias <别名>] [--parent <上级卷>] [--seed N] [--json]
aefstool ls      <img> [<路径>] [--long] [--blocks] [--json]
aefstool cp      <img> <宿主文件> <AEFS路径> [--force] [--json]
aefstool cp      <img> <AEFS路径> <宿主文件> --to-host [--json]
aefstool rm      <img> <AEFS路径> [--json]
aefstool mkdir   <img> <AEFS路径> [--json]
aefstool cat     <img> <AEFS路径>
aefstool info    <img> [--json]
aefstool info    --minimal [--esp-mb N] [--json]
aefstool dump    <img> --json [<out.json>]
aefstool fsck    <img> [--repair] [--json]
aefstool bake    <img> <manifest> [--json]
```

**每条命令都有 `--help`。**

## 路径语法

按 `AEFS-LAYOUT.md` P7 的规范形态（`-` 是唯一路径推进手段）：

```
>|                                  起源锚点（内存合成，非磁盘）
>|-main/pool                        存储池（'/' 是普通字符，池名可含 /）
>|-main/pool->:SYS                  进入卷 SYS（"->" = '-' 递进 + '>' 卷标识符）
>:SYS-CORE-config-system.regf       卷内推进（简写形态）
>:SYS-CORE-kernel.aki               卷中卷（简写形态）
>|-main/pool->:SYS-CORE-kernel.aki  卷中卷（绝对形态）
```

- **`>:SYS->:CORE-...` 是已废止的冗余写法**；本工具遇到时**显式报错**，绝不静默接受。
- 名字里**禁止下划线**（AethelOS 命名规范），工具会拒绝。
- `-` 同时是推进符和名字里的合法字符（如 `config-system.regf`）。纯语法无法消歧，
  因此解析按语义：**尽量把每一段当枢纽逐级下沉；某一段找不到时，把剩余部分用 `-` 拼成实体名再查一次**；
  两步都不成立才报"找不到"。`cp` / `mkdir` 的父路径切分用同一策略。

## 盘布局（配置 A：运行时系统盘）

```
LBA 0            保护性 MBR
LBA 1            主 GPT 头部（声明逻辑终点 M；last_usable_lba = M-33）
LBA 2..33        主 GPT 分区项数组（128 x 128B）
LBA 34..M-33     ESP（FAT32）
LBA M-32..M-1    备份 GPT 分区项数组
LBA M            备份 GPT 头部（MyLBA = M、AlternateLBA = 1）
LBA M+1          主 ADL 头部
LBA M+2..M+281   主 Aethel 分区表（128 项 x 1120B = 280 扇区）
LBA M+282..      首个 AEFS 存储池
LBA Last-280..Last-1 备份 Aethel 分区表
LBA Last         备份 ADL 头部
```

扇区 512B / AEFS 块 4096B / 段 2 MiB。**池首保证 4KB 对齐**。
`M` 的权威来源是主 GPT 头的 `AlternateLBA`，因此读取路径与 `--esp-mb` 的取值无关。

## 最小镜像尺寸（由布局推导，不是硬编码）

```
aefstool info --minimal [--esp-mb N]
```

会打印**推导过程**：`保护性 MBR 1 + 主 GPT 头 1 + 主 GPT 表 32 + ESP N 扇区 + 备份 GPT 表 32
+ 备份 GPT 头 1 + 主 ADL 头 1 + 主 Aethel 表 280 + 池(>= 3 段) + 备份 Aethel 表 280 + 备份 ADL 头 1`，
再把 `M` 向上取到使池首 4KB 对齐。

**ESP 下限 34 MiB 来自 FAT32 本身**（要求簇数 ≥ 65525，簇最小 512B），不是我们的选择。
默认 ESP 64 MiB。

| ESP | 最小镜像 |
| ---: | ---: |
| 34 MiB（下限） | **41 MiB** |
| 64 MiB（默认） | **71 MiB** |

`format` 会拒绝小于推导值的 `--size-mb`，并打印完整推导。

## 数据组织（AEFS.md 的日志结构）

- **写入**全部是"顺序追加 + 日志条目化"：`预留块 → 写块 → fsync → 更新 SSA → fsync →
  更新 Checkpoint → fsync → 更新 Anchor（提交点）→ fsync`。
- **小文件（≤ 8192 字节）** 打包进单条日志条目（`AEFS.md` §五.1）：
  条目头 72B ‖ 载荷头 352B ‖ 实体记录 256B ‖ 内联数据。
- **大文件** 先落连续的**内容块**（每块 4096B、块尾 4B 是 XXH3-32），再落日志条目指向它们。
- **删除**只追加**墓碑**（Tombstone）日志条目，**绝不物理擦除**（`AEFS.md` §五.2）。
- **覆盖**同样是"先写墓碑、再追加新条目"，不改写旧数据。
- 每个块、每条 SSA 摘要、每条日志条目、每个实体/连接记录都带 **XXH3-32**。
- 池内结构（Anchor / Checkpoint / SSA / 区段表 / 卷清单 / 实体 / 连接 / 日志条目）的
  逐字段偏移见 **`LAYOUT.md`**。

## 校验和口径

```
XXH3-32(x) := (u32) XXH3-64(x)        # 规范 XXH3-64，无 seed
```

**把校验和字段本身按 0 参与哈希，对整个结构算一次。** 被哈希的字节数逐类写死在 `LAYOUT.md` §4.2。

自实现与 **xxHash v0.8.2 的 `XXH3_64bits` 逐位等价**：
`tests/xxh3-vectors.txt` 固化了官方 `xxhash` Python 模块 3.6.0 产出的期望值
（长度 **0..513 每一个** + 1024/4092/8192 + ADL 头/分区表项/块尾三种形态 + 官方公开 64 位向量）。
向量**编译进二进制**，不依赖运行期是否装了 python 库。
工具**每次启动都跑自检**，自检不过就拒绝做任何事。

**GPT 头/表用的是标准 CRC32**（UEFI 规范既有格式，不是 AEFS 的校验和）。

## `bake` 清单驱动批量注入

文本，UTF-8，**行序即执行序**；`#` 起注释；空行忽略。每行 `<动作> <AEFS路径> [<宿主文件>]`：

| 动作 | 含义 | 额外参数 |
| :--- | :--- | :--- |
| `hub` | 创建枢纽（容器） | 无 |
| `entity` | 注入数字实体（**允许覆盖**：bake 语义是"装配到期望状态"） | `<宿主文件>` 必填 |
| `volume` | 保留；请改用 `aefstool mkvol` | — |
| `remove` | 追加墓碑删除 | 无 |

任一行失败即整体非零退出并指出**行号与原因**。

```
# aefstool bake 清单示例
hub    >:SYS-CORE
entity >:SYS-CORE-BOOTAE.reg          build/output/BOOTAE.reg
entity >:SYS-CORE-Entry.aki           build/output/Entry.aki
hub    >:SYS-CORE-logs
entity >:SYS-CORE-logs-audit.journal  build/output/audit.journal
```

## `dump --json`（与运行期实现交叉验证）

`dump` 输出**机器可读的完整结构转储**：GPT 判定的 M、ADL 头全字段、全部有效分区表项全字段、
每个池的 Anchor/Checkpoint 位置与校验结果、每个卷的 Æ-Node 位置、
每个实体的 AethelID / 大小 / 数据块 LBA 列表。

**用途**：运行期 AEFS 读取器对同一张镜像产出自己的转储，两份 JSON 必须一致 ——
这是保证"宿主工具与运行期字节兼容"的唯一手段。schema 见 `LAYOUT.md` §7。

## 安全与幂等

- `format` **拒绝覆盖已含 ADL 的镜像**（探测主 GPT 头的 `AlternateLBA` 定位 ADL 头，
  因此与 ESP 大小无关），除非显式 `--force`。
- `mkpool` 写入第一个空表项，**主表与备份表同时写入**，已有表项一字不动；
  空间不足或与已有分区重叠时**显式报错**（不会改写已有分区）。
- `cp` **写入即验证**：写完立刻重新打开池、按同一路径解析并逐字节比对；
  不一致就报错并非零退出（"绝不静默"）。
- `fsck` **任何**校验和不符/结构不一致都返回退出码 **2**；纯提示带 `INFO:` 前缀，
  且不计入不一致。`--repair` 目前不写任何东西（见 `STATUS.md`），因此有损坏时退出码照样非零。
- 所有随机 AethelID 都可由 `--seed N` 决定，同一命令序列产出同一镜像。

## 测试

```sh
make aefstool-test                 # 等价于 AEFSTOOL=... sh tests/run_tests.sh
AEFSTOOL=<路径> sh tests/run_tests.sh
```

| 脚本 | 作用 |
| :--- | :--- |
| `tests/run_tests.sh` | 54 项端到端测试：往返、边界尺寸、损坏检出、路径语法、JSON、bake、布局一致性 |
| `tests/mutation-check.sh` | 变异校验：证明测试**确实能检出**错误实现（在源码**副本**上做，绝不改仓库文件） |
| `tests/check-layout.sh` | 核对 `LAYOUT.md` 与头文件的每一个偏移 |
| `tests/xxh3-vectors.txt` | 固化的 XXH3 期望值（官方 xxhash 3.6.0 产出） |

## 依赖

**无外部依赖**（除 libc）。ESP 的 FAT32 由本工具**自己写**（引导扇区 + FSInfo + 两份 FAT + 根目录），
不调用 `mformat` / `mkfs.fat` / `sgdisk`。

## 限制与未做的部分

见 **`STATUS.md`**（诚实登记，不粉饰）。
