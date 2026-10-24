# EMIT-PLACEHOLDERS — `.aetb` / `.aeb` / `.hda` / `.srv` 占位符清点

> **依据**：`AethelOS/docs/MAINLINE.md` §5 **E-0.6** 与附录 B 裁定 **D-47**
> （"编译器必须工业级：清点并消灭 `.aetb`/`.aeb`/`.hda`/`.srv` 的所有占位符"）。
> **基准**：Aethelium 本轮改动后的实现（`--emit aetb|aeb|hda|srv`）。
> **口径**：每一项只有三种结论之一 —— **已消灭** / **需设计输入**（写清缺什么）/ **故意保留**（写清理由）。
> 另有 **待所有者裁定** 一节，收拢"设计文档之间或设计 vs 代码之间冲突、本轮不发明"的条目。
>
> **本轮更新（D-73）**：**R-1 已关闭** —— AETB 头偏移**以实现为准**，设计 `.txt`
> 第五部分的 AETB 表作废。冻结表、唯一权威常量头与机器门禁见 §3.0。

清点方法：逐条读发射代码的**显式偏移写入**，而不是读结构体注释；`.srv` 的权威是
`AethelOS/docs/design/AethelOS 二进制及目录结构.txt` 第四部分，`.hda` 是第三部分，
`.aetb`/`.aeb` 是第五部分。可复现命令见每节末尾。

---

## 0. 本轮结论速览

| 发射路径 | 已消灭 | 需设计输入 | 故意保留 | 待裁定 |
| :--- | ---: | ---: | ---: | ---: |
| `.srv` | 7 | 0 | 3 | 1 |
| `.hda` | 2 | 3 | 3 | 1 |
| `.aetb` / `.aeb` | 4 | 4 | 3 | 4 |
| 零尾段（四个格式共用一对字段） | 4 | 0 | 0 | 0 |

本轮新发现并**当场修掉**的两个真缺陷（不是占位符，但同一批取证时被 AddressSanitizer 抓到）：

1. **AETB 符号表/重定位表按字节扩容**（`core/toolsC/aetb/src/aetb_gen.c` 的
   `ENSURE_CAPACITY` 用在**元素数组**上，`realloc(ptr, capacity)` 少了
   `* sizeof(element)`）。条目数一过初始容量 1024 就越界写堆：大镜像编译到一半
   `Abort trap: 6`（malloc 报堆损坏）。已加 `ENSURE_ELEM_CAPACITY` 并修好；
   回归在 `tests/e0_assert.py big-symtab`（1100 个函数）与
   `tests/mutation_check.sh symtab-bytes-not-elements`。
2. **AethelID 熵来自 `rand()`**（`aetb_gen.c` 旧 `srand(time(NULL))`）：
   同一秒里的两次编译产物都不同，且 id 与产物毫无关系。已改为
   `splitmix64(构建时钟, "AETB" 标签)` 的确定性展开；配合 `SOURCE_DATE_EPOCH`
   可整文件逐字节复现（`.aeb == .aetb` 的断言就建立在这一点上）。

---

## 1. `.srv`（设计第四部分，偏移逐字段冻结）

实现：`core/toolsC/compiler/src/formats/srv/srv_gen.c`（重写），
头部一律用显式偏移 `srv_poke_*` 写字节，CRC 在 `0xFC` 覆盖 `0x00..0xFB`。

| 偏移 | 字段 | 结论 | 说明 |
| ---: | :--- | :--- | :--- |
| `0x00` | `magic "SRV!"` | 已消灭 | 常量 `MAGIC_SRV` |
| `0x04` | `version` | 已消灭 | `FORMAT_VERSION_V1` |
| `0x08` | `flags` | 故意保留 | `.txt` 未定义该字段；沿用上一轮 `.hda` 冻结的产品约定写 0 |
| `0x0C` | `machine_type` | 已消灭 | 由 `--isa` 决定（`0x3E` x86-64 / `0xB7` ARM64） |
| `0x10` | `sphere/id` | 已消灭（半） | 由 `--srv-domain` / `--srv-function` 派生喂进 12 字节负载；见"待裁定 R-2"（`id_type` 被 `aethel_id_generate` 忽略） |
| `0x30` | `srv/genesis` | 已消灭 | 取真实 `@entry` 偏移；**取不到即编译报错**，绝不写 0 占位（`tests/corpus/negative/e0_srv_missing_entry.ae`） |
| `0x38` | `sip/policy` | 已消灭 | `--srv-sip-policy <hex>`；缺省 `0` = 默认拒绝（fail-closed），且**由调用方显式给出**而不是恒 0 |
| `0x40/0x48` | `act/flow` | 已消灭 | 实际写入布局（偏移 0x100 起） |
| `0x50/0x58` | `mirror/state` | 已消灭 | 实际 MirrorState 段（可为 0） |
| `0x60/0x68` | `schema/nexus` | 已消灭 | 承载第三段数据。**设计里 SRV 没有 ConstantTruth 槽**，旧实现往 `constant_truth_offset` 写 = 臆造字段，已按设计改为 `schema/nexus` |
| `0x70` | `privilege/lvl` | 已消灭 | `--srv-privilege`（缺省 0 = 最低） |
| `0x74` | `mode/behavior` | 已消灭 | `--srv-mode`（0 仅沙盒 / 1 仅架构师 / 2 共有，缺省 2） |
| `0x75..0xFB` | 保留 | 故意保留 | 设计未定义，保持零，不臆造字段 |
| `0xFC` | `header/crc` | 已消灭 | 标准 CRC32 覆盖 `0x00..0xFB`（旧实现用通用助手的 `0xD8` 位置 = 另一套布局） |

**已消灭的恒 0 占位**：`srv_id`、`srv_type`、`sip_policy`、`priv_level` 四个字段
与 `format_specific[14] = 0x02` 写死模式：旧实现里前四个恒 0、第五个写死。
现在 9 个 setter **全部被 `srv_generate_image_ex()` 真实调用**，输入来自 CLI/AECF。

复现：
```
SOURCE_DATE_EPOCH=1770000000 build/output/aethelc tests/corpus/positive/e0_srv.ae \
  -o /tmp/x.srv --emit srv --srv-domain idc --srv-function broker \
  --srv-sip-policy 0x1F --srv-privilege 3 --srv-mode 1 \
  --isa x86_64 --target kernel --mode architect
python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only srv-header
```

---

## 2. `.hda`（设计第三部分）

实现：`core/toolsC/compiler/src/formats/hda/hda_gen.c`（上一轮已按偏移重写，本轮清点并补统计）。

| 偏移 | 字段 | 结论 | 说明 |
| ---: | :--- | :--- | :--- |
| `0x00` | `magic "HDA!"` | 已消灭 | |
| `0x04` | `version` | 已消灭 | |
| `0x08` | `flags` | 故意保留 | `.txt` 未定义；产品约定 0 |
| `0x0C` | `machine_type` | **需设计输入** | 写死 `0x3E`（x86-64），**不随 `--isa aarch64` 变化**。缺的输入：`.hda` 是否允许 ARM64？若允许，应像 `.srv` 一样由 `--isa` 决定 |
| `0x10` | `binding/id` | **需设计输入** | 由字面量 `"hardware"`/`"generic"` 派生（`hda_generate_aethel_id("hardware","generic",...)`）。缺的输入：硬件分类/类型从哪份清单来？设计只写 `Aethel/Driver/Category/Type`。建议加 `--hda-category` / `--hda-type`（与 `--srv-*` 同构），由 AECF 提供 |
| `0x30` | `contract/pt` | **已消灭（本轮）** | 取真实 `@entry` 偏移，与 `.srv` 的 `srv/genesis` 走**同一条链**（`aethelc_main.c` 的 `emit_genesis`）；单元没有 `@entry` 即**编译报错**，绝不写 0。实测 `Keybd.hda`：修复前 `0x0` → 修复后 `0x15C9`（该处是真实函数序言 `55 48 89 E5 …`；编译器语料夹具 `hda_entry.ae` 为 `0x2A`，因为 `@entry` 不是首个函数）。见 `docs/COMPILER-SILENT-DEFECTS.md §6` |
| `0x38..0x57` | `hw/blueprint[4]` | **需设计输入** | 由 `HdaEmitOptions::device_type_id` / `hw_fingerprint` **显式**给出（当前 0）。缺的输入：硬件逻辑特征指纹由谁计算、什么格式 |
| `0x58` | `sip/requirement` | **需设计输入** | 由 `HdaEmitOptions::sip_requirement` 显式给出（当前 0 = 最低要求）。**注意**：修复前它的 setter 写的是 `format_specific[8]` = **0x78**（错位），本轮改为按设计偏移 `0x58` 写。缺的输入：等级枚举与来源 |
| `0x5C` | `mode/support` | 故意保留 | `0x03`（沙盒 + 架构师都可装载）= 设计允许的最大集合。由 `HdaEmitOptions::mode_support` 显式给出；修复前 setter 写 `format_specific[12]` = **0x7C**（错位），本轮改为 `0x5C`（且只写 1 字节，不再覆盖 `0x5C..0x5D`） |
| `0x60/0x68` | `act/flow` | 已消灭 | 真实布局，由 `hda_header_set_act_flow()` 写；本轮 `Keybd.hda` 的 ICC 调用点均为 6 字节槽 |
| `0x70/0x78` | `mirror/state` | 已消灭 | 真实布局（可为 0） |
| `0x80` | `bridge/id` | 故意保留 | 全零 = "不要求特定内核桥接协议"，是有意义的值而非缺省占位 |
| `0xFC` | `header/crc` | 已消灭 | 覆盖 `0x00..0xFB` |
| 尾随段 | 配置表 | 故意保留 | 设计的 HDA 头**没有** ConstantTruth 槽；若有数据则紧随 MirrorState 写出，装载器按两段推得位置（已在 `hda_gen.c` 注释声明） |

**`.hda` 侧的 setter 现在全部有真实调用者**（`hda_generate_image_ex()`）：
`contract_entry`(0x30)、`device_info`(0x38/0x40)、`sip_requirement`(0x58)、
`mode_support`(0x5C)、`act_flow`(0x60/0x68)、`mirror_state`(0x70/0x78)。
重复的 `hda_header_set_init_entry()`（与 `contract_entry` 写同一个 0x30 的第二个名字）
已删除。这一条属于「零调用者 setter」同类清扫，见 §4。

复现：
```
SOURCE_DATE_EPOCH=1770000000 build/output/aethelc \
  /Users/jyld/Documents/GitHub/AethelOSDEV/AethelOS/Complete/src/Hardware/input/Keybd.ae \
  -o /tmp/Keybd.hda --emit hda --isa x86_64 --target kernel --mode architect
python3 - <<'PY'
import struct
d=open('/tmp/Keybd.hda','rb').read()
off,sz=struct.unpack_from('<QQ',d,0x60); c=d[off:off+sz]
cp=struct.unpack_from('<Q',d,0x30)[0]
import re
print("contract/pt@0x30 =",hex(cp)," entry body:",d[off+cp:off+cp+6].hex())
print("slots:", [hex(m.start()) for m in re.finditer(b'\x0f\x05\x90\x90\x90\x90', c)])
PY
```

---

## 4. 「零调用者 setter / 声明了没人写」同类清扫（本轮新增）

`.hda` 的 `contract/pt` 之所以长期是 0，机制是**声明了一个 setter 却没有任何调用者**。
本轮把这一类当成一个可扫描的门禁：
`tests/scan_silent_defects.py`（SD-6 段）统计每个
`*_header_set_*` / `*_set_*` / `*_setup_*` 定义的调用点（**只数 `.c`**，头文件里的
声明不算），并在 `e0_assert emit-setters-live`（`--gate`）里作为门禁。
判定分两档：

* **HARD**：发射路径（`formats/**`）上的零调用者 setter，且它写的字段**没有别的写入者**
  ——这正是 `hda_gen.c` 修复前的形状；
* **WARN（如实登记）**：字段由别的机制真正写入，或整个模块未被派发。

| 位置 | 函数 | 结论 |
| :--- | :--- | :--- |
| `formats/aki/aki_gen.c` | `aki_header_set_sip_vector` / `_genesis_point` / `_mode_affinity` / `_vcore_scheduler` / `_aethela_engine` | **登记**：零调用者，且内部写 `format_specific[]` / `extended_metadata[]` 的**旧结构体相对偏移**；`.aki` 头的设计偏移由汇编织体写（`binary_weaver.asm` 引用 `aki_layout.h` 的 `AKI_OFF_*`） |
| `formats/ax/ax_gen.c` | `ax_header_set_tree_config` / `ax_header_set_tree_metadata` | **登记**：零调用者；整个 `ax` 模块**未被 `aethelc_main.c` 派发**（`FORMAT_AX` 无引用） |
| `frontend/hardware_gates.c` | `hw_setup_interrupt_gate` / `hw_setup_syscall_gate` / `hw_setup_efi_gate` / `hw_setup_exception_gate` | **登记**：零调用者、未在任何被包含的头文件导出 |
| `frontend/parser/aec_parser.c` | `parser_set_string_table` | **登记**：零调用者 |
| `formats/hda/hda_gen.c` | `hda_header_set_contract_entry` / `_device_info` / `_sip_requirement` / `_mode_support` / `_act_flow` / `_mirror_state` | **本轮修好**：全部有真实调用者 |

复现：`python3 tests/scan_silent_defects.py --root . --no-consumer --gate`
（`hard=0` 才通过；12 条登记项以 `WARN  SD-6 dead-setter …` 列出）。

---

## 2b. 零尾段（PulseMemory / BSS）—— **D-79，本轮已消灭**

**所有者裁定 D-79**：任何产物都必须**声明**零尾段（无初值顶层全局）的**起点与大小**，
装载器据此零写，**不得**再靠 64 KiB 兜底猜。此前：

* `.aetb`/`.aeb` 的 `mirror/state` 恒 0（`aetb_gen_emit_mirror_state()` 零调用者），
  无初值全局被寻址到文件末尾之后却没有任何声明；
* `.aki` 有 size（`0xE8`）但没有起点，而且**全链路没有读取者**；
* `.hda`/`.srv` 完全没有这个概念。

现在四个格式用**同一对字段、同一偏移、同一语义**（`0xF0` u64 起点 / `0xF8` u32 大小；
`0xFC` 留给 `.hda`/`.srv` 的 header/crc，`.aetb`/`.aki` 保持保留——它们的 CRC 在 `0xD8`）：

| 字段 | 偏移 | 结论 | 说明 |
| :--- | ---: | :--- | :--- |
| `pulse/memory offset` | `0xF0` | **已消灭** | 恰等于**产物文件长度**：这段字节**不在文件里**；来源 `CodeGenerator::pulse_memory_size` |
| `pulse/memory size` | `0xF8` | **已消灭** | u32；`0` = 没有零尾 |
| `.aki` 等值别名 | `0xE8` / `0x0C` | 故意保留 | 既有读取者兼容；门禁断言 `0xE8 == 0xF8`、`0x0C == 0xF0`，**权威是 0xF0/0xF8** |

四个格式各自的权威常量：`AETB_OFF_PULSE` / `AKI_OFF_PULSE` / `HDA_OFF_PULSE` /
`SRV_OFF_PULSE`（`tools/gen_layout_inc.py` 汇出到汇编视图）。
D-73 的八个 AETB 冻结偏移**未移动一个字节**（用的是原本 `reserved u8[16]`）。

**装载器契约**：读该格式的 `pulse/memory` 对；进入入口前把 `[offset, offset+size)` 整段零写。
逐条证据与真实前后字节见 `docs/COMPILER-SILENT-DEFECTS.md §11`。

---

## 3. `.aetb` / `.aeb`（设计第五部分；D-45：核心完全相同，只有扩展名不同）

实现：头部由 `core/toolsC/aetb/src/aetb_gen.c::aetb_gen_finalize()` 写 `aetb_header_t`；
`--emit aeb` 与 `--emit aetb` 走**同一条发射路径**（`aethelc_main.c`），
`.aeb` 另有扩展名嗅探。逐字节同构由 `tests/e0_assert.py aeb` 断言。

| 偏移（实现） | 字段 | 结论 | 说明 |
| ---: | :--- | :--- | :--- |
| `0x00` | `magic "AETB"` | 已消灭 | |
| `0x04` | `version` | 已消灭 | |
| `0x08` | `app_type` | **需设计输入** | 恒 0。缺的输入：应用类型/子类型从哪来（设计未定义字段语义） |
| `0x0C` | `flags` | 已消灭 | 由 `-g` 决定（`AETB_FLAG_DEBUG`） |
| `0x10` | `logic/id` | 已消灭（半） | 旧实现 `srand(time(NULL)) + rand()`，与产物无关且不可复现；现为 `splitmix64(构建时钟, "AETB")` 的确定性展开。**仍非由应用身份派生**（设计说解密为 `User/App/Category/AppPath`）→ 见"待裁定 R-2" |
| `0x30` | `genesis/pt` | 已消灭 | 真实 `@entry` 偏移；入口是首个发射函数时 **0 是合法值**（不是占位），所以断言用"入口处确实是函数体"而不是"非 0" |
| `0x38` | `sip/context` | **需设计输入** | 恒 0。设计原文"由安装时决定" → 属于安装器而非编译器；编译器侧缺的输入：是否要提供 `--sip-context` 覆盖 |
| `0x40/0x48` | `act/flow` | 已消灭 | |
| `0x50/0x58` | `mirror/state` | 故意保留 | **恒 0**：带初值的全局量全部落在 ConstantTruth（`mc.truth`），编译器从不调用 `aetb_gen_emit_mirror_state()`。见"待裁定 R-3" |
| `0x60/0x68` | `constant_truth` | 已消灭 | 真实数据段 |
| `0x70/0x78` | `reloc_nexus` | 已消灭 | 真实重定位条目（`count × 16`） |
| `0x80/0x88` | `import_nexus` | **需设计输入** | 恒 0。外部依赖清单未实现（`extern` 符号目前只进 symtab）。缺的输入：导入清单的格式与来源 |
| `0x90` | `iya_link_id` | **需设计输入** | 恒 0。指向外层 `.iya` 容器包 ID —— 编译器**没有** `.iya` 生成器（MAINLINE BL-11），该字段只能由打包器填。缺的输入：`.iya` 的 AethelID 生成时机 |
| `0xB0/0xB8` | `symtab` | 已消灭 | 真实符号表（并修好了 >1024 条的堆越界） |
| `0xC0/0xC8` | `strtab` | 已消灭 | 真实字符串表 |
| `0xD0` | `mode_restriction` | 需裁定 | 恒 0（"必须沙盒"）见"待裁定 R-4" |
| `0xD8` / `0xDC` | `header_crc` / `total_crc` | 已消灭 / 故意保留 | `header_crc` 覆盖 `0x00..0xD7`；`total_crc` 无消费者，恒 0 |
| `0xE0` | `build_timestamp` | 已消灭 | `SOURCE_DATE_EPOCH` 可复现 |
| `0xE8/0xEC` | `build_version` / `compiler_version` | 故意保留 | 产品版本戳（`1` / `2026`）；设计未规定版本来源 |
| — | **头部偏移与设计文档不一致** | **已关闭（D-73）** | 以实现为准；冻结表见 §3.0，门禁 `tests/check_aetb_layout.py` |

### 3.0 AETB 头偏移：冻结表与机器门禁（**R-1 已关闭**，依 D-73）

**所有者裁定 D-73**（记录于 `AethelOS/docs/MAINLINE.md`，关闭 `R-1`）：

> **AETB 头偏移以「实现」为准**。`docs/design/AethelOS 二进制及目录结构.txt`
> 第五部分的 AETB 表（`reloc@0x60 / import@0x70 / iya@0x80 / mode@0xA0 / crc@0xFC`）
> **作废** —— 该文件是 `.txt`（效力最低，"规则 0"）。

**为什么以实现为准（一句话依据）**：真正在跑的生产者是按 `aetb_header_t` 编译的 C 代码，
`struct` 是可执行的事实，`.txt` 里的表只是主张；两者冲突时错的是那份主张。

冻结值（`0x00` 起算的 256 字节头）：

| 字段 | 偏移 | 类型 | 宽度 |
| :--- | ---: | :--- | ---: |
| `constant_truth` | `0x60` | `[offset, size]` | 16 |
| `reloc_nexus` | `0x70` | `[offset, size]` | 16 |
| `import_nexus` | `0x80` | `[offset, size]` | 16 |
| `iya_link_id` | `0x90` | `AethelID` | 32 |
| `symtab` | `0xB0` | `[offset, size]` | 16 |
| `strtab` | `0xC0` | `[offset, size]` | 16 |
| `mode_restriction` | `0xD0` | `u8` (+7 保留) | 1 |
| `header_crc` | `0xD8` | `u32`（覆盖 `0x00..0xD7`） | 4 |

**唯一权威定义**：`core/toolsC/compiler/src/formats/aetb_layout.h`。
发射端（`core/toolsC/aetb/src/aetb_gen.c`）、校验端
（`core/toolsC/compiler/src/middleend/codegen/binary_format.c`）、
消费端（`core/toolsC/compiler/src/main/aethelc_main.c` 的 `extract_zones_from_binary()`）
与共享头视图（`formats/common/format_common.h` 的 `AethelBinaryHeader`）都**引用**它，
并由该头里的 `_Static_assert` 逐条绑定到真实结构体上 —— 任一字段移动 1 字节就是**编译失败**。

汇编侧不能 `#include` C 头，所以 `tools/gen_layout_inc.py` 从这三个 `*_layout.h`
派生出 `core/toolsASM/include/aethel_layout.inc`（`%define`），
`--check` 会因过期而失败；汇编织造函数从此不再出现裸十六进制偏移。

**门禁**：

```sh
make -C Aethelium test-layout        # 只跑布局门禁
make -C Aethelium test               # 全量门禁（含本门禁）
python3 tests/check_aetb_layout.py --root . --aethelc build/output/aethelc
python3 tests/check_aetb_layout.py --root . --aethelc build/output/aethelc --only emit-aki
```

12 项检查（**只针对直接路径**）：`layout-inc-fresh`、`struct-offsets`、`emit-aetb`、
`aeb-equals-aetb`、`consumer-zones`、`emit-aki`、`emit-hda`、`emit-srv`、
`deprecated-let-refused`、`magic-constants`、`srv-magic-validator`、
`crc-emitter-equals-validator`（见 §4 P0）。
`PENDING` 不是 `PASS`：CRC 那一项永远打印实算值，且**整体判据只在没有 FAIL 时**为 `PASS`。

**直接路径只有一条（linker-less）**：`.ae → .aetb`（`aetb_gen.c`）、`.ae → .aeb`（同一条）、
`.ae → .aki`（`aki_generate_image()` + `_weave_aki_structure()`）、`.ae → .hda`（`hda_gen.c`）、
`.ae → .srv`（`srv_gen.c`）。四条偏移核实结果见 `docs/E0-COMPILER.md` §8.3。

**被取代的旧设计：`.let` 织造路线已中性化为"响亮失败"**。它曾在
`core/toolsASM/src/core/binary_weaver.asm::_weave_aetb_structure` 里写**作废的第五部分布局**
（`0x60`=reloc、`0x70`=import、`0x80`=iya、`0xA0`=mode、`0xFC`=crc），并且：
1. 头里声明了 reloc/import 表却**从不写出表体**（按 D-73 读会指到 EOF）；
2. 把 `app_priority` 写在 `0xA1` —— 落在 `iya/link/id`（`0x90..0xAF`）**内部**，覆写 AethelID。

一条会**静默产出错误布局**的路线比如无此路更糟。现在
`let_weaver_bridge.c::let_weave_to_target()` 对 `.let → {AKI,SRV,HDA,AETB}` 直接
`REFUSED`、rc=1、**不写任何产物**（实测四目标 rc=1 且文件不存在）。
源码**原地保留**（删除建议交所有者），函数头带 `RETIRED ROUTE -- DO NOT ADD CALLERS` 横幅。
`BIN`/`ROM` 不拒并写明理由（前者是扁平调试镜像、无 256 字节头；后者走同一个 C 生成器）。

**登记（不改）**：`AethelOS/docs/design/AethelOS 二进制及目录结构.txt` 第五部分的 AETB 表
**待所有者授权后就地标注作废**。本轮**只登记**，未触碰该文件（属所有者授权范围）。

**`.aeb` 特有**：没有额外字段。"独立可装载载荷"的一切差异只在扩展名与
`--emit aeb` 这个目标名上（D-45 明确要求**不改设计文档**）。
`--emit aeb` 也进入 `gen->use_syscall` 白名单，因此与 `.aetb` 的代码生成完全一致。

复现：
```
SOURCE_DATE_EPOCH=1770000000 build/output/aethelc tests/corpus/positive/e0_aeb.ae \
  -o /tmp/a.aeb  --emit aeb  --isa x86_64 --target kernel --mode architect
SOURCE_DATE_EPOCH=1770000000 build/output/aethelc tests/corpus/positive/e0_aeb.ae \
  -o /tmp/a.aetb --emit aetb --isa x86_64 --target kernel --mode architect
cmp /tmp/a.aeb /tmp/a.aetb && echo "byte-identical (D-45)"
python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only aeb
```

---

## 4. 待所有者裁定

| 编号 | 条目 | 事实（可复现） | 为什么本轮不发明 |
| :--- | :--- | :--- | :--- |
| ~~**R-1**~~ | ~~**AETB 头部偏移与设计第五部分不一致**~~ | **已关闭 —— 依 D-73**：以实现为准 | 裁定文本：`AethelOS/docs/MAINLINE.md` D-73。冻结表与机器门禁见 **§3.0** |
| **R-2** | **`aethel_id_generate()` 完全忽略 `id_type`** | `core/toolsC/compiler/src/formats/common/format_common.c:284` 起的函数体从不读该参数；身份只体现在 12 字节加密负载里（本轮的 `.srv` 把 domain/function 的 FNV 指纹放进负载） | 设计说 AethelID 的可解密负载承载 `Aethel/Srv/Domain/Function`；把 `id_type` 编进哪一段（负载？熵派生？新字段？）是 ABI 决定，编译器不能单方面定 |
| **R-3** | **AETB 的 MirrorState 恒为空** | `aetb_gen_emit_mirror_state()` 的唯一调用点是"未注册全局量的 8 字节零占位"分支；带初值的全局量全部进 `mc.truth`（ConstantTruth） | 设计说 `MirrorState` 是"应用运行状态空间"、`ConstantTruth` 是"不可更改的真理"。把**可写**全局量放进 ConstantTruth 是既成事实，改判需要所有者定可写全局量的段归属 |
| **R-4** | **`mode_restriction` 恒 0** | `aetb_gen_finalize()` 写 `hdr.mode_restriction = 0`（沙盒必需） | 编译器的 `--mode` 是**构建语义模式**（决定 Rimport/罢工资格），不是**运行时限制**；两者是否同一个概念、装载器以谁为准，需裁定 |
| **R-5** | **`.hda` 是否允许 ARM64** | `hda_gen.c` 写死 `machine_type = 0x3E`，`--isa aarch64` 时仍是 x86-64 | 见 §2；与 `.srv` 的 `--isa` 派生不一致，属产品能力范围而非语法问题 |
| **R-6** | **`.srv` 硬实参 > 3 个** | `docs/ICC.md §2` 的四寄存器矩阵只定义 `RDI/RSI/RDX` 三个入参 | 保守解释：**超过 3 个实参 = 编译报错**（`tests/corpus/negative/e0_icc_too_many_args.ae`）。若设计要支持第 4 个操作数（例如弹性上下文寄存器组），需所有者指定寄存器与顺序 |
| ~~**P0**~~ | ~~magic 有两个拼写，`SRV_MAGIC` 是错的~~ | **已关闭（所有者授权，本轮修）**：`binary_format.h` 的 `SRV_MAGIC` 由 `0x21525653`（字节 `SVR!`）改为 `0x21565253`（`SRV!`）；`validate_srv_header()` 同时改为读**活布局** `crc@0xFC`（原来基于过时的 `srv_header_t`、读 `crc@0xC8`，所以对真实 `.srv` 双重必败）。**不改变任何产物字节**（发射端本来就是对的） | 门禁 `magic-constants`（10 处拼写 + 8 个编译期值 + 4 个真实产物）与 `srv-magic-validator`（真实 `.srv` 过 / 翻一字节不过）已升级为**实际断言**，不再是 PENDING |
| **P0** | **CRC32 有三套实现，且发射端那套是坏的** | 见 §4.1；`header_crc@0xD8` 实测与标准 CRC32 不符，`binary_format.c::validate_aetb_header()`（正确 CRC32）会拒绝**每一个**真实 `.aetb`/`.aeb` | **本轮不修**：修它会改变**所有**产物的字节 → 需重新锁定全部掩码哈希与 9 道门；引导链刚第一次全绿。门禁 `crc-emitter-equals-validator` 报 `PENDING` 并打印实算值（含 `.ae→.aki` 与 `.let→.aetb` 的 `crc@0xD8 = 0xFFFFFFFF`：汇编层表被截断到 128 项后累积塌成 0，与内容完全无关）。**可直接执行的修复方案 + 精确重锁清单见 `docs/E0-COMPILER.md` §8.7.1**（核对结论：无掩码哈希需要改）。**待所有者批准** |
| **R-7** | **`Err/Sip!` 不可书写** | 该状态字在 `docs/ICC.md §4` 与编译器 ABI 表里都有，但 `!` 不是 Aethelium 标识符字符（`aec_lexer.c` 标识符字符集 = 字母数字 + `_`（禁） + `/` + `-`） | 名字是否要改成可书写形式（如 `Err/SipB`），还是保留"不可书写但可被诊断提示"的现状，需裁定 |

---

### 4.1 P0（潜伏缺陷）：三套 CRC32，发射端那套是坏的

`header_crc@0xD8` 是 D-73 冻结的 8 个字段之一，但**它的值不是 CRC32**：

| 实现 | 位置 | 表 | init | 末取反 |
| :--- | :--- | :--- | :--- | :--- |
| AETB 发射端 | `core/toolsC/aetb/src/aetb_gen.c` 的静态 `crc32_table[256]` | **只有 240 项**，其中 **112 项**与 IEEE `0xEDB88320` 不符 | `0xFFFFFFFF` | 是 |
| AETB 校验端 | `core/toolsC/compiler/src/middleend/codegen/binary_format.c` | 运行时生成，256 项，**0 项**不符 | `0xFFFFFFFF` | 是 |
| 共享助手 | `core/toolsC/compiler/src/formats/common/format_common.c` | 逐位，无表 | `0x00000000` | **否** |
| 汇编织造层 | `core/toolsASM/src/core/binary_weaver.asm` | **只有 128 项**（应为 256），16 项不符 | `0xFFFFFFFF` | 是 |

实算值（门禁 `crc-emitter-equals-validator` 每次都打印）：

```
standard vector            crc32("123456789") = 0xCBF43926   （国际参考值）
real .aetb header_crc@0xD8 stored=0x94958b09  canonical=0x9bc25d01  MISMATCH
real `.let->.aetb` crc@0xD8 stored=0xFFFFFFFF （与内容无关）
```

汇编层表被截断到 128 项后，索引 ≥128 落到零区，累积寄存器塌成 0，
末取反恒得 `0xFFFFFFFF` —— 所以 `.let` 织造出的头 CRC 与内容**完全无关**。

**后果**：只要 `validate_aetb_header()` 被真正接线到装载路径，**每一个**真实产物都会被判
`CRC mismatch`。目前它是潜伏的（没有消费者调用它）。

**为什么本轮不修**：修它必然改变所有产物字节 → 需重新锁定 `tests/hashes.sha256` 与全部
9 道门；引导链刚第一次端到端全绿，此刻引入全局字节变更风险过高。
门禁以 `PENDING`（**不是 PASS**）报出全部实算值，`docs/E0-COMPILER.md` §8 同步登记为 P0。

---

## 5. 一处**记录在案但不属于占位符**的观察

`docs/ICC.md §10` 写"`Sys/Info`（32 字节，8 × u64）"——8 个 u64 是 64 字节，
而 AethelOS 参考实现 `Complete/src/DMKkernel/icc/ICC.ae:940` 的
`ICC/INFO/STRUCT/BYTES = 32` 只预检/检查 32 字节，却写了 `out[0..7]`（64 字节）。
**两个读数都导出为 ABI 常量**（`Sys/Info/Span/Min = 32`、`Sys/Info/Bytes = 64`），
不替所有者选一个。这属于 AethelOS 侧实现与文档的冲突，已在本轮总结里单独上报。
