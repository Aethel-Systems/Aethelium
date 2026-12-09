# E0-COMPILER — 编译器先修（E-0.1 … E-0.5）逐项说明

> 对应 `AethelOS/docs/MAINLINE.md` §5 **E-0**（"编译器先修，不可跳过"）。
> 本文只讲**改了什么、怎么跑、怎么复现、没做什么**；占位符清点在
> [`EMIT-PLACEHOLDERS.md`](EMIT-PLACEHOLDERS.md)，待裁定项同样在那里（**R-1 已按 D-73 关闭**，余 R-2…R-7 + 新增 P0）。

| 项 | 交付 | 状态 |
| :--- | :--- | :--- |
| E-0.1 | ICC 调用点固定 **6 字节槽** `0F 05 90 90 90 90`；字面 `hardware\isa\syscall()` 仍 2 字节 | ✅ |
| E-0.2 | **EightCC 具名调用** `Hdw/PioB(0x60)` → 一次 ICC 调用；字典单一来源；拼错给"最接近合法项" | ✅ |
| E-0.3 | **ABI 常量唯一来源**（状态字 / 200 个立即数 / 控制字 / 槽 / 接收结构布局），自动可见 | ✅ |
| E-0.4 | **`.srv` 头按设计偏移重写**，CRC@0xFC，5+ 个 setter 真实被调用，恒 0 占位消灭 | ✅ |
| E-0.5 | **`--emit aeb` + `.aeb` 嗅探**，与 `.aetb` 逐字节同构，无占位符 | ✅ |
| **D-73** | **AETB 头偏移冻结点单一权威 + 机器门禁**（关闭 `R-1`）；汇编织造路径的同类偏移漂移一并修正 | ✅ 见 §8 |

---

## 0. 一句话

源码里现在写 `Hdw/PioB(0x60)`（或 `Mem/PrjW(va, ctrl)`）就是一次 ICC 调用，
编译器负责 `RAX ← EightCC 立即数`、`RDI/RSI/RDX ← 实参`、再发**固定 6 字节槽**；
立即数与状态字来自**一张由 `eightcc/eightcc.tsv` 生成的表**，不再有任何构件手抄常量。
`.srv`/`.aeb` 的头部与占位符按设计偏移重写并逐字节断言。

---

## 1. 生成脚本（唯一来源）与怎么跑

### 1.1 输入（权威）

| 文件 | 内容 | 来源 |
| :--- | :--- | :--- |
| `eightcc/eightcc.tsv` | 200 项可调用 ICC 意图 | AethelOS `eightcc/eightcc.tsv` 的同步副本（sha256 已核对） |
| `eightcc/icc_status.tsv` | 状态字、切片控制字、ICC 槽、`Sys/Info`/`Sys/MemT` 布局 | AethelOS `docs/ICC.md §3/§4/§10` + `docs/MAINLINE.md` D-32 |

### 1.2 生成

```sh
tools/gen_abi_table.py --write     # 生成下面三个产物（已随仓提交）
tools/gen_abi_table.py --check     # 门禁：产物与表不一致即失败（make test 会跑）
```

产物：

| 产物 | 作用 |
| :--- | :--- |
| `core/abi/AethelABI.ae` | **人类可读的 ABI 前置模块**（254 条 `const`） |
| `core/toolsC/compiler/src/frontend/abi_table.c` | 编译器用的 C 查找表 + **内嵌**的前置模块文本 + Levenshtein 建议 |
| `core/toolsC/compiler/src/frontend/abi_table.h` | 上述表的接口 |

生成器**自带校验**（转写错误不能出厂）：

* 8 字符名字的 `status` 行，其值必须等于自己名字的**小端 ASCII 折叠**
  （`[Byte0..2 领域]['/'][Byte4..6 动词][Byte7 属性]`）——一个 hex 打错就是生成器报错；
* `eightcc.tsv` 必须恰好 200 行、每行 8 字符、byte3 必须是 `/`、名字唯一；
* 两个表的名字集合不得相交。

### 1.3 编译器怎么用它

* **隐式链接**：编译任何 `.ae` 时，编译器把内嵌的前置模块文本当作**第一个输入**解析
  （可用 `--no-abi-prelude` 关掉，用于证明"内建表"与"前置模块"同源）。
  因此常量**自动可见**，不需要 import、不可能抄错。
* **不占数据段**：前置模块的声明带 `is_abi_prelude` 标记，只进编译期常量表，
  **不进 ConstantTruth**。否则"仅仅带上 ABI"就会改变所有产物的数据布局，
  进而改变代码段里每一条 RIP 相对位移（包括未使用任何 ABI 名字的源）。
* **不许手抄**：用户源码里 `const Res/Done = ...` 这类**重声明 ABI 常量名**
  一律**编译报错**（`semantic_checker.c`），因为"今天抄对了"正是明天抄错的原因。
* **可复现**：`SOURCE_DATE_EPOCH` 固定构建时钟后，头部与 AethelID 可整文件复现。
* **导出**：`aethelc --dump-abi-prelude <path|->` 打印内嵌文本；
  `tests/e0_assert.py abi-identity` 断言它与 `core/abi/AethelABI.ae` **逐字节相同**。

---

## 2. E-0.1 ICC 槽固定 6 字节

**形态**（`aec_codegen.c` 的 `mc_emit_icc_slot()`）：

```
0F 05 90 90 90 90        ; 2 字节门 + 4 字节 NOP 填充（D-32）
```

槽始终执行 `SYSCALL`，不会被装载器覆写。显式 ICCFSH 调用使用同长度的四字节 NOP
指纹（`0F 05 0F 1F 40 00`），并通过 R9 cookie 选择快速入口；普通具名 EightCC
调用仍发射 `0F 05 90 90 90 90`，其扩展寄存器语义不变。

* **只有具名 ICC 调用形态**发这 6 字节；源码里字面的
  `hardware\isa\syscall()` **仍然是 2 字节**（旧镜像逐字节不变）。
* 枚举方式：对 ActFlow 做线性扫描，命中的每个槽必须恰好是
  `0F 05 90 90 90 90`（槽自定长，因此扫描不会漂移）；槽的**间距**取决于实参准备代码，
  不是 6 的倍数，这是设计使然（`tests/e0_assert.py icc-slot` 按此断言）。

**真实产品取证**（不是只有测试语料）：

```
$ aethelc .../Keybd.ae -o Keybd.hda --emit hda ...     # 见 §5 一行命令
6-byte ICC slots at: ['0x7f9', '0x9bc', '0x9f6']   bare 2-byte gates: []
  0x7f9 imm=0x42736c502f776448 -> "Hdw/PlsB"
  0x9bc imm=0x426f69502f776448 -> "Hdw/PioB"
  0x9f6 imm=0x41736c502f776448 -> "Hdw/PlsA"
```

---

## 3. E-0.2 EightCC 具名调用语法

### 3.1 语义

`Domain/VerbA(arg1, arg2, arg3)` 编译为：

```
RDI/RSI/RDX <- 第 1..3 个实参（缺省的那个必须清零，绝不留调用方垃圾）
RAX         <- 该 EightCC 的 64 位 ASCII 立即数（小端折叠）
0F 05 90 90 90 90
```

表达式值 = `RAX`（状态字或实体产物）。实参 > 3 个 → **编译报错**（保守解释，
登记为 EMIT-PLACEHOLDERS R-6，不发明第 4 个寄存器）。

### 3.2 冲突消解（已文档化）

**先查用户定义，再查字典。两者都命中 → 歧义错误，编译器不猜**：

```
Ambiguous call to 'Mem/PrjW': it names both a user-defined function and ICC intent #2
```

普通 Slash-Tower 函数（`func pmm/sera/random()`）**语义完全不变**，仍走 `call rel32`
（`tests/corpus/positive/slash_tower_names.ae` 与 `e0_icc_calls.ae` 同时存在即为证）。

### 3.3 拼错必须报错并给建议

| 写法 | 结果 |
| :--- | :--- |
| `Hdw/PiooB(0x60)` | `Undefined function 'Hdw/PiooB' … closest legal ICC/ABI item is 'Hdw/PioB' (edit distance 1)` |
| `Res/Dnoe` | `Undefined symbol 'Res/Dnoe' … closest ABI item: 'Res/Done', edit distance 2` |

**绝不**静默当普通函数、**绝不**静默当 0。建议只在**同一领域前缀**内找
（不会拿 `Sys/Info` 去建议一个坏掉的 `Hdw/*`），阈值 = 编辑距离 ≤ 2（名字 ≤ 8 字符）/ ≤ 3。

负向语料（每条都断言**消息子串**，不只是"编译失败"）：

```
tests/corpus/negative/e0_icc_misspelled_intent.ae   + .expect
tests/corpus/negative/e0_icc_misspelled_status.ae   + .expect
tests/corpus/negative/e0_icc_too_many_args.ae       + .expect
tests/corpus/negative/e0_icc_ambiguous.ae           + .expect
tests/corpus/negative/e0_abi_redeclare.ae           + .expect
tests/corpus/negative/e0_icc_aarch64.ae             + .args/.expect   (AArch64 无 ICC 槽)
```

---

## 4. 测试与门禁（四类断言一个都不少）

| 类别 | 位置 |
| :--- | :--- |
| ① 正向语料 | `tests/corpus/positive/e0_icc_calls.ae`、`e0_icc_raw_gate.ae`、`e0_abi_constants.ae`、`e0_srv.ae`、`e0_aeb.ae` |
| ② 负向语料 | `tests/corpus/negative/e0_*.ae`（见 §3.3），`run_compiler_tests.sh` 现在支持 `<name>.args` / `<name>.expect` 边车，**断言诊文** |
| ③ 字节级断言 | `tests/e0_assert.py`：8 项检查（ICC 槽/裸门/常量/`.srv` 偏移+CRC/`.aeb`≡`.aetb`/大符号表/生成物新鲜度/内嵌前置模块同一） |
| ③′ 布局门禁 | `tests/check_aetb_layout.py`：**12 项**（D-73 冻结表 / 结构体 / 五条**直接发射路径**逐字节 / 真实消费端 / 已废 `.let` 路线必须拒绝 / **magic 全拼写一致 + SRV 校验端双向** / CRC 的 PENDING 实算值）。细节见 **§8.3** |
| ④ 变异校验 | `tests/mutation_check.sh`：**22 个变异**全部被检出（在仓库的私有副本里编译，`make test-mutation`）；其中 14 个属于 D-73 §8.8 |

```sh
make -C Aethelium test            # ① ② ③ ③′（+ 既有 ISA 金样与语料）
make -C Aethelium test-e0         # 只跑 ③
make -C Aethelium test-layout     # 只跑 ③′（布局/直接路径/magic 门禁）
make -C Aethelium test-mutation   # ④（19/19 检出；不修改工作树）
```

`tests/mutation_check.sh` 的 E-0 变异（每个都必须让对应断言 FAIL）：

| # | 变异 | 被哪个断言抓到 |
| ---: | :--- | :--- |
| 1 | ICC 槽只填 2 个 NOP | `icc-slot` |
| 2 | `abi_eightcc_lookup()` 恒返回 NULL | `icc-slot` |
| 3 | 5 处裸门发射器都改成 6 字节 | `icc-raw-gate` |
| 4 | C 表里的 `Res/Done` 值改一位 | `abi-constants` |
| 5 | `.srv` 的 `sip/policy` 写回旧偏移 `0x78` | `srv-header` |
| 6 | `.srv` 的 sphere/id 回退成字面量派生 | `srv-header` |
| 7 | `--emit aeb` 改路由到 `FORMAT_BIN` | `aeb` |
| 8 | AETB 符号表恢复"按字节扩容" | `big-symtab` |
| 9–22 | D-73 布局/直接路径/已废路线/magic 变异 | 见 **§8.8** |

---

## 5. 重现全部取证（逐条可复制）

```sh
cd /Users/jyld/Documents/GitHub/AethelOSDEV/Aethelium
make -j4                                     # 构建 aethelc
make test                                    # 既有 + 本轮全部断言
make test-mutation                           # 22/22 变异检出

# 生成物与表一致 / 内嵌前置模块 == 仓内 .ae
python3 tools/gen_abi_table.py --check
./build/output/aethelc --dump-abi-prelude - | diff - core/abi/AethelABI.ae && echo same

# 真产品：Keybd.hda 的 3 个 ICC 槽都是 6 字节，且立即数正确
SOURCE_DATE_EPOCH=1770000000 ./build/output/aethelc \
  ../AethelOS/Complete/src/Hardware/input/Keybd.ae \
  -o /tmp/Keybd.hda --emit hda --isa x86_64 --target kernel --mode architect
python3 - <<'PY'
import re, struct
d = open('/tmp/Keybd.hda','rb').read()
off, sz = struct.unpack_from('<QQ', d, 0x60)
c = d[off:off+sz]
for m in re.finditer(b'\x0f\x05\x90\x90\x90\x90', c):
    s = m.start(); imm = struct.unpack_from('<Q', c, s-8)[0]
    print(hex(s), hex(imm), imm.to_bytes(8,'little').decode())
PY

# .aeb == .aetb（D-45）
SOURCE_DATE_EPOCH=1770000000 ./build/output/aethelc tests/corpus/positive/e0_aeb.ae \
  -o /tmp/a.aeb  --emit aeb  --isa x86_64 --target kernel --mode architect
SOURCE_DATE_EPOCH=1770000000 ./build/output/aethelc tests/corpus/positive/e0_aeb.ae \
  -o /tmp/a.aetb --emit aetb --isa x86_64 --target kernel --mode architect
cmp /tmp/a.aeb /tmp/a.aetb && echo "byte-identical"
```

---

## 6. 改了哪些文件（Aethelium）

| 文件 | 改动 |
| :--- | :--- |
| `tools/gen_abi_table.py` | **新增**：唯一来源生成器（含折叠校验 / `--check`） |
| `eightcc/eightcc.tsv` | **新增**：AethelOS 表的同步副本 |
| `eightcc/icc_status.tsv` | **新增**：状态字/控制字/槽/接收布局（带来源注释） |
| `core/abi/AethelABI.ae` | **新增（生成物）**：ABI 前置模块 |
| `core/toolsC/compiler/src/frontend/abi_table.[ch]` | **新增（生成物）**：C 查找表 + 内嵌前置模块 + 建议算法 |
| `core/toolsC/compiler/src/middleend/codegen/aec_codegen.c` | ICC 调用发射、6 字节槽、ABI 内建常量回退、歧义/超参报错、建议诊文、前置模块不落数据段 |
| `core/toolsC/compiler/src/frontend/semantic_checker.c` | ABI 常量重声明 = 硬错误 |
| `core/toolsC/compiler/src/frontend/parser/aec_parser.h` | `var_decl.is_abi_prelude` 标记 |
| `core/toolsC/compiler/src/frontend/hardware_layer.c` · `middleend/x86_encoder.c` · `middleend/hardware_codegen.c` | 仅取证/变异使用（**未改语义**：裸门仍 2 字节） |
| `core/toolsC/compiler/src/formats/srv/srv.h` · `srv/srv_gen.c` | `.srv` 头按设计偏移重写 + `SrvEmitOptions` + 9 个 setter |
| `core/toolsC/compiler/src/formats/common/format_common.c` | AethelID/时间戳走 `SOURCE_DATE_EPOCH` |
| `core/toolsC/include/binary_format.h` | `aethelium_reproducible_seconds()` |
| `core/toolsC/aetb/src/aetb_gen.c` | 确定性 AethelID、`ENSURE_ELEM_CAPACITY`（堆越界修复） |
| `core/toolsC/compiler/src/main/aethelc_main.c` | `--emit aeb` + `.aeb` 嗅探、隐式 ABI 前置模块、`--dump-abi-prelude`、`--no-abi-prelude`、`--srv-*`、`--isa` 驱动 `machine_type`、entry 事实捕获 |
| `core/toolsC/compiler/src/frontend/aecf_parser.[ch]` | `srv/domain`、`srv/function`、`srv/sip-policy`、`srv/privilege`、`srv/mode` 键 |
| `core/toolsC/compiler/src/middleend/codegen/aec_codegen.h` | `has_explicit_entry` |
| `Makefile` | 编译 `abi_table.c`；`test` 增加 E-0 门禁；新增 `test-e0`、`test-mutation` |
| `tests/e0_assert.py` | **新增**：8 项字节级断言 |
| `tests/mutation_check.sh` | **新增**：18 个变异（私有副本内编译）；`run_mutation` 支持第 5 个参数指定别的检查脚本 |
| `tests/run_compiler_tests.sh` | `.args` / `.expect` 边车支持（负向断言诊文） |
| `tests/corpus/positive/e0_*.ae`、`tests/corpus/negative/e0_*.ae*` | **新增**语料 |
| `docs/EMIT-PLACEHOLDERS.md`、`docs/E0-COMPILER.md` | **新增**文档；本轮补 D-73 冻结表、门禁用法、P0 CRC 登记，并把 R-1 标为已关闭 |

**D-73 本轮新增/改动（§8）**：

| 文件 | 改动 |
| :--- | :--- |
| `core/toolsC/compiler/src/formats/aetb_layout.h` | **新增**：AETB 头偏移的**唯一权威**（8 个冻结值 + 全表 + `_Static_assert` 绑定 `aetb_header_t`） |
| `core/toolsC/compiler/src/formats/aki_layout.h` | **新增**：AKI 头偏移权威（共享头 3 个区段 + AKI 扩展 0x70/0x78/0x80/0x90/0xA0/0xA8/0xD8/0xE8） |
| `core/toolsC/compiler/src/formats/srv_layout.h` | **新增**：SRV 头偏移权威（E-0.4 设计布局） |
| `core/toolsC/compiler/src/formats/hda_layout.h` | **新增**：HDA 头偏移权威（act/flow@0x60、mirror@0x70、bridge/id@0x80、crc@0xFC） |
| `tools/gen_layout_inc.py` | **新增**：从三个 `*_layout.h` 派生汇编视图 `aethel_layout.inc`（`--write` / `--check`） |
| `core/toolsASM/include/aethel_layout.inc` | **新增（生成物）**：78 个 `%define`，汇编层不再写裸偏移 |
| `core/toolsASM/src/core/binary_weaver.asm` | `%include "aethel_layout.inc"`（裸偏移 0 命中）；**`_weave_aki_structure`（直接路径）**6 处修正；`_weave_aetb/hda/srv_structure` 全面符号化并加 `RETIRED ROUTE -- no longer reachable / DO NOT ADD CALLERS` 横幅（源码保留，删除交所有者） |
| `core/toolsC/aetb/src/aetb_gen.c` | 引用权威头；CRC 覆盖长度用 `AETB_CRC_COVERAGE` |
| `core/toolsC/compiler/src/middleend/codegen/binary_format.c` | `validate_aetb_header()` 用权威常量 |
| `core/toolsC/compiler/src/main/aethelc_main.c` | 引用权威头（消费端）；`generate_aki_image()` / `generate_aki_image_from_buffer()` 加 `RETIRED / DO-NOT-WIRE` 横幅并**改为被调用即拒绝（-1）** |
| `core/toolsC/compiler/src/formats/let/let_weaver_bridge.c` | `.let → {AKI,SRV,HDA,AETB}` **响亮拒绝**（rc=1、无产物、`REFUSED` 诊文）；`BIN`/`ROM` 明确不拒并写明理由 |
| `core/toolsC/compiler/src/formats/common/format_common.h` | `AethelBinaryHeader` 的 7 个字段用 `_Static_assert` 绑定权威常量；修正一处**只靠 `-I` 才碰巧成立**的相对 include |
| `core/toolsC/compiler/src/formats/aki/aki.h` | `AKI_SpecificHeader` 改为与 `AKI_OFF_*` 一致（新增 `nexus_offset`@0x90，`reserved_0` 收窄到 14 B） |
| `core/toolsC/compiler/src/formats/aki/aki_gen.c`、`hda/hda_gen.c`、`srv/srv_gen.c` | 引用各自权威头（`srv_gen.c` 的私有 `SRV_OFF_*` 改为直接来自权威） |
| `tests/check_aetb_layout.py` | **新增**：11 项机器门禁（**只针对直接路径** + 已废路线必须拒绝） |
| `Makefile` | `test` 增加布局门禁；新增 `test-layout`；`-I$(COMPILER_C_FORMATS_DIR)`（编译器与 AETB 生成器两条规则） |

## 7. 未做 / 明确不做

* **不改 `docs/design/**`**（设计文档改动须所有者授权）。
* ~~不重排 AETB 头偏移（EMIT-PLACEHOLDERS R-1）~~ —— **R-1 已由 D-73 关闭**：
  偏移**以实现为冻结值**，已收敛到唯一权威常量头 + 机器门禁（§8）。
* **不修 CRC32**（EMIT-PLACEHOLDERS §4.1 **P0**）：三套实现不一致、发射端静态表损坏，
  但修它会改变**所有**产物字节 → 门禁以 `PENDING` 报实算值，**待所有者批准**。
* **不发明**第 4 个 ICC 实参的寄存器（**R-6**）、不给 `Err/Sip!` 改名（**R-7**）、
  不替所有者选 `Sys/Info` 是 32 还是 64 字节（见 EMIT-PLACEHOLDERS §5）。
* **不实现 `.iya` 生成器**（MAINLINE BL-11，仍是独立工作项）。
* **不删任何源码**：已废的 `.let` 织造路线与死掉的 `generate_aki_image*()` 一律
  **原地保留 + 响亮拒绝**；删除建议交所有者（所有者第 3 次反馈：无用才删、有用必须增强到工业级）。
* **不把 `--emit bin` 从 `.let` 上摘下来**：不是一行改动（`--bin-with-map` 需要 LET 的
  Gene-Table），已登记为小 TODO（§8.7）；按裁定不为它扩大改动面。
* **不动 AKI 的版本戳字段布局**：它已被引导链端到端验证，门禁改为**锁定现状**（§8.7）。
* **`--emit aeb` 不做装载器侧验证**（E-9 的覆写/门表是下一手）。
* AArch64 上的 ICC 调用是**硬错误**而不是静默降级（冻结 ABI 里没有 AArch64 槽形态）。

---

## 8. D-73：头偏移冻结点单一权威 + 直接路径机器门禁（**R-1 已关闭**）

> **方向（所有者裁定，本轮据其更正重做）**：Aethelium 是 **linker-less**。
> 容器格式**只有一条权威发射路径**：直接发射 `.ae → <格式>`。
> `.let` 那条"逻辑胚胎 → 织造成可执行"的路线**属被取代的旧设计**，本轮已**中性化**。

### 8.1 裁定与"为什么以实现为准"

所有者裁定 **D-73**（`AethelOS/docs/MAINLINE.md`，关闭 `R-1`）：
AETB 头偏移**以「实现」为准**；`docs/design/AethelOS 二进制及目录结构.txt`
第五部分的 AETB 表（`reloc@0x60 / import@0x70 / iya@0x80 / mode@0xA0 / crc@0xFC`）**作废**。

**一句话依据**：真正在跑的生产者与消费者都是按 `aetb_header_t` 编译的 C 代码 ——
`struct` 是可执行的事实，`.txt` 里的表只是主张；两者冲突时错的是那份主张。

**更硬的依据（本轮新增）**：`.aki` 的直接路径产物**已被端到端验证** ——
AethelOS 用这条路径产出的 `.aki` 完成引导（所有者验收：`Kernel ready.`）。
一条布局在真实产品上被跑通，比任何文档都硬。

### 8.2 冻结表（8/8 与实现一致）

| 字段 | 偏移 | 类型 |
| :--- | ---: | :--- |
| `constant_truth` | `0x60` | `[offset, size]` u64×2 |
| `reloc_nexus` | `0x70` | `[offset, size]` u64×2 |
| `import_nexus` | `0x80` | `[offset, size]` u64×2 |
| `iya_link_id` | `0x90` | `AethelID`（32 B） |
| `symtab` | `0xB0` | `[offset, size]` u64×2 |
| `strtab` | `0xC0` | `[offset, size]` u64×2 |
| `mode_restriction` | `0xD0` | `u8` + 7 保留 |
| `header_crc` | `0xD8` | `u32`（覆盖 `0x00..0xD7`） |

核实方式（不读注释）：`offsetof(aetb_header_t, …)` 编译期探针 + 真实产物逐字节 + 真实消费端往返。
三条都给出清单值，**清单没有抄错**。

### 8.3 各格式的**直接路径**与偏移核实结果

| 格式 | 权威直接路径 | 头布局来源 | 偏移核实 |
| :--- | :--- | :--- | :--- |
| `.aetb` | `.ae` → `aetb_gen.c`（纯 C） | `formats/aetb_layout.h`（D-73） | **修前已正确 8/8**；本轮改为引用唯一权威 + `_Static_assert` |
| `.aeb` | 同上（同一发射路径） | 同上 | **与 `.aetb` 逐字节同构**（D-45），本轮加逐字段断言 |
| `.aki` | `.ae` → `aki_generate_image()`（C 造缓冲）→ `_weave_aki_structure()`（汇编写头/布局/落盘） | `formats/aki_layout.h` + 共享 `AethelBinaryHeader` + `AKI_SpecificHeader` | **修前 5 处错位**（见 8.4），**修后全部对齐且引导链已验证** |
| `.hda` | `.ae` → `hda_gen.c`（纯 C） | `formats/hda_layout.h`（= 设计第三部分 + 产品约定） | **修前已正确**；本轮加机器门禁（含"未声明尾段"锁定） |
| `.srv` | `.ae` → `srv_gen.c`（纯 C） | `formats/srv_layout.h`（= E-0.4 设计第四部分） | **修前已正确**；本轮改为引用权威常量 + 门禁 |

**唯一权威定义**：`formats/{aetb,aki,hda,srv}_layout.h`（各格式一份），
由 `_Static_assert` 逐条绑定到真实结构体；汇编侧由 `tools/gen_layout_inc.py`
派生出 `core/toolsASM/include/aethel_layout.inc`（`--check` 过期即失败）。

**门禁**（**只针对直接路径**）：

```sh
make -C Aethelium test-layout
python3 tests/check_aetb_layout.py --root . --aethelc build/output/aethelc
```

| 检查 | 证据来源 |
| :--- | :--- |
| `layout-inc-fresh` | 生成物 vs 四个 C 权威头 |
| `struct-offsets` | 编译+运行探针：`offsetof` × 8 == 冻结表 == `AETB_OFF_*`；两个头都 256 B |
| `emit-aetb` | 真实 `.ae → .aetb`：8 区段恰好铺满 `0x100..EOF`；ConstantTruth 字节 == 语料描述 |
| `aeb-equals-aetb` | 真实 `.ae → .aeb` 与 `.aetb` 全文件逐字节相同（含 8 字段逐字段比对） |
| `consumer-zones` | 真实消费端 `extract_zones_from_binary()`（经 `--emit srv`）取出同样的 ActFlow/ConstantTruth |
| `emit-aki` | 真实 `.ae → .aki`：区段 0x40/0x50/0x60、扩展 0x70/0x78/0x80、nexus@0x90、`total@0x0C`==文件长、CRC@0xD8、`0xFC..0xFF` 保留零、**build/version 戳字段锁定为零** |
| `emit-hda` | 真实 `.ae → .hda`：act/flow@0x60、mirror@0x70、machine_type@0x0C=0x3E、bridge/id@0x80 零、CRC@0xFC、**未声明尾段恰为 ConstantTruth 表** |
| `emit-srv` | 真实 `.ae → .srv`：act/flow@0x40、schema/nexus@0x60（== 语料字节）、sip@0x38、privilege@0x70、mode@0x74、machine_type@0x0C |
| `deprecated-let-refused` | 四个已废目标 `.let → {aetb,aki,hda,srv}` 必须 rc≠0 + `REFUSED` 诊文 + **无产物**；`.let → .bin` 仍工作 |
| `magic-constants` | **断言**：4 种容器的 magic 在 `binary_format.h`/`format_common.h`/`srv.h`/`srv_layout.h` 的 **10 处拼写** + **8 个编译期预处理值** + **4 个真实产物首 4 字节** 全部一致 |
| `srv-magic-validator` | **断言（双向）**：`validate_srv_header()` 接受真实 `.srv`（rc=1），翻 magic / 翻 CRC 覆盖区内一字节 / 翻 CRC 字段各 rc=0 |
| `crc-emitter-equals-validator` | **PENDING**：发射端 CRC vs 校验端 CRC vs 国际标准 CRC32；可直接执行方案见 §8.7.1 |

### 8.4 `.ae → .aki`（直接路径）修前/修后

`aki_gen.c` 里 `aki_header_set_*()` 造的 `hdr` **从未被写出**；头由汇编重建。

| 项目 | 修前 | 修后 |
| :--- | :--- | :--- |
| `sip/vector` | 写 `0x38`（`AethelBinaryHeader.reserved_1`，读者看不到） | 写 `0x70`（`AKI_SpecificHeader.sip_vector`） |
| `0x70` | 被 IdentityNexus 的**文件偏移**占据 | `sip/vector` |
| `0x78` | mode 字节 | `genesis/point` 扩展（== 0x30 的值） |
| `mode/affinity` | `0x78` | `0x80` |
| IdentityNexus 偏移 | `0x70` | `0x90`（`AKI_SpecificHeader.nexus_offset`，新增成员，落在共享头声明的保留段首 8 字节） |
| `header/crc` | `0xFC` | `0xD8`，覆盖 `0x00..0xD7` |
| `pulse/memory` | 8 字节写 `0xE0` → **覆写** `build/version`+`compiler/version` | 写 `0xE8`（共享头 `reserved_future` 内，声明的 AKI 扩展） |

`AKI_SpecificHeader`（`aki.h`）原来"注释里的布局"与"编译器看到的布局"是两张皮
（注释说 mode@0x80 / flags@0x88 / reserved@0x90，自然对齐根本给不出这些位置）。
现在结构体与 `AKI_OFF_*` 由 `_Static_assert` 逐条绑定。

**实测（`.ae → .aki`）**：`act/flow@0x40 = 0x100/1024`、`mirror/state@0x50 = 0x500/512`、
`constant/truth@0x60 = 0x700/2048`、`sip@0x70 = 0`、`genesis/ext@0x78 = 0x100000`、
`mode@0x80 = 1`、`nexus@0x90 = 0xF00(3840)`、`total@0x0C = 4432 = 文件长度`、
`crc@0xD8 = 0xFFFFFFFF`、`0xFC..0xFF = 00 00 00 00`。

### 8.5 `.let` 织造路线：已中性化为**响亮失败**（不删源码）

`let_weaver_bridge.c::let_weave_to_target()` 对
`LET_WEAVE_TARGET_{AKI,SRV,HDA,AETB}` 直接 `REFUSED`、rc=1、**不写任何产物**。

实测（同一份 `.let`）：

```
$ aethelc /tmp/cw.let -o /tmp/refuse.aetb --emit aetb ...
[LET-WEAVER] REFUSED: `.let` -> AETB is a retired route.
             Aethelium is linker-less: emit the container directly from
             source (`.ae -> aetb`).  The `.let` weaving layout does not
             follow the frozen header contract, and a wrong-layout
             artifact must not be produced silently.
Error: LET weaving failed
rc=1   artifact: （未创建）
```
`aki`/`hda`/`srv` 同样 rc=1、无产物。

**保留而未删**：三个汇编织造函数原地保留，函数头加
`RETIRED ROUTE -- no longer reachable ... DO NOT ADD CALLERS` 横幅；
**删除建议交所有者**（所有者第 3 次反馈：无用才删、有用必须增强到工业级）。
`_weave_aki_structure` 另加 `NOT retired` 说明（它服务直接路径）。

**这条路线为什么该废（本轮取证，作为依据保留）**：它的 AETB 头写的是作废的第五部分布局，
且附带两个真缺陷 —— ① 头里声明 reloc/import 表却**从不写出表体**（按 D-73 读会指到 EOF）；
② `app_priority` 写在 `0xA1`，落在 `iya/link_id`（`0x90..0xAF`）**内部**，覆写 AethelID。
`.let → .srv` 还把 magic 写成了 `SVR!`。这些都在中性化之前实测复现过。

**`BIN` / `ROM` 不在拒绝名单内**（写清理由，不是遗漏）：
- `.bin` 是**工具/调试用扁平镜像**（`--bin-flat`），不携带任何一个 256 字节冻结头，
  且 `--emit bin` 这条产品/工具路径依赖它；
- `.let → .rom` 调用的是**同一个 C 生成器** `rom_generate_image()`，与 `.ae → .rom` 一致。

### 8.6 `generate_aki_image_from_buffer()`：死代码，已改为**拒绝**

`generate_aki_image()` 与 `generate_aki_image_from_buffer()`（`aethelc_main.c`）
**零调用者**。它与 `aki_header_t` 有两处不一致，一旦被接线就会**静默产出错误 AKI**：

| 项 | 它写的 | `aki_header_t` 声明的 |
| :--- | :--- | :--- |
| 区段表 | `0x40/0x48`、`0x50/0x58`、`0x60/0x68` | 一致 ✅ |
| 时间戳/版本 | `0xE0`(u64) / `0xE8` / `0xEC` —— **AETB 的尾** | `0xC8` / `0xD0` / `0xD4` ❌ |
| 头校验 | 逐字节 **XOR** | `header_crc`（应是 CRC32）❌ |

处置：源码**原地保留** + `RETIRED / DO-NOT-WIRE` 横幅 + **被调用即显式失败并返回 -1**。
实测（私有副本里临时接线后运行）：

```
[AKI] REFUSED: retired AKI writer (zero callers).  `.ae -> .aki` goes
      through `aki_generate_image()` + `weave_aki_structure()`.
[AKI] REFUSED: this is the retired hard-coded AKI header writer.
      ... This function writes build/version at the AETB offsets
      (0xE0/0xE8/0xEC, aki_header_t says 0xC8/0xD0/0xD4) and an XOR
      instead of CRC32, so it must never produce an artifact.
PROBE rc generate_aki_image=-1 generate_aki_image_from_buffer=-1
artifact /tmp/retired_via_file.aki: not created
artifact /tmp/retired_via_buffer.aki: not created
```

### 8.7 登记项（**待裁定 / 本轮不修**）

| 项 | 事实（可复现） | 为什么本轮不动 |
| :--- | :--- | :--- |
| **P0 CRC** | 见 §8.7.1 的实算值 | 修它会改变**每一个** `.aetb/.aeb/.aki` 的 `0xD8` 与 AethelID 校验位 `0x1E..0x1F`；引导链刚全绿。**可直接执行的方案 + 精确重锁清单已写在 §8.7.1**（核对结论：无掩码哈希需要改，只有门禁 2 处要收紧） |
| ~~**P0 magic**~~ | ~~`SRV_MAGIC` 字节是 `SVR!`~~ | **已关闭（所有者授权，本轮修）**：`binary_format.h::SRV_MAGIC` 改为 `0x21565253`；`validate_srv_header()` 改为读**活布局**（`srv_layout.h` 的 `crc@0xFC`）而不是过时的 `srv_header_t`（`crc@0xC8`）。**不改变任何产物字节**（发射端本来就是对的）。门禁 `magic-constants` + `srv-magic-validator` 双向断言（真实 `.srv` 过 / 翻一字节不过） |
| **AKI 版本戳字段未写** | `.ae → .aki` 产物里 `0xC8/0xD0/0xD4`（`aki_header_t` 的 timestamp/version）与 `0xDC/0xE0/0xE4`（`AethelBinaryHeader` 的）**全为 0**；`pulse/memory` 落在 `0xE8` | 现有布局**已被引导链端到端验证**（`Kernel ready.`），"对齐"反而可能打破它。门禁 `emit-aki` **锁定**这 6 个 u32 恒为 0；要改需所有者签字 |
| **HDA 未声明尾段** | `.ae → .hda` 在已声明区段之后追加 ConstantTruth 表（本例 48 字节），但 HDA v1 头**没有**指向它的字段（0x80 是 bridge/id）。`hda_gen.c` 注释明确这是 v1 决定：位置由 `[act/flow, mirror/state]` 两段推得 | 属设计取舍，非缺陷。门禁 `emit-hda` 锁定"尾段恰为该表" |
| **`srv_header_t` 是过时布局** | `core/toolsC/include/binary_format.h` 的 `srv_header_t` 把 schema/nexus 放 0x70（活布局 0x60）、privilege/lvl 放 0xB0（活 0x70）、mode/behavior 放 0xB4（活 0x74）、header/crc 放 0xC8（活 0xFC）。`validate_srv_header()` 原来基于它，因此对真实 `.srv` **双重必败**（magic 常量 + CRC 偏移） | 它是对外发布的 struct，删除/重写属所有者范围；本轮只把**校验端**改为读活布局，并把它登记为过时声明（现存唯一用途 `generate_srv_binary()`→`generate_srv_direct()`，两者**零调用者**） |
| **遗留 SRV/AKI/IYA 直接生成器** | `generate_srv_direct()`、`generate_aki_direct()`、`generate_iya_package()`、`generate_srv_binary()` 全部**零调用者**（实测 `grep`） | 与 `generate_aki_image*()` 同性质：源码保留，删除建议交所有者 |
| **`--emit bin` 经过 `.let`** | `FORMAT_BIN` 目前 = `.ae →`（内存区段）`→` 临时 `.let` `→` `let_weave_to_target(LET_WEAVE_TARGET_BIN)`。**不是一行改动**：`weave_bin_structure` 只需 ActFlow+入口偏移+标志，但 `--bin-with-map` 需要 LET 的 Gene-Table（`write_bin_map(&parsed, …)`），所以直连需要给 bridge 增加一个"从缓冲区出发"的入口 | **登记为小 TODO**（现状与风险如上）；按裁定不为它扩大改动面 |
| **`AethelOS/docs/design/AethelOS 二进制及目录结构.txt` 第五部分 AETB 表** | 已作废 | **只登记，不改**（属所有者授权范围），待授权后就地标注 |

#### 8.7.1 P0 CRC：可直接执行的修复方案

**根因（已定位到行、可复算）**

| 实现 | 位置 | 缺陷 |
| :--- | :--- | :--- |
| AETB 发射端 | `core/toolsC/aetb/src/aetb_gen.c` 的静态 `crc32_table[256]` | 字面量只有 **240 项**（应为 256），其中 **112 项**与 IEEE `0xEDB88320` 不符 |
| 汇编织造层 | `core/toolsASM/src/core/binary_weaver.asm` 的 `crc32_table:` | 只有 **128 项**；索引 ≥128 落到零区 → 累积寄存器塌成 0 → 末取反恒得 **`0xFFFFFFFF`**，与内容无关 |
| 共享助手 | `core/toolsC/compiler/src/formats/common/format_common.c` | 第三种变体：`init=0`、**无末取反**，与另两处都不同 |

**影响面（精确）**

1. `header_crc@0xD8`（AETB/AKI，D-73 冻结字段）不是 CRC32：
   `.aetb` 实测 `stored=0x94958b09` vs `canonical=0x9bc25d01`；`.ae→.aki` 与 `.let→.aetb` 恒 `0xFFFFFFFF`。
2. **AethelID 校验字节**：`aetb_gen.c::generate_aethel_id()` 用**同一张坏表**算 `id.bytes[30..31]`，
   所以修表会同时改变**每个产物偏移 `0x1E..0x1F`**（校验位变成真 CRC）。这本身是修正，但要写进影响面。
3. `binary_format.c::validate_aetb_header()` / `validate_srv_header()` 用**正确的** CRC32 →
   当前会拒绝**每一个**真实 `.aetb`/`.aeb`（前者）——潜伏，因为无调用者。

**需要重锁的对象清单（已逐个核对，结论比预期小）**

| 对象 | 是否受影响 | 理由 |
| :--- | :--- | :--- |
| `tests/hashes.sha256` | **否** | 只覆盖 `isa/*.bin`（扁平机器码，无 256 字节头） |
| `tests/isa_expected.tsv`、`tests/golden/isa_basic.bin` | **否** | 编码表，与头 CRC 无关 |
| `tests/run_compiler_tests.sh` 的 `.aki` 十六进制 grep | **否** | 找的是常量表字节run，与头 CRC 无关（已核对） |
| `tests/e0_assert.py` | **否** | 只断言 `.srv` 的 `crc@0xFC`（`srv_gen.c` 用的是**正确**实现）；对 `.aetb` 的 `crc@0xD8` 只记录不断言 |
| `tests/check_aetb_layout.py` | **是（2 处）** | `emit-aki` 的 `u32(b,0xD8) == 0`（应改为"非零"）；`crc-emitter-equals-validator` 的实算值文字 |
| `tests/mutation_check.sh` | **否** | 无 CRC 相关变异 |
| 乘积 `.aetb/.aeb/.aki/.hda/.srv` 字节 | **是** | 但这正是修复目的；无 golden 哈希锁定它们 |

> 结论：**没有掩码哈希或 9 道门会因为这次修复而需要"改哈希"** —— 唯一要改的是
> `check_aetb_layout.py` 的两处，且是**收紧**（从"非零"改成"等于规范 CRC32"），不是放宽。

**修复步骤（建议一次提交内完成，按此顺序）**

1. `aetb_gen.c`：**删掉** 240 项私有表与私有 `crc32_calculate()`，改为
   `extern uint32_t calculate_crc32(const uint8_t *, size_t);`（`binary_format.c` 已导出、已在同一二进制内），
   `header_crc` 与 AethelID 校验都用它。收益：消灭一份重复实现。
2. `binary_weaver.asm`：把 `crc32_table:` 补成**256 项**、逐项等于 IEEE 表。
   注意 `binary_emit.asm` 里也有一张（**256 项但 1 项错**：索引 `0x1F` 是 `0x8d079d40`，应为 `0x8d080df5`），一并改正。
3. `format_common.c`：把 `aethel_calculate_crc32()` 改为调用 `calculate_crc32()`
   （或至少改成 `init=0xFFFFFFFF` + 末取反），消灭第三种变体。
4. 门禁收紧：
   - `crc-emitter-equals-validator` 从 `PENDING` **升级为断言**：
     对真实 `.aetb` 与真实 `.ae→.aki` 断言 `u32(b,0xD8) == zlib.crc32(b[:0xD8])`；
     再断言 `validate_aetb_header()` 接受真实产物、翻一字节拒绝（与 SRV 那条同形）。
   - `emit-aki` 的 `crc@0xD8 == 0` 判定改为参与上面的等式断言。
5. 新增变异三条：坏表回退、汇编表截断回退、`format_common` 变体回退 → 必须被检出。
6. 全量重跑 `make test` + `make test-mutation`；确认 rc=0 且变异 N/N。

**已冻结的实算值（供所有者批准后对照）**

```
standard vector                crc32("123456789") = 0xCBF43926   （国际参考值 ✅）
emitter 表                     aetb_gen.c: 240 项 / 112 不符
validator 表                   binary_format.c: 256 项 / 0 不符
shared helper                  format_common.c: 逐位, init=0x00000000, final_xor=no
assembly 表                    binary_weaver.asm: 128 项 / 16 不符
real .aetb header_crc@0xD8     stored=0x94958b09  canonical=0x9bc25d01  MISMATCH
real `.ae->.aki`  crc@0xD8     stored=0xFFFFFFFF （与内容无关）
real `.let->.aetb` crc@0xD8    stored=0xFFFFFFFF （与内容无关；该路径已废）
```

**为什么本轮仍未动手**：步骤 1–2 会改变**每一个** `.aetb/.aeb/.aki` 的 `0xD8` 与 `0x1E..0x1F`，
属于"全局字节变更"。引导链刚刚第一次端到端全绿（`Kernel ready.`），
本轮按裁定**只登记、不执行**，等所有者批准。

### 8.8 变异校验（D-73 相关 14 条，全部实测检出）

| # | 变异 | 目标 | 被抓到的检查 |
| ---: | :--- | :--- | :--- |
| 9 | 门禁自己的冻结表 `constant_truth` 0x60→0x61 | 门禁自检 | `emit-aetb` |
| 10 | `aetb_gen.c`：`constant_truth_offset = current_offset + 1` | `.ae→.aetb` | `emit-aetb` |
| 11 | `aetb_gen.c`：`constant_truth_size - 1` | `.ae→.aetb` | `consumer-zones` |
| 12 | `.aeb` 路径把 0x70 加 1 | `.ae→.aeb` | `aeb-equals-aetb` |
| 13 | `aethel_layout.inc` 改成过期 | 汇编视图 | `layout-inc-fresh` |
| 14 | `_weave_aki_structure`：mode 写回 0x78 | `.ae→.aki` | `emit-aki` |
| 15 | `_weave_aki_structure`：CRC 写回 0xFC | `.ae→.aki` | `emit-aki` |
| 16 | `_weave_aki_structure`：偷偷写 build/version@0xD0 | `.ae→.aki` | `emit-aki` |
| 17 | `hda_gen.c`：act/flow 写回 0x40 | `.ae→.hda` | `emit-hda` |
| 18 | `srv_layout.h`：`SRV_OFF_SCHEMA_OFF` 0x60→0x61 | `.ae→.srv` | `emit-srv` |
| 19 | `let_weaver_bridge.c`：把 `.let→.aetb` 重新接上 | 已废路线 | `deprecated-let-refused` |
| 20 | `binary_format.h`：`SRV_MAGIC` 退回 `0x21525653`（`SVR!`） | magic 常量 | `magic-constants` |
| 21 | `format_common.h`：`MAGIC_SRV` 退回 `0x21525653` | magic 常量 | `magic-constants` |
| 22 | `binary_format.c`：`validate_srv_header()` 退回 `srv_header_t` 的过时 `crc@0xC8` | SRV 校验端 | `srv-magic-validator` |

> 变异harness 的 `restore_sources` 本轮已扩到 `core/toolsC` + `core/toolsASM` + `tests/`：
> 早先只快照 `core/toolsC`，于是我新加的 `.asm` 与检查脚本变异会在多次运行之间**累积**
> （实测：三条 AKI 变异都报同一条 `emit-aki` FAIL，因为第一条的 mode 改动没被还原）。
> 修好后每条变异的 FAIL 都指向它自己的那条断言。

> **同时修掉一处"侥幸检出"**：既有变异 `symtab-bytes-not-elements`（E-0.5）原本只靠
> `e0_assert.py::big-symtab` 的**行为**断言检出 —— 而那个越界写是否真的崩，
> 取决于分配器与堆布局（本轮因为 `binary_format.h` 一处常量改动导致重编译、堆布局移动，
> 该变异**不再崩**，于是"未检出"）。已在 `big-symtab` 里**新增确定性结构断言**
> （元素数组必须用 `ENSURE_ELEM_CAPACITY(..., sizeof(AETBSymbol|AETBRelocation))` 扩容），
> 行为断言原样保留 → 该变异现在**确定**被检出：
> `FAIL big-symtab: the symbols array is not grown with ENSURE_ELEM_CAPACITY(..., sizeof(AETBSymbol))`。
> 这是**增强**，不是改动既有判据。

另有**编译期**两条（不进变异循环，因为正确行为就是"编译不过"）：

| 变异 | 结果 |
| :--- | :--- |
| `aetb_layout.h` 的 `AETB_OFF_STRTAB` 0xC0→0xC1 | `_Static_assert` 失败 → **编译失败** |
| `binary_format.h` 里 `aetb_header_t` 的 `symtab`/`strtab` 互换（仍是 256 字节） | `_Static_assert` 失败 → **编译失败**（4 条断言同时报） |

真实输出：

```
$ # AETB_OFF_STRTAB 0xC0 -> 0xC1
aetb_layout.h:159:16: error: static assertion failed due to requirement
  '__builtin_offsetof(aetb_header_t, strtab_offset) == 193U': D-73: strtab is frozen at 0xC0
make rc=2

$ # aetb_header_t 的 symtab/strtab 互换
aetb_layout.h:157:16: error: static assertion failed ... 'symtab_offset) == 176U': D-73: symtab is frozen at 0xB0
aetb_layout.h:159:16: error: static assertion failed ... 'strtab_offset) == 192U': D-73: strtab is frozen at 0xC0
aetb_layout.h:188:16: error: static assertion failed ... 'symtab_size) == 184U': symtab size at 0xB8
aetb_layout.h:190:16: error: static assertion failed ... 'strtab_size) == 200U': strtab size at 0xC8
make rc=2
```
