# regtool —— AethelOS 注册表宿主侧工具（`.reg` 文本 ⇄ `regf` 二进制 Hive）

`regtool` 是 `aefstool` 的**兄弟工具**（同属 `core/toolsC/`，但**完全独立**：
不改 `aefstool` 的任何一个文件，也不与它共写产物目录 —— `MAINLINE.md` D-72）。

它是 `docs/MAINLINE.md` **D-59** 两份注册表中**二进制那一份**的产出者：
把设计 §6.1 的 `.reg` 文本编译成 `>:SYS-CORE-config-system.regf`（`regf` Hive），
再由 `aefstool cp` 注入 AEFS。运行期读取器只吃"内存缓冲 + 长度"，与磁盘无关。

```
regtool compile <in.reg> <out.regf> [--seed N]   文本 -> 二进制
regtool dump    <in.regf>                        二进制 -> 规范文本（往返逐字节稳定）
regtool verify  <in.regf>                        magic/版本/尺寸/校验和/单元格/键树/类型码/位图
regtool selftest                                 XXH3-32 逐长度自证（D-67 交叉验证载体）
```

* 构建：`make -C core/toolsC/regtool`（C11，除 libc 外无依赖），产物 `build/output/regtool`。
* 测试：`make -C core/toolsC/regtool test`，或 `REGFTOOL=… bash tests/run_tests.sh`。
  51 项：XXH3 逐长度对官方 `xxhash`、往返逐字节稳定、`--seed` 确定性、**12 个定向变异**
  必须失败、**22 个文本层错误写法**必须失败、用法错误。

## 位级权威与同源

| 层 | 文件 | 说明 |
| :--- | :--- | :--- |
| 设计（最高） | `docs/design/AethelOS 注册表配置体系与用户态控制.md` | 五大根键、类型码、`.reg` 排版、路径宪法 |
| 字节契约 | `docs/AEFS-LAYOUT.md` §4.3 | `regf` 的最小冻结 |
| 裁定 | `docs/MAINLINE.md` D-59 / D-66 / D-67 | 两份注册表、校验口径、XXH3-32 |
| 布局展开 | `include/regf_layout.h` | 把 §4.3 逐字段展开；所有 `REG-LAYOUT/GAP-*` 登记在此 |
| 宿主实现 | `src/reg/regf.c`、`src/reg/regtext.c`、`src/reg/regmodel.c` | 编译 / 校验 / 文本 |
| 运行期实现 | `AethelOS/Complete/src/DMKkernel/reg/Registry.ae` | **同一批不变式的第二实现** |
| 外部核验 | `AethelOS/script/checkRegistry.py` | **第三份独立实现**（Python），三者互为对照 |

`docs/handover/REGISTRY-IMPL.md`（在 AethelOS 仓）逐条列出契约/设计对应关系、
实测输出与**待所有者裁定**。

## 术语纪律

与 `aefstool` 一致：注释、输出、文档不使用 inode / mount / unmount / filesystem /
partition / fd / driver / process / thread / task / heap / socket / signal 等旧时代机制词；
AethelOS 侧一律用**根键 / 子键 / 值 / Hive / 接入 / 剥离 / 数字实体 / 主权根键**。

C 语言既有符号（`size_t`、`uint8_t`、libc 函数）与所复制实现（`src/common/xxh3.c`）
内部静态符号保留其原有命名；本工具自己新增的标识符不加下划线 —— 与兄弟工具
`aefstool` 的 `aef_…` 风格刻意不同，便于一眼区分两份宿主代码。

## `--seed` 的语义（已登记为 GAP）

契约 §4.3 没有定义**空闲 cell 的载荷字节**（页尾余量与页内对齐余量）。本工具：
* 不带 `--seed`：这些字节全 0（契约对保留区的"必须为 0"精神）；
* 带 `--seed N`：这些字节由确定性 PRNG 填充，**同一个 seed 逐字节可复现**，
  且**不参与任何字段**（`verify` 在两种情形下都通过）。

## 与 `aefstool` 的集成

```sh
make -C Aethelium/core/toolsC/regtool            # 产出 build/output/regtool
build/output/regtool compile Genernal/src/boot/uefi/config-system.reg build/verify/reg/config-system.regf
build/output/aefstool cp <img> build/verify/reg/config-system.regf >:SYS-CORE-config-system.regf
```

第二条命令属于 AEFS 工作线（本工具不改动它）。
