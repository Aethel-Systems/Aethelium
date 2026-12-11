# COMPILER-SILENT-DEFECTS — 六条「不报错但编错码」缺陷的修复与封锁

> **范围**：Aethelium 编译器线本轮工作。消费者 `AethelOS` 只读参考，本轮**未改**
> `AethelOS/Complete/**`、`Genernal/**`、`script/**`、`docs/**`。
> **口径**：每一项只有三种结论 —— **已修**（有前后字节证据）/ **已封锁**（编译期报错
> 或字节级断言，配变异）/ **如实登记**（本轮不改，写清理由与需要谁裁定）。
> **没有跑通的**一律写「未跑通」，不冒充 PASS。

---

## 0. 本轮结论速览

| 编号 | 缺陷 | 结论 | 封锁手段 | 变异 |
| :--- | :--- | :--- | :--- | :--- |
| SD-1 | `Mem/LoadU8/U16/U32` 被编成 64 位读 | **已修** | `e0_assert narrow-load` | `narrow-deref-goes-64-bit` |
| SD-2 | `const A = B * N` 常量算术不折叠 | **已修** | `e0_assert const-fold` + 负语料 `const_not_constant.ae` | `const-cell-left-zero` |
| SD-3 | `X\field` 整数基底静默解析成偏移 0 | **已修** | `e0_assert field-base` + 负语料 ×2 | `field-base-offset-zero` |
| SD-4 | 端口 >0xFF 漏发 `0x66` | **已修** | `e0_assert port-imm16` | `port-prefix-dropped` |
| SD-5 | 顶层无初值标量全局不可读 | **已修** | `e0_assert scalar-global` | `scalar-global-unreadable` |
| SD-6 | `.hda` `contract/pt@0x30` 恒 0（零调用者 setter） | **已修** | `e0_assert hda-entry` + `e0_assert emit-setters-live` | `hda-contract-entry-zero`、`hda-setter-loses-its-caller` |
| SD-7 | 零尾段（PulseMemory/BSS）**无人声明**（D-79） | **已修** | `e0_assert zero-tail` + `scan_silent_defects` SD-7 | `zero-tail-size-zero`、`zero-tail-offset-plus-one`、`aki-pulse-alias-dropped` |
| SD-8 | `continue` 被编成**空操作** | **已修**（`for`/`match` 已实现） | `e0_assert continue-loop`/`for-loop`/`match` + 负语料 ×3 + `scan_silent_defects` SD-8 | `continue-becomes-noop`、`break-outside-loop-silent`、`for-loop-silently-dropped`、`match-arms-dropped` |
| SD-9 | `hardware{}` 块内 `return` 被"静默降级" | **实测证伪**（块内控制流本就正确发射） | `e0_assert hardware-return` + 正语料 `hardware_return.ae` + `scan_silent_defects` SD-9 清点 | `hardware-block-body-dropped` |
| SD-12 | 契约头注释"前导 `/` 化石"（`[8] "/AEFS/ANC"`） | **已修**（数值本就正确）+ 新增门禁 | `check_layout_comment_lengths.py` + `e0_assert layout-comment-lengths` | `layout-comment-fossil-restored` |
| SD-11 | `&(E as ptr<S>)\field[…]` 取到**内容**而非**地址** | **已修**（所有者裁定：取地址；规范已补写进手册） | `e0_assert cast-field-addr` + 正语料 `cast_field_addr.ae` + `scan_silent_defects` SD-11 段 | `cast-field-addr-evaluates-value` |
| SD-10 | `&EXPR as T + K` 静默丢 `+ K`（优先级） | **已修** | `e0_assert cast-add` + 正语料 `cast_add_precedence.ae` + 悬空运算符硬报错 + `scan_silent_defects` SD-10 清点 | `cast-precedence-reverted`、`cast-add-silently-dropped` |

「不许静默」的三层落地：

1. **编译期硬报错** —— 整数基底字段访问、不可折叠的常量/全局初值、无 `@entry` 的
   `.hda`：一律 `rc != 0` 且**不产出任何产物**；
2. **字节级断言** —— 窄宽度读写、端口 `0x66`、常量折叠、`contract/pt` 的真实前后字节；
3. **全仓同类扫描** —— `tests/scan_silent_defects.py`（六类各一段），已并入 `make test`。

回归：`make -C Aethelium test` 全绿（ISA 金样 / 正负语料 37 项 / `e0_assert` 15 项 /
`check_aetb_layout` / `scan_silent_defects --gate`）；`cd AethelOS && make all` 成功。
变异：`tests/mutation_check.sh` = **29/29 全部被检出**（其中 7 条是本轮新增）。

---

## 1. SD-1 — 窄宽度返回值必须按声明宽度截断

### 根因

`aec_codegen.c` 的表达式发射器里，一元 `*`（解引用）**无条件**发射
`REX.W mov rax,[rax]`：

```c
if (strcmp(op, "*") == 0) {
    if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
    return (mc_emit_u8(&ctx->code, 0x8B) || mc_emit_u8(&ctx->code, 0x00)) ? -1 : 0;
}
```

它不看被指对象的宽度，`return` 语句也不看函数的声明返回类型。于是

```ae
func Mem/LoadU8(addr: UInt64) : UInt8  { let p: ptr<UInt8>  = cast<ptr<UInt8>>(addr);  return *p }
func Mem/LoadU16(addr: UInt64) : UInt16 { … }
func Mem/LoadU32(addr: UInt64) : UInt32 { … }
func Mem/LoadU64(addr: UInt64) : UInt64 { … }
```

四个函数体**逐字节相同**。`Find/Module` 的
`if (Mem/LoadU32(mt + 0x08) as UInt64) != MTV { return 2 }` 把
`version‖count` 一起读进返回值，`version == 1` 变成 `0x00000003_00000001`，
于是"模块表里没有 Entry.aki"——而表里明明是它。

### 本质偏移 / 反汇编证据（前后同源对比，反向补丁编译器见 §9.1）

同一份夹具（`l8/l16/l32/l64` 四个具名函数），`--emit bin --bin-flat`：

| 宽度 | 修复前 | 修复后 |
| :--- | :--- | :--- |
| `UInt8` | `48 8B 00`（mov rax,[rax]） | `0F B6 00`（movzx eax,byte [rax]） |
| `UInt16` | `48 8B 00` | `0F B7 00`（movzx eax,word [rax]） |
| `UInt32` | `48 8B 00` | `8B 00`（mov eax,[rax]，写 EAX 自动清 RAX 高 32 位） |
| `UInt64` | `48 8B 00` | `48 8B 00`（不变） |

实测字节计数：修复前 `488b00 ×4`；修复后 `0fb600 ×1 / 0fb700 ×1 / 488b00 ×1`。
`return` 处另加按声明宽度的收窄（`movzx eax,al` / `movzx eax,ax` / `mov eax,eax`），
所以 `Mem/LoadU32` 的调用点即使写 `as UInt64` 也拿不到邻居 4 字节。

### 修法

* 新增只读类型查询 `mc_static_type_name()`（覆盖标识符 / `as ptr<T>` / `cast<ptr<T>>(x)` /
  字段访问 / `&x`，取不到就返回 NULL，**绝不默认 64 位**）；
* `mc_deref_scalar_width()` 只对**标量**被指类型返回 1/2/4（聚合体与未知类型保持原行为，避免
  无关字节漂移）；
* `mc_emit_deref_load()` 按宽度发射正确指令，x86 与 aarch64 两个后端共用；
* `McCtx::current_func_return_type` + `mc_emit_truncate_acc_to_type()` 在 `return` 处收窄
  （`Bool` 故意排除：它本身已归一化成 0/1，把任意非零值截到 AL 会把"真"变成"假"）。

### 封锁

* `e0_assert narrow-load`：逐宽度断言 `0fb6000fb6c0c9c3` / `0fb7000fb7c0c9c3` /
  `8b0089c0c9c3` / `488b00c9c3`，并断言**窄宽度产物里不得出现 `488b00`**；
* 变异 `narrow-deref-goes-64-bit`（把 `width == 1` 分支关掉）→ 断言 FAIL：
  `narrow-load: the UInt8 dereference is not '0fb6000fb6c0c9c3' … ActFlow=…488b000fb6c0c9c3…`。

---

## 2. SD-2 — 常量算术必须真折叠，折叠失败必须报错

### 根因

两处叠加：

1. `mc_eval_const_expr()` 的二元分支只认 `+ - | & ^ << >>`，**不认 `* / %`**：

   ```c
   else if (strcmp(op, "&") == 0) *out = l & r;
   else if (strcmp(op, "^") == 0) *out = l ^ r;
   …
   else return -1;          /* `*` 落到这里 */
   ```
2. 常量注册循环对折叠失败**什么都不做**（`if (eval == 0) { …注册… }` 没有 `else`），
   随后的 ConstantTruth 落盘同样是
   `else if (eval == 0 && storage_size <= 8) memcpy(...)`——失败即**静默 8 字节 0**。

于是 `const PROBE/BYTES = PROBE/FIELDS * 8`：名字没进常量表、单元是 0，而
`PROBE/FIELDS * 8` 在运行期算出 64。`if FIELDS*8 != BYTES { Err/Stat }` 每次调用都触发。

### 本质偏移 / 反汇编证据

同一夹具 `defect-const-arith.ae`：

| 位置 | 修复前 | 修复后 |
| :--- | :--- | :--- |
| `probe/bytes()` ActFlow | `48 8D 05 E9 07 00 00` + `48 8B 40 00`（lea 到数据单元再 64 位读） | `48 C7 C0 40 00 00 00`（mov rax,0x40，真折叠） |
| ConstantTruth 单元 | truth 偏移 `0x1F4` → **文件偏移 `0x8F4`**，8 字节 `00…00` | 同址 `40 00 00 00 00 00 00 00` |
| truth 区差异 | —— | **全 2048 字节里只有 1 个字节位置不同**（即该单元） |

> 文件偏移 `0x8F4` 与另一条线在 `AethelOS/docs/handover/evidence/icc-context-fix/`
> 记录的"8 字节全 0"**逐字节一致**，本轮用反向补丁编译器独立复现。

### 修法

* `mc_eval_const_expr` 增加 `*`，并补上同族缺失的 `/`、`%`（除数为 0 = 折叠失败）；
* 常量声明：`const` 的初值不是数组字面量、又折叠不出来 → **硬报错**
  `Constant '<name>' initializer is not a compile-time constant (line N); SD-2: constant arithmetic must fold`；
* 顶层全局标量初值折叠不出来 → **硬报错**（否则该单元会被静默写成 0）。

实测：全仓（Aethelium 语料 + AethelOS 29 文件单元）中**没有**任何"非数组且不可折叠"的
`const` / 全局初值，所以这两条硬报错是**闸门**而非行为变更。

### 封锁

* 负语料 `tests/corpus/negative/const_not_constant.ae`（初值读一个运行期全局）→ 报错
  且 `.expect` 断言消息 `is not a compile-time constant`；
* `e0_assert const-fold`：夹具用**辨识度高的常量值** `0x01020304 * 4 = 0x04080C10`，
  断言 ActFlow 含 `48 C7 C0 10 0C 08 04`，且 ConstantTruth 里该 8 字节值**恰好出现 1 次**
  （不写"含 64"这种会被无关字节满足的断言）；
* 变异 `const-cell-left-zero`（把落盘条件从 `<= 8` 改成 `> 8`）→ 断言 FAIL：
  `const-fold: the ConstantTruth zone does not carry exactly one 0x4080c10 cell for PROBE/BYTES …`。

---

## 3. SD-3 — `X\field` 必须是 `ptr<Struct>` 基底；整数基底报错

### 根因

`mc_emit_address_of_access()` 的"核心保护"分支无条件兜底：解析不到字段就把基址表达式算到
RAX，**用偏移 0** 返回，类型字段硬写成 `UInt64`——编译期零诊断。对 `raw: UInt64` 做
`raw\b` 于是生成 `[rax+0x0]`（读的是 `a`，不是 `b`）。一次瘫痪整条 ICC 总线
（`PulseChoreographer.ae` 三个访问器）就是这个形状。

同一段代码还有第二个静默口：字段访问失败时上层
`Hardware/…` 表达式发射器打印一行 stderr 后
`return mc_emit_mov_acc_imm(ctx, 0)` —— 把"定位失败"变成**值 0**，且 `rc == 0`。

第三处（同一族的类型丢失）：`let p = &g/some/global` 的局部量类型推断**只查局部符号表**，
全局符号查不到就留 `type_name = NULL`，于是 `p\field` 走偏移 0 兜底。实测
`Keybd.ae:250-258` 的 `ring\consume/produce/mask` 就是这样：`consume` 在
`Keybd/Upcall/Ring+0x18`，却读成 `+0x0`（`abi`）。

### 本质偏移 / 反汇编证据

| 夹具 | 修复前 | 修复后 |
| :--- | :--- | :--- |
| `probe/implicit(raw: UInt64) return raw\b` | `48 8B 40 00`（`[rax+0x0]`，rc=0，**静默**） | `rc=1`：`Field access 'b' requires a pointer-to-struct or struct base, but the base has scalar type 'UInt64' (SD-3: …)`，**无产物** |
| `probe/explicit(raw) let p = raw as ptr<P>; p\b` | `48 05 08 00 00 00` + `48 8B 40 00`（正确 +8） | 不变（显式 cast 本来就对） |
| `out: ptr<VFS/Path>` 的 `out\rest`（见 §7 新命中） | `[out+0x0]`（丢掉索引、丢掉真实偏移） | **CR-10 起为硬报错**：结构体已知 ⇒ "没有这个成员"是事实而不是猜测。该产品的三处已由所有者改成 `out\rest/len` / `out\rest/bytes`，四个配置现在零命中 |

### 修法

* **硬报错**：基底静态类型已知且是标量（`UInt8…UInt64/Bool/Char/Float…`）→ 报错；
  基底的被指类型是标量（`ptr<UInt32>\field`）→ 同样报错。判据即所有者给的
  "`X\field` 要求 `X: ptr<Struct>`"。
* **失败不再变成 0**：`mc_emit_address_of_access` 失败时上层一律 `return -1`
  （函数发射失败 ⇒ 顶层报 `Failed to emit function machine code: <fn>: <SD-3 消息>`，`rc=1`，
  不写产物）。
* **结构体已知 ⇒ 硬报错**（CR-10）：基底确为 struct / `ptr<Struct>`、结构体布局**在本单元
  已知**，而成员名不在其中 —— "不存在"是可以证明的事实，因此是硬报错（消息给出结构体名与
  候选字段）。
* **只有"布局不在本单元"才保留偏移 0 兜底**：结构体声明在别的编译单元（UEFI 协议类型、
  AELibrary 模型）时无法证明成员是否存在，保持逐行 stderr 完整点名 + 偏移 0。四个产品
  配置对这两档都是零命中（见 §7.1）。
* **`&x` 保型**：新增 `mc_reference_type_name()`，按 局部 → 常量 → 全局 查表，并把
  `let p = &x` 的局部类型推成 `ptr<T>`。这一条**修好了** Keybd 的
  `ring\consume`（从偏移 0 变成 `+0x18`），而不是把它变成报错。

### 封锁

* 负语料 `field_base_scalar.ae`（整数基底）、`field_base_ptr_scalar.ae`（`ptr<UInt32>` 基底）
  各带 `.expect`；
* `e0_assert field-base`：断言整数基底 `rc != 0`、消息含
  `requires a pointer-to-struct or struct base`、**且没有产物**；同时断言
  `p: ptr<P>; p\b` 含 `48 05 08 00 00 00`（真偏移）；
* 变异 `field-base-offset-zero` → 断言 FAIL：
  `` `raw: UInt64; raw\b` compiled successfully -- the integer base is still silently resolved to offset 0 ``。

---

## 4. SD-4 — 端口立即数 >0xFF 必须带 `0x66`

### 根因

`hardware\isa\inport` / `outport` 内建（`aec_codegen.c` 的 `inport`/`outport` 分支）
对 >0xFF 的端口发射 `BA imm16`，**漏了 `0x66` 操作数尺寸前缀**。64 位模式下
`BA` 是 4 字节 `mov edx,imm32`，把紧随的 `EC`/`EE` 当立即数**吞掉**，`in`/`out`
根本不执行——整条 `aefs/diag/*` 通道静默空转，AEFS 的失败通道也被打空。

同族的 `inport16`/`outport16` 还有第二重错误：`0x66` 发在序列最前面，于是它粘在
`mov` 上（`66 BA imm32` = 读 2 字节后剩 2 字节变成野指令），而真正的 `in`/`out` 反而
没有前缀。对照 `port<UInt8>\read()/\write()` 路径（`66 BA imm16` + `EC/EE`）本来就是对的。

### 本质偏移 / 反汇编证据

| 意图 | 修复前（ndisasm -b64） | 修复后 |
| :--- | :--- | :--- |
| `outport(0x3F8, al)` | `BA F8 03 EE 48` → `mov edx,0x48ee03f8` | `66 BA F8 03` + `EE` → `mov dx,0x3f8` + `out dx,al` |
| `outport(0x3FD, al)` | `BA FD 03 EC 0F` → `mov edx,0xfec03fd` | `66 BA FD 03` + `EE` |
| `inport(0x3FD)` | 同上（`EC` 被吞） | `66 BA FD 03` + `EC` + `0F B6 C0` |
| `outport16(0x1F0, ax)` | `BA F0 01 66 EF`（前缀错位） | `66 BA F0 01` + `66 EF` |
| `outport(0xE9, al)` | `E6 E9`（本就正确） | `E6 E9`（不变） |

产物字节：修复前 `baf803ee ×1`；修复后 `66baf803ee ×1`、`66bafd03ec ×1`、
`66baf00166ef ×1`。

### 修法

* 新增 `mc_emit_mov_dx_imm_prefixed()`：非 16 位模式一律 `66 BA imm16`；
* `inport`/`outport`/`inport16`/`outport16` 全部改走它，并把 `0x66` 放到**真正需要它的
  那条指令前**（16 位的 `in`/`out` 各自再带一次）；
* 四个端口内建都加 `imm > 0xFFFF` 的范围拒绝。

### 封锁

* `e0_assert port-imm16`：断言 `66baf803ee` / `66bafd03ec` / `66baf00166ef` 存在，
  并用**负向后顾** `(?<!66)baf803ee` 断言无前缀形态不存在（避免把正确形态的前缀
  误判成缺陷）；
* 变异 `port-prefix-dropped`（`mc_emit_mov_dx_imm_prefixed` 不再发 `0x66`）→ 断言 FAIL：
  `port-imm16: outport(0x3F8) did not emit '66baf803ee' … ActFlow=…baf803ee…`。

---

## 5. SD-5 — 顶层"无初值标量全局"必须可读

### 根因

无初值的顶层全局统一进 PulseMemory（BSS），符号 kind 被改成 `MC_SYM_PULSE_MEM`（6）。
但标识符取值路径只接受 `MC_SYM_GLOBAL`：

```c
sym = mc_find_symbol(ctx->global_symbols, …);
if (sym && sym->kind == MC_SYM_GLOBAL) { …读… }      /* kind == 6 直接落空 */
…
mc_error(ctx, expr, "Undefined symbol '%s' referenced", name);
```

于是编译器报"符号未定义"，而符号是它**自己刚注册的**；在同一个单元里还有别的全局时，
表象会变成**另一个**符号未定义。数组类型的无初值全局之所以正常，是因为数组走的是
索引路径（该路径接受 `MC_SYM_PULSE_MEM`）。

### 本质偏移 / 反汇编证据

夹具 `var g/probe/ready: UInt64 = 0` + `var g/probe/counter: UInt64` + `return counter + ready`：

| | 修复前 | 修复后 |
| :--- | :--- | :--- |
| 返回码 | `rc=1` | `rc=0` |
| 诊断 | `[FATAL] … probe/read: Undefined symbol 'g/probe/counter' referenced (line 8)` | 无 |
| ActFlow | 无产物 | 含 `48 8D 05 …`（RIP 相对取址）+ 载入，不是 `mov rax,0` |

### 修法

标识符取值路径接受 `MC_SYM_GLOBAL || MC_SYM_PULSE_MEM`（两者都是"可寻址的存储"，
装载方式相同）。

### 封锁

* `e0_assert scalar-global`：同一单元里"无初值标量 + 有初值全局"都要能编译，
  且 ActFlow 出现 `488d05`（证明是按地址读，而不是被悄悄写成 0）；
* 变异 `scalar-global-unreadable`（回退成只认 `MC_SYM_GLOBAL`）→ 断言 FAIL：
  `` scalar-global: `var g/probe/counter: UInt64` (no initialiser) made the compile fail rc=1 … Undefined symbol 'g/probe/counter' referenced ``。

---

## 6. SD-6 — `.hda` 的 `contract/pt@0x30` 必须是真实 `@entry` 偏移

### 根因（两处叠加，且都是"声明了没人写"）

1. `hda_gen.c` 有 `hda_header_set_contract_entry()`（写 0x30）**和**
   `hda_header_set_init_entry()`（写同一个 0x30）——两个 setter 一个字段，
   **调用者都是 0**；`hda_header_init()` 把 0x30 清零，之后没人再写。
2. `aethelc_main.c` 的 `FORMAT_HDA` 分支**不传 genesis**，而 `FORMAT_SRV` 分支传了
   （E-0.4 建好的那条链）。设计第三部分明写 0x30 `contract/pt` = 硬件契约协商入口，
   于是 `.hda` 的入口**无法定位**，键盘契约不可能被赋活。

顺带发现的同族陷阱：这两个 setter 内部用的是**旧结构体相对偏移**——
`hda_header_set_sip_requirement` 写 `format_specific[8]` = **0x78**（设计是 0x58），
`hda_header_set_mode_support` 写 `format_specific[12]` = **0x7C**（设计是 0x5C）。
因为零调用者，错位一直没被发现；一旦被调用就会整体错位。

### 本质偏移 / 反汇编证据

| 产物 | `u64(b, 0x30)` | act/flow | 入口处字节 |
| :--- | :--- | :--- | :--- |
| 修复前：`Keybd.hda`（反向补丁编译器，同一份源码） | **0x0** | [0x100, 5651] | 入口无意义 |
| 修复后：同一份源码 | **0x15C9** | [0x100, 5775] | `55 48 89 E5 48 83 …`（push rbp; mov rbp,rsp; sub rsp,…） |
| 修复后：编译器语料夹具 `hda_entry.ae`（`@entry` 前面有两个 helper 函数） | **0x2A** | [0x100, 154] | `55 48 89 E5 48 83 EC 10` |
| 修复后：`AethelOS` 真源码 `Keybd.ae`（HEAD 修订） | **0x91F** | [0x100, 2528] | `55 48 89 E5 48 83 EC 20` |
| 修复后：`AethelOS` 真源码（本轮工作区修订） | **0x15C9** | [0x100, 5775] | 同上 |

**是"真实入口"，不是"第一个函数"**：夹具里 `@entry` 不是首个发射函数（0x2A ≠ 0），
`Keybd.ae` 的入口更不在 0（0x15C9）；两者都不是猜测能得到的。
`checkHdw.py` 依赖的 5 个 Hdw EightCC 立即数（PioB/PioW/PlsB/PlsU/PlsA）在修复后的
`Keybd.hda` 中**全部仍在**（逐一字节扫描确认）。

### 修法

* `aethelc_main.c`：把 genesis 计算**提成一份**（真实 `@entry` ⇒ `hdr->genesis_point`；
  "有入口"是事实，不是"偏移非 0"）。`.srv` 与 `.hda` **共用同一条链**，没有为 `.hda`
  另造一套；
* 新增 `hda_generate_image_ex()` + `HdaEmitOptions`（与 `SrvEmitOptions` 同构）：
  `has_contract_entry == 0` ⇒ **编译失败**并打印
  `[HDA] Error: contract/pt (design offset 0x30, the hardware contract negotiation entry) cannot be determined …`；
  旧的 `hda_generate_image()` 删除（唯一调用者已改）；
* 删掉重复的 `hda_header_set_init_entry()`（同一字段两个名字是陷阱本身）；
* 四个 setter 改为**被发射路径真实调用**：`contract_entry`(0x30)、
  `device_info`(0x38/0x40)、`sip_requirement`(0x58)、`mode_support`(0x5C)，
  并新增 `hda_header_set_act_flow`(0x60/0x68) / `hda_header_set_mirror_state`(0x70/0x78)
  两个 setter，取代原先的内联 poke；
* 修掉两个 setter 的错位：`sip/requirement` 0x78 → **0x58**，
  `mode/support` 0x7C → **0x5C**（旧版还会把 mode 写成 2 字节，覆盖 0x5C..0x5D）。

### 封锁

* 负语料 `tests/corpus/negative/hda_missing_contract_entry.ae`（无 `@entry` 的 `.hda` 单元）
  → 报错且消息含 `contract/pt (design offset 0x30, the hardware contract`；
* 正语料 `tests/corpus/positive/hda_entry.ae`；
* `e0_assert hda-entry`：断言 `u64(b,0x30) != 0`、落在 `act/flow` 内、
  `act_off+contract` 处确实是函数序言（`55 48 89`）、`CRC@0xFC` 覆盖含新字段的头、
  `sip@0x58 == 0` 与 `mode@0x5C == 0x03`（证明不再写到 0x78/0x7C）、
  且**无 `@entry` 的单元必须被拒绝**；
* `e0_assert emit-setters-live`：直接以 `--gate` 跑全仓同类扫描，格式目录里任何
  `*_header_set_*` 零调用者即 FAIL；
* 变异三条：
  * `hda-contract-entry-zero` → `hda-entry: contract/pt@0x30 is 0 although the fixture's @entry is NOT the first emitted function …`；
  * `hda-setter-loses-its-caller`（把 setter 调用换成直接 poke，字段仍正确）→
    `emit-setters-live: the same-class scan found an emit-path setter with zero call sites`；
  * `hda-direct-actflow-back-to-0x40`（既有的布局变异，锚点随本轮重写更新）→
    `check_aetb_layout emit-hda` FAIL。

---

## 7. 全仓同类扫描（每类各一段）

`tests/scan_silent_defects.py --root <Aethelium> [--consumer <AethelOS>]`，
默认同时扫两棵树；`--gate` 只把 **HARD** 当失败，`--no-consumer` 供编译器门禁用
（消费者树由另一条线在改，不适合放进 `make -C Aethelium test` 的判据）。

分类口径：**HARD**（树不可能正确）/ **EXPECTED**（命中在负语料或取证复现文件里，
那正是该文件存在的目的）/ **WARN**（编译器已给出完整诊断，或已如实登记的隐患）/
**INFO**（编译器现在已处理的形状普查）。

SD-3 分析是**函数作用域**的：参数、带注解的局部量、以及初值里带
`as ptr<T>` / `cast<ptr<T>>` / `&x` 的局部量都解析；同一作用域内同名多类型就跳过不猜
（编译器的按作用域检查才是权威）。

本轮在真实源码上的结果（`--gate`，含 D-79 追加的 SD-7）：

```
scan_silent_defects: hard=0 expected=2 warn=24 info=25
RESULT: PASS
```

**SD-7（D-79）**：`*_layout.h` 声明了 `<FMT>_OFF_PULSE` 就必须有发射者引用它
（`.aetb`→`aetb_gen.c`、`.aki`→`binary_weaver.asm`、`.hda`→`hda_gen.c`、
`.srv`→`srv_gen.c`，由 `_Static_assert` / 显式偏移绑定）。零引用 = HARD
——正是 `.hda` `contract/pt` 那个形状。

### 7.1 新命中（**只报告，未改他人代码**）

**（a）`AethelOS/Complete/src/DMKkernel/vfs/VFS.ae:214 / :218 / :912` —— 部分字段名**
`out\rest` / `ap\rest` 里 `rest` **不是** `VFS/Path` 的字段；该结构体声明的是
`rest/bytes` 与 `rest/len`。编译器因此走偏移 0 兜底。这不是"多读了 4 字节"，而是
**指到了结构体开头**（`origin`），实际是"把剩余串写进了 `origin`/`has/pool` 一带"。

最小复现（字段名 `rest/len` 存在时）：

| 源码 | 反汇编 |
| :--- | :--- |
| `return &p\rest[0] as UInt64` | `mov rax,[rbp-0x8]` ×4 后 `[rax+0x0]` → **p+0** |
| `return &p\rest/len[0] as UInt64` | `mov rax,[rbp-0x8]` 后 `add rax,0x8` → **p+8**（正确） |

编译器现在对这一形状**逐行点名**并给出候选字段：

```
[AETHELIUM] SD-3 field 'out/rest' is not a member of struct 'VFS/Path' (line 214,
base 'ptr<VFS/Path>'); emitting offset 0 candidates: 'rest/bytes', 'rest/len'.
This is a silent-wrong-code hazard; reported in Aethelium/docs/COMPILER-SILENT-DEFECTS.md
```

**结论（CR-10 更新）**：所有者已把 `VFS.ae` 的这三处改成 `out\rest/len` /
`out\rest/bytes`，因此"已知结构体 + 未知成员"这一档在 CR-10 里**升级为硬报错**：它不再
是"多读了 4 字节"，而是把剩余串写进了 `origin`/`has/pool` 一带，静默错写比拒绝编译更贵。
升级后实测：四个产品配置（Acli/Aura/Kernel/Keybd）对 SD-3 的两档都是**零命中**，
`tests/e0_assert.py --only cr10-lvalue-resolved` 用正反夹具把这条边界钉住。

**（b）`.hda`/`.aki`/`.ax` 的零调用者 setter 清扫**（所有者追加要求的第 2 条）

| 位置 | 函数 | 结论 |
| :--- | :--- | :--- |
| `formats/aki/aki_gen.c` | `aki_header_set_sip_vector` / `_genesis_point` / `_mode_affinity` / `_vcore_scheduler` / `_aethela_engine` | **登记**：零调用者，且内部写 `format_specific[]`/`extended_metadata[]` 的**旧结构体相对偏移**；`.aki` 头的设计偏移由汇编织体（`binary_weaver.asm` 引用 `AKI_OFF_*`）真正写入 |
| `formats/ax/ax_gen.c` | `ax_header_set_tree_config` / `ax_header_set_tree_metadata` | **登记**：零调用者；整个 `ax` 模块**未被 `aethelc_main.c` 派发**（`FORMAT_AX` 无引用），是死代码 |
| `frontend/hardware_gates.c` | `hw_setup_interrupt_gate` / `_syscall_gate` / `_efi_gate` / `_exception_gate` | **登记**：零调用者、未在任何头文件导出，门序言的实际发射在 codegen 侧 |
| `frontend/parser/aec_parser.c` | `parser_set_string_table` | **登记**：零调用者 |
| `formats/hda/hda_gen.c` | `hda_header_set_contract_entry` / `_device_info` / `_sip_requirement` / `_mode_support` / `_act_flow` / `_mirror_state` | **本轮修好**：全部有真实调用者（见 §6） |

扫描逻辑对"发射路径"的零调用者 setter **只在字段确无其它写入者时**才判 HARD：
如果设计偏移由汇编织体写（`.aki`），或整个模块未被派发（`.ax`），降为 WARN 并写清理由。
这正是 §6 那条缺陷的形状——原 `hda_gen.c` 的 setter 用的是**显式设计偏移**、
且 `.hda` 分支**在派发路径上**，所以它会（正确地）被判 HARD。

### 7.2 其余各类命中（清单，均为普查/已处理形状）

* **SD-1（窄宽度返回）**：`AEFS.ae`（`aefs/ld/u8|u16|u32`）、`Bootloader.ae`（`read/u32`）、
  `IOAPIC.ae`（`ioapic/mmio/read`）、`iyabnormal.ae`（`vector/has/error|ist|severity`）、
  `Entry.ae`（`mem/read/u32`）、`PMM.ae`（`pmm/mem/load/u8`）共 10 个函数
  —— 它们**依赖**收窄，修复后已正确；扫描把它们列为 WARN 是为了让这条依赖可见。
* **SD-2（`const` 里含 `* / %`）**：真实产品源码 0 处；命中 2 处都是取证/负语料文件。
* **SD-3（"结构体在别的编译单元"）**：`Stage1.ae` 的 UEFI 协议类型
  （`EFI/GRAPHICS/OUTPUT/…`）、`examples/ExeComplex.ae` 的 `Flux/UI/Node` 等 —— 这些
  基底是 `ptr<结构体名>`、成员名也**存在**，只是结构体声明不在被扫描的树里
  （UEFI 模型/AELibrary）。编译器对它们给完整 stderr 诊断并使用偏移 0。
* **SD-4（端口 >0xFF）**：只剩 `Aethelium/examples/RomFirmwareMinimal.ae`（21 处）与
  `examples/uefiDiskToolInteractive.ae`（8 处）；两处示例不在 `make all`/`make test` 的
  构建集合里，修复后都走 `66 BA imm16`。
* **SD-5（无初值标量全局）**：真实产品源码 0 处（与平台 P0 线的清点一致：66 个 BSS 全局
  全是数组/结构体）；命中 1 处是负语料 `const_not_constant.ae`。
* **SD-6（零调用者 setter）**：见 §7.1(b)，12 处，全部登记/修好。

---

## 8. 回归证据

### 8.1 `make -C Aethelium test`（全绿）

```
== compiler: /Users/…/Aethelium/build/output/aethelc
RESULT: PASS                                ← isa_golden.py（T2.5 金样，NASM 独立参考）
run_compiler_tests: pass=46 fail=0 pending=1 ← 正/负语料（含本轮 9 条新负例 + 3 条新正例）
RESULT: PASS
RESULT: PASS                                ← gen_abi_table.py --check
e0_assert: checks=22 failures=0              ← 含本轮 13 条新断言（… / struct-object-cast / layout-comment-lengths）
RESULT: PASS
check_aetb_layout: checks=12 failures=0 pending=2
RESULT: PASS
scan_silent_defects: hard=0 expected=2 warn=24 info=21
RESULT: PASS
```

`make clean` 未执行（纪律要求）；`tests/mutation_check.sh` **未削弱**：既有 22 条全部保留
（其中 1 条锚点随 `.hda` 重写更新，语义不变），新增 10 条（SD-1..SD-6 七条 + D-79 三条），
合计 **41 条**，全部被检出。

### 8.2 `cd AethelOS && make all`（成功）

```
✓ AethelOS two-stage boot image generated
✓ AethelOS build complete: …/AethelOS/build/AethelOS.iso
```

> **过程如实记录**：本轮中途 `make all` 曾两次失败（退出码 242/解析错误），
> 原因都是**另一条线当时正在保存中的 AethelOS 源文件**，不是编译器：
> 一次是 `ICCHdw.ae` 在 11:24:33 被存成"注释块只剩 `*` 行"（orphan 注释体，
> 第 867 行 `*   1. IRQ` 被当作代码 ⇒ 点号 STRIKE）；
> 一次是 `Keybd.ae` 第 368 行 `while (state & IBF) != 0 && …`（括号子表达式后接
> `!= 0` 的写法，前端解析器不支持）。两条都在对方后续保存后自行消失，最终
> `make all` 为 EXIT=0。**未把这两条算作本轮修复，也未算作绿。**

### 8.3 真实引导路径（`make qemu` 的等价物）

```
$ script/smokeBoot.sh --max-secs 180
MARK: AethelOS Kernel ready.
ELAPSED_SECS: 14
RESULT: PASS
```

无头 QEMU/OVMF，与 `make qemu` 同一个镜像、同一条引导链；串口里
`S1/MODULE … size=` 恰等于各产物的文件长度（也就是各自的 `pulse/memory` 起点）。
详见 §11.6（含装载器线落地后的端到端判据）。

### 8.4 变异实测（`tests/mutation_check.sh`，独立副本内重建编译器）

```
mutation_check: mutations_detected=41 mutations_missed=0
RESULT: PASS
```

本轮新增 7 条（每条都要求：变异后的编译器**能编译通过**，且对应断言**必须 FAIL**）：

| 变异 | 目标断言 | 检出时的消息（节选） |
| :--- | :--- | :--- |
| `narrow-deref-goes-64-bit` | `narrow-load` | `the UInt8 dereference is not '0fb6000fb6c0c9c3' … ActFlow=…488b000fb6c0c9c3…` |
| `const-cell-left-zero` | `const-fold` | `the ConstantTruth zone does not carry exactly one 0x4080c10 cell for PROBE/BYTES …` |
| `field-base-offset-zero` | `field-base` | `` `raw: UInt64; raw\b` compiled successfully -- the integer base is still silently resolved to offset 0 `` |
| `port-prefix-dropped` | `port-imm16` | `outport(0x3F8) did not emit '66baf803ee' … ActFlow=…baf803ee…` |
| `scalar-global-unreadable` | `scalar-global` | `` `var g/probe/counter: UInt64` (no initialiser) made the compile fail rc=1 … Undefined symbol 'g/probe/counter' referenced `` |
| `hda-contract-entry-zero` | `hda-entry` | `contract/pt@0x30 is 0 although the fixture's @entry is NOT the first emitted function …` |
| `hda-setter-loses-its-caller` | `emit-setters-live` | `the same-class scan found an emit-path setter with zero call sites` |
| `zero-tail-size-zero`（D-79） | `zero-tail` | `--emit aetb declares pulse/memory size 0, expected 80 …` |
| `zero-tail-offset-plus-one`（D-79） | `zero-tail` | `--emit hda declares pulse/memory offset … but the artifact is … bytes` |
| `aki-pulse-alias-dropped`（D-79） | `zero-tail` | `.aki legacy pulse/memory@0xE8 is 80 but the authoritative 0xF8 is 0` |
| `continue-becomes-noop`（SD-8） | `continue-loop` | `backward-jump target distribution is [1, 1, 1, 1, 1], expected [1, 1, 2, 2, 2]` |
| `break-outside-loop-silent`（SD-8） | `continue-loop` | `break_outside_loop.ae compiled successfully -- the statement is still silently dropped` |
| `for-loop-silently-dropped`（SD-8，已实现） | `for-loop` | `expected 12 backward loop edges, found 0 -- the iterator loop is not emitted as a loop` |
| `match-arms-dropped`（SD-8，已实现） | `match` | `x86-64 dispatch incomplete: cmp rcx,rax=0, je=0 (expected >=6 each for the six case patterns)` |
| `hardware-block-body-dropped`（SD-9） | `hardware-return` | `the first function does not start with the block-internal return 0x5A5A5A5A …` |
| `cast-precedence-reverted`（SD-10） | `cast-add` | `the six-writing fixture failed to compile`（新的悬空运算符 guard 报 SD-10 解析错误） |
| `cast-field-addr-evaluates-value`（SD-11） | `cast-field-addr` | `w1 &(cast)\id[0] LOADED the field content instead of taking its address` |
| `layout-comment-fossil-restored`（SD-12） | `layout-comment-lengths` | `annotation [8] next to "/AEFS/ANC" (9 bytes)` |
| `struct-object-cast-allowed`（SD-11b） | `struct-object-cast` | `(object as ptr<S>)\field` compiled successfully -- the object's first word is still being used as a pointer` |
| `cast-add-silently-dropped`（SD-10） | `cast-add` | ``as`` precedence regressed -- `&X as UInt64 + K`: the `+ K` was emitted as a separate statement after the function's `ret` |

（另有既有 `hda-direct-actflow-back-to-0x40` 因本轮重写 `hda_gen.c` 而更新锚点，仍是
"act/flow 挪回 0x40 ⇒ `emit-hda` FAIL"。）

---

## 9. 产物字节变化与需要重锁的对象清单

### 9.1 归因方法（可复现）

为了能如实区分"本轮编译器改的"和"本轮之前产品源码就已经改的"，在临时副本里对
`aec_codegen.c` / `hda_gen.c` 施加**反向补丁**（SD-1 宽度助手直接 `return 0`、
SD-2 的 `*` 与两条硬报错关掉、SD-3 基底检查与 `&x` 保型回退、SD-4 前缀关掉、
SD-5 回退、SD-6 `contract/pt` 写 0），重建出一台"**修复前**"编译器；用它与本轮编译器
**编译同一份 AethelOS 源码**，逐项对比。两棵树的源码完全相同，差异只归因于编译器。

### 9.2 结果

| 对象 | 锁中的值 | 修复前（同一份源码） | 修复后 | 结论 |
| :--- | :--- | :--- | :--- | :--- |
| `AethelOS/tests/aki/hashes.sha256` `Entry.aki` | `5e44b3d2…` | `dccac57b…` | `4f26d4b6…` | **需重锁**：进本轮时锁就已过期（产品源码在本轮之前已落地），本轮又移动一次 |
| 同上 `Kernel.aki` | `85738e67…` | `7483e42b…` | `0dd3f4d2…` | **需重锁**，同上 |
| `AethelOS/tests/aki/expected_encodings.json` `Entry.aki.exact` | —— | **完全一致** | **完全一致** | **不需要动** |
| 同上 `Kernel.aki.exact.hlt` | `56` | `57` | `57` | **不是本轮造成的**（修复前后同为 57）；锁在本轮之前就已过期。**报告，不自行重锁** |
| `AethelOS/build/output/Keybd.hda` `u64@0x30` | 无哈希锁；语义上应为入口 | `0x0` | `0x15C9` | **本轮修复目标**（+ CRC@0xFC 随之变化） |
| `Aethelium/tests/hashes.sha256`（ISA 金样） | —— | —— | 未变 | 不需要动（`isa_golden.py` 绿） |
| `Aethelium/tests/isa_expected.tsv` | —— | —— | 未变 | 不需要动（同上） |
| `Aethelium/tests/golden/*.bin` | —— | —— | 未变 | 不需要动（`run_compiler_tests.sh` 绿） |

**D-79（零尾声明）的字节影响**：它只写 256 字节头里的**保留**字节，
**不改 ActFlow**。证据：`Entry.aki` 的 ActFlow 掩码哈希在 D-79 前后**完全相同**
（`4f26d4b6…`）；`Kernel.aki` 的文件从 333664 变 337680（+4016）——头是定长 256 字节，
多出来的字节只可能来自产品源码落地，不可能是 D-79。所以 D-79 **不新增**重锁项：
`hashes.sha256` 只覆盖 ActFlow，`expected_encodings.json` 只覆盖指令计数，两者都不受
头部写入影响。受 D-79 影响的是"整文件哈希"——全仓检索**不存在**任何覆盖
`Entry.aki`/`Kernel.aki`/`Acli.aeb`/`Keybd.hda` 整文件的哈希锁（`checkHdw.py` 做的是
EightCC 立即数字节扫描，已确认 5 个意图仍在）。

**需要重锁（属 AethelOS 门禁/所有者动作，本轮不代做）**：
`AethelOS/tests/aki/hashes.sha256` 的两行（`Entry.aki` / `Kernel.aki`）
——注意其过期**不是**本轮六条缺陷或 D-79 造成的，本轮进场时它就已经过期（§9.2）。

**需要裁定但不由我重锁**：`AethelOS/tests/aki/expected_encodings.json` 的
`Kernel.aki.exact.hlt` 56 → 57。这**不是**编译器侧的编码变化（修复前后一致），
而是产品源码落地的结果；是否连同 `hashes.sha256` 一起重锁，应由该门禁的所有者决定。

**没有放宽任何断言**：`tests/hashes.sha256`、`isa_expected.tsv`、`e0_assert.py`、
`check_aetb_layout.py`、`mutation_check.sh` 的既有判据全部保留；本轮只**新增**断言，
唯一被改动的既有判据是 `mutation_check.sh` 里 `hda-direct-actflow-back-to-0x40` 的
**变异锚点**（因为 `hda_gen.c` 的内联 poke 被换成了具名 setter），其目标与严格程度不变。

---

## 10. 未跑通 / 未声称的部分

1. **`.aki`/`.ax` 的 12 处零调用者 setter 只登记未删**：它们不在本轮授权文件范围内
   （`aki_gen.c` 被 AKI 门禁覆盖，删除需要所有者裁定）；`ax` 整个模块未被派发，
   属于"死模块"而不是"错产物"。已逐条写进 §7.1(b) 与 `docs/EMIT-PLACEHOLDERS.md`。
2. **SD-3 的"成员名解析不出"档仍是 WARN 而非 ERROR**：理由见 §7.1(a)——`VFS.ae`
   当前依赖偏移 0 兜底，升成 ERROR 会让 `make all` 立刻失败。需要所有者先裁定
   `VFS.ae` 的写法。
3. **aarch64 后端的窄宽度 `return` 收窄未实现**（`mc_emit_truncate_acc_to_type`
   对 AArch64 直接返回 0，函数内有注释说明）：AArch64 的 32 位寄存器写入本身就零扩展，
   但 8/16 位收窄需要 `uxtb`/`uxth`；本轮修改的产物路径（AethelOS / UEFI x64）不经过它。
   **不声称 AArch64 侧已封锁。**
4. **旧文本汇编发射器**（`gen_expression`/`gen_statement`，`gen->emit_assembly` 路径）
   的一元 `*` 仍然固定生成 `movq (%rax), %rax`。该路径不是二进制产物路径
   （本轮所有断言、AethelOS 全部产物都不走它），但**没有**顺手改；如实登记。
5. **未跑到底**：`make qemu`（GUI，永不返回）。等价的无头路径 `script/smokeBoot.sh`
   已实跑通过（见 §11.6）。第一次实跑**失败**，原因经取证是**另一条线正在编辑**
   `Genernal/src/boot/uefi/BOOTAE.reg`（我构建镜像时该文件是中间态，
   Stage-1 报 `S1/FAIL step=bootae reason=bad-line`；该文件 11:51:50 又被改过一次），
   以及一次 `build/.iso.tmp` 的并发冲突（`aefstool: 无法打开镜像 … .iso.tmp`）。
   两者都不是本轮改动；待对方停下后 `make all` + `smokeBoot.sh` 均 PASS。
6. **未跑**：`python3 script/checkHdw.py`（需要 QEMU + gdbstub 的完整运行环境）。
   本轮只做了它的**静态那一半**的等价检查：修复后的 `Keybd.hda` 仍携带
   PioB/PioW/PlsB/PlsU/PlsA 五个 EightCC 立即数（逐字节扫描确认）。
7. **SD-8 的边界**：`switch`/`guard`/`defer`/`asm{}`/`bytes{}` 仍是**硬报错**；`for` 与
   `match` 已实现并在两个后端发射；aarch64 的 `pbit`/`metal{}`/`win{}` 同样登记为"不发射"。8. **未跑**：`AethelOS` 的 `test-aki` / `test-boot` / `test-determinism` 等门禁。
   本轮只承诺并验证了 `make all` 成功；门禁红/绿与重锁应由 `AethelOS` 所有者线执行。

---

## 11. D-79 — 零尾段（PulseMemory / BSS）必须有唯一权威的声明

> 本节是所有者在本轮中途追加的裁定（**D-79 已获批**）：把它并入
> 「声明了却不写 / 零调用者 setter」的同一批工作，**不要**让装载器继续用 64 KiB 兜底。
> 与 SD-1..SD-6 同级，单独一节给出**真实前后字节**。

### 11.1 根因（三个格式，三种表现，同一个缺失）

| 容器 | 修复前的状态 |
| :--- | :--- |
| `.aetb` / `.aeb` | `mirror/state [0x50,0x58]` **恒 0**（`aetb_gen_emit_mirror_state()` 是零调用者），无初值全局被 RIP 相对寻址到**文件末尾之后**，产物里没有任何"这段有多长"的声明 |
| `.aki` | 有 `pulse/memory` size（`AKI_OFF_PULSE_MEMORY = 0xE8`，`Kernel.aki` = 0x8AA00），但**没有起点**，且全链路**没有任何读取者** |
| `.hda` / `.srv` | 完全没有零尾概念 |

后果（另一条线在真实产品里取证）：`KernelMain.ae` 的 Hdw 绑定表**带着固件机器码开局**，
`PlsB` 直接 `Err/Stat r=6`（表满）；`AEFS.ae` / `Registry.ae` / Hdw 三处各自用显式标记绕过
——**同一族缺陷的三个表现**。

### 11.2 修法：一对字段，四个格式，一个来源

统一为**同一对字段、同一偏移、同一语义**（写在 256 字节头的保留字节里；四个格式的
CRC 位置不同，所以 size **是 u32**，把 `0xFC` 留给 `.hda`/`.srv` 的 CRC）：

```
0xF0  u64  pulse_memory_offset   零尾段起点，**恰等于产物文件长度**（字节不在文件里）
0xF8  u32  pulse_memory_size     零尾段字节数；0 表示没有零尾
0xFC  ——                          .hda/.srv 的 header/crc；.aetb/.aki 保持保留（其 CRC 在 0xD8）
```

* 唯一来源：`CodeGenerator::pulse_memory_size`（无初值顶层全局的累加大小），
  在 `aec_codegen.c` 里同时交给 AETB（`aetb_gen_set_pulse_memory_size`）与
  外层（`aethelc_main.c::pulse_mem_sz` → `.aki`/`.hda`/`.srv`）；
* 偏移一律取自权威常量头 `AETB_OFF_PULSE` / `AKI_OFF_PULSE` / `HDA_OFF_PULSE` /
  `SRV_OFF_PULSE`（`tools/gen_layout_inc.py` 汇出给汇编侧），**不写裸数字**；
* `.aki` 的 `0xE8` 与 `0x0C total/size` 作为**等值别名**保留（既有读取者不受影响），
  门禁断言 `0xE8 == 0xF8`、`0x0C == 0xF0`；
* 新增 `aetb_layout.h` 的两条 `_Static_assert`（`pulse_memory_offset@0xF0` /
  `pulse_memory_size@0xF8`）——**D-73 的八个冻结偏移一个字节都没动**，
  用的是原本 `reserved u8[16]` 的保留字节（所有者 D-79 授权）。

### 11.3 装载器契约（**ACLI / 装载器线照此删掉 64 KiB 兜底**）

> **读**：按产物格式读该格式的 `pulse/memory` 对（`aethel_layout.inc` 里有各自的宏；
> 四个格式都是 `offset@0xF0`、`size@0xF8`）。
> **语义**：`[offset, offset+size)` 是**零初始化**的可变状态段（PulseMemory/BSS）。
> `offset` 等于产物文件长度，**这段字节不在文件里**；装载器必须在进入入口前把它整段零写。
> `size == 0` ⇒ 该产物没有零尾，什么都不用做。
> **别名**：`.aki` 的 `0xE8`（u64）与 `0x0C`（u32 total/size）与上面两个字段**同值**，
> 只为兼容既有读取者存在；**权威是 `0xF0/0xF8`**。
>
> **为什么只声明、不把零字节写进文件**：`Kernel.aki` 的零尾是 570 KB
> （0x8B280），两个镜像各写一份会让 ISO 白胖一兆多；D-79 要求的是"**大小与位置**"
> 落盘，零写由装载器在进入入口前完成 —— 这正是此前装载器用 64 KiB 兜底想做而做不准的事。

### 11.4 真实前后字节（同一份源码；"修复前"编译器见 §9.1 的反向补丁法）

| 产物 | 修复前 `0xF0` / `0xF8` | 修复后 `0xF0` / `0xF8` |
| :--- | :--- | :--- |
| 夹具 `pulse.ae`（3 个无初值全局 8+64+8）→ `.aetb` / `.aeb` | `0x0` / `0` | `[file size]` / `80` |
| 同上 → `.aki` | `0x0` / `0`（0xE8=0） | `[file size]` / `80`（0xE8=80，0x0C=file size） |
| 同上 → `.hda` / `.srv` | `0x0` / `0` | `[file size]` / `80` |
| 真实 `Kernel.aki` | `0x0` / `0`；0xE8 = 569984（无起点、无读取者） | `[0x52710, 569984]`；0xE8 同值；0x0C 同值 |
| 真实 `Entry.aki` | `0x0` / `0` | `[0x4d370, 552616]` |
| 真实 `Acli.aeb`（**症状现场**） | `mirror/state = 0`，零尾无任何声明 | `[0x2cfc, 512]` |
| 真实 `Keybd.hda` | `0x0` / `0` | `[0x1a57, 3464]` |

### 11.5 断言与变异

* `e0_assert zero-tail`：五个格式逐一断言
  `u64(b,0xF0) == len(b)`、`u32(b,0xF8) == 80`；`.aki` 另断言 `0xE8 == 0xF8` 且
  `0x0C == 0xF0`；`.aetb/.aeb` 断言 `0xFC..0xFF` 仍为保留零；
  `.hda/.srv` 断言 `CRC@0xFC == crc32(0x00..0xFB)`（证明这对字段没有压在 CRC 上）；
  最后断言"没有无初值全局时 `size == 0`"；
* `scan_silent_defects` **SD-7**：任何 `*_layout.h` 声明了 `<FMT>_OFF_PULSE`
  而**没有任何发射者引用它** → HARD（这正是 `.hda` `contract/pt` 的形状）；
* 变异三条（全部被检出）：
  * `zero-tail-size-zero`（AETB 的 size 来源写死 0）；
  * `zero-tail-offset-plus-one`（HDA 的起点 +1）；
  * `aki-pulse-alias-dropped`（`0xF8` 与 `0xE8` 故意不一致）。

### 11.6 真实引导路径（`make qemu` 的等价物）可观察到什么

**先说明我这边能观察到的**：本轮用 `script/smokeBoot.sh`（无头 QEMU/OVMF，**与
`make qemu` 走同一个镜像与同一条引导链**）实跑通过：

```
MARK: AethelOS Kernel ready.        (ELAPSED_SECS: 14, RESULT: PASS)
S1/MODULE name=Entry.aki   phys=0x… size=0x000000000004d370   ← 恰等于 Entry.aki 的文件长度 = pulse 起点
S1/MODULE name=Kernel.aki  phys=0x… size=0x0000000000052710   ← 同上
S1/MODULE name=Keybd.hda   phys=0x… size=0x0000000000001a57
S1/MODULE name=Acli.aeb    phys=0x… size=0x0000000000002cfc
```

**装载器线落地后的验收判据（这才是 D-79 的端到端判据）**：

1. **前置（本轮已满足，可离线核对）**：`Kernel.aki`/`Entry.aki`/`Acli.aeb`/`Keybd.hda`
   都声明了 `pulse/memory`，且 `offset == 文件长度`、`size > 0`；
2. **`make qemu` 的串口日志中**：
   * **不得**再出现 Hdw 绑定表满的表现（`Hdw/PlsB` 返回 `Err/Stat` 且 `r=6`），
     即首次绑定就必须成功而不是"表里已经有固件机器码"；
   * `AEFS.ae` / `Registry.ae` / Hdw 三处为绕开"BSS 不是干净的零"而加的**显式标记
     应当可以删除**，删除后启动仍然到达 `AethelOS Kernel ready.`（这三处标记是同一族
     缺陷的表现，能不能删就是这条缺陷有没有真修好的判据）；
   * `CpuFeatures`/`Observation` 等"读到非零垃圾"的连带现象不再出现。
3. **反向判据**：如果装载器**仍然**保留 64 KiB 兜底并且零写窗口与实际 `size` 不符，
   上述第 2 条必须**仍然失败** —— 否则说明判据没有真的在测量它（这条用来防止
   "为了让门禁变绿而放宽判据"）。

**未跑通的**：`make qemu` 本身（GUI，永不返回，且需要独占）**没有实跑**；
本轮实跑的是等价的无头路径 `script/smokeBoot.sh`（上面三条命令的输出即其证据）。
端到端第 2 条依赖装载器线读取新字段——**本轮只交付声明**，装载器侧我不越权修改。

---

## 12. SD-8 — `continue` 必须真正跳回循环头（其余控制流关键字不得静默降级）

### 12.1 根因

`mc_emit_stmt_inner`（x86）与 `mc_emit_stmt_a64` 的语句分派**没有 `case AST_CONTINUE_STMT`**，
于是 `continue` 落进结尾的 `default: return 0` —— 编译成功，产物里 `continue` 位置**什么都没发**，
直接继续执行下一条语句。`ctx` 里只有 `break_label`，从来没有 `continue_label`。

同一张分派表里还有一批语句种类同样落进 `default: return 0`：

| 语句 | 修复前 | 现在 |
| :--- | :--- | :--- |
| `continue` | **空操作**（跳转到下一条指令） | 真跳转到**最内层**循环头 |
| `break`（循环外） | 静默 `return 0` | **硬报错** |
| `for` | **整条循环消失**（两个后端都没有 case） | **已实现**：`for i in a..b` / `a..<b`，两后端发射 |
| `match` | 整段静默消失 | **已实现**：`case p =>` 常量分派，两后端发射（`->` 不是臂分隔符） |
| `switch` / `guard` / `defer` | 整段静默消失 | **硬报错** |
| `asm{}` / `bytes{}` | 只有旧文本汇编路径发射，二进制后端静默丢弃 | **硬报错** |
| `sys{}`（x86） | **静默丢弃**（`in_sys_block` 从未建立 ⇒ 块内 `ntoskrnl/*` 调用不会被认成 IAT 导入） | **已实现**（补上与另一侧完全相同的发射） |
| `pbit`（aarch64）/ `metal{}` / `win{}` | 该后端静默丢弃 | **硬报错**（如实登记，无 aarch64 消费者） |

### 12.2 前后反汇编（同一夹具 `tests/corpus/positive/continue_loop.ae`）

`continue` 站点（`if i == 2 { continue }`，循环头在 `0x25`）：

```
修复前： ... 0F840A000000  jz 0x83
         E900000000        jmp 0x83        ← continue = 跳到下一条（空操作）
         488B45F0          mov rax,[rbp-0x10]   ← continue 之后的语句照常执行

修复后： ... 0F840A000000  jz 0x83
         E9A7FFFFFF        jmp 0x25        ← 回到循环头，重新求值条件
         488B45F0          mov rax,[rbp-0x10]
```

判据（无需反汇编器）：`jmp` 恒为 `E9 rel32`，所以"回跳"就是 `rel32 < 0`。
夹具里三个含 `continue` 的循环头（普通 `while`、嵌套的**内层** `while`、`hardware{}` 里的循环）
必须**各被回跳 2 次**（一次循环末尾、一次 `continue`），两个不含 `continue` 的循环各 1 次
⇒ 回跳目标计数分布必须**恰好是 `[1,1,2,2,2]`**：

```
修复前：[1,1,1,1,1]（所有 continue 都是空操作）  修复后：[1,1,2,2,2]
```

### 12.3 真实 5 个 `continue` 站点的验证

* **Stage-1 的 5 个 `continue`**：本轮进场时 `Genernal/src/boot/uefi/Stage1.ae`
  **已经不含任何可执行的 `continue`**（HEAD 修订里就是 0 个；文件里剩下的 6 处
  "continue" 全在注释里，`strip_comments` 后为 0）——Stage-1 线先做了绕过，本轮把根因修掉。
  所以这 5 处**无法**在现树里复现，这里**如实说明**，不冒充"验证过 5 个"。
* **现树里剩下的 3 个真实站点**：`AEFSVolume.ae:565 / 800 / 810`（Kernel.manifest 的输入）。
  定向实验：只把 `case AST_CONTINUE_STMT` 改回空操作（**两个后端**），重建编译器，
  用两者分别编译同一个 `kernelMain.aecf`，再用反汇编器（capstone，按指令边界，不是字节扫描）
  统计 ActFlow 里的**回跳**数量：

  ```
  有 SD-8（真 continue）：325 次回跳
  continue 空操作        ：322 次回跳
  delta = 3  ← 恰好等于 AEFSVolume.ae 的三个 continue 站点
  ```

  （原始字节扫描会得到 342/338 = +4，因为 `E9` 会作为立即数字节偶然出现；
  按指令边界统计才是权威。这正是"字节级断言要用反汇编、不要数子串"的一个现场教训。）
* 修好之后 `make all` 与无头真实引导仍然通过（见 §8.3/§12.5）。

### 12.4 断言与变异

* `e0_assert continue-loop`：
  ① 夹具的回跳计数分布 == `[1,1,2,2,2]`；
  ② `continue`/`break` 在循环外、`defer` 三个负例必须 **rc != 0**、
     stderr 含 SD-8 消息、且**不产出产物**；
* 负语料新增 3 条：`continue_outside_loop.ae`、`break_outside_loop.ae`、
  `defer_not_implemented.ae`（各带 `.expect`）；
  正语料新增 `continue_loop.ae`、`for_loop.ae`（`for` 已实现：九条迭代循环，
  签名/无符号、含/不含端点均被断言）；
* 全仓扫描 `scan_silent_defects` **SD-8**：真实源码里**仍在使用**过
  "本后端不发射"的关键字 ⇒ **HARD**（现在它会编译失败）；`continue`/`break`
  作为 INFO 清点（它们现在都是真跳转）；
* 变异三条（全部被检出，且都要求**两个后端**同时回退）：
  `continue-becomes-noop`、`break-outside-loop-silent`、`for-loop-silently-dropped`。

### 12.5 全仓扫描结果（"还有哪些控制流被静默降级"）

`python3 tests/scan_silent_defects.py --root .`（同时扫 AethelOS）：

* **HARD = 0**：真实产品/示例源码里已经没有任何"本后端不发射"的控制流关键字
  （`examples/RenameTool.ae` 的两处 `match/ok` 是标识符、不是 `match` 语句，
  扫描的正则已用 `(?![-\w/])` 排除这类前缀误判）；
* **INFO**：`continue` 共 3 处（全在 `AEFSVolume.ae`）、`break` 共 25 处，
  分布在 AInstance/ActStream/PulseChoreographer/AEFS/AEFSVolume/KernelMain/Acli/
  Bootloader/Stage1/Entry 等；它们现在都是真跳转；
* **已修**：x86 的 `sys{...}`（WSYS 宿主原语块）此前只有按 aarch64 命名的那个发射器有实现，
  本后端静默丢弃 —— 已补上相同实现；`examples/helloDriver.ae` 的
  `--emit wsys` 现在**真的**发射块里的 `ntoskrnl/DbgPrint`；
* **如实登记（未实现，硬报错）**：`switch`、`guard`、`defer`、`asm{}`、`bytes{}`
  （真实源码 0 使用，语料里各有一条负例锁定"必须报错"）；aarch64 的
  `pbit`/`metal{}`/`win{}`（无 aarch64 消费者，登记）。
* **已实现**：`for`（整数区间）与 `match`（`case ... =>` 常量分派，含枚举简写）在
  x86-64/AArch64 上发射；`e0_assert for-loop`/`match` 与 macOS 运行时测试锁定。

### 11b.6 字节影响与重锁

SD-8 只在**真的存在 `continue`** 的编译单元里增加一条回跳指令：
* `Kernel.aki` / `Entry.aki`：受 `AEFSVolume.ae` 的三个 `continue` 影响 ⇒ **字节改变**
  （ActFlow 掩码哈希随之改变，见 §9.2 的重锁清单，与其余各条同批）；
* `Acli.aeb`：`Acli.ae` 当前**不含** `continue`（文件里有一条纪律注释说明"不得使用
  `continue`"，因为编译器曾把它编成空操作）⇒ SD-8 **不改**它的字节；
  这条注释现在可以删掉，`continue` 可以正常使用；
* `Keybd.hda`：无 `continue` ⇒ 不变；
* Aethelium 自己的语料/金样：`continue_loop.ae` 是新增条目，ISA 金样与既有金样不变
  （`make test` 绿）。

---

## 13. SD-9 — `hardware{ }` 块内的控制流（**实测证伪**，已加回归锁与清点）

> 报告（ACLI 线）：`hardware func atom/cas(...) { hardware { … return rax == compare/val } return false }`
> 的**块内 `return` 被静默降级**，函数恒落到块外的 `return false`，于是所有 CAS 自旋永不成功
> （dequeue/enqueue/bitmap set|clear 四处），并已在自己的代码里改成"块内只落观测值、返回在块外"。

### 13.1 结论：**证伪**（不是静默降级）

两处证据，都是同一份**原始形状**（可从 git HEAD 取回，与我构造的夹具逐字对应）：

```ae
hardware func choreographer/atom/cas(target/addr: UInt64, compare/val: UInt64, swap/val: UInt64): Bool {
    hardware {
        var rax: reg<"rax", UInt64>
        rax = compare/val
        hardware\isa\lockcmpxchg(target/addr, swap/val)
        return rax == compare/val
    }
    return false
}
```

`--emit bin --bin-flat` 反汇编（**当前编译器**；用本轮之前的编译器（SD-1..6 全部回退）得到**逐字节相同**的函数体）：

```
1D 488B45F0        mov rax,[rbp-0x10]     ← compare/val
21 4889C0          mov rax,rax            ← reg<"rax"> 绑定（无操作）
24 4989C0          mov r8,rax             ← lockcmpxchg 步骤1：保护 compare
27 488B45E8        mov rax,[rbp-0x18]     ← swap/val
2B 4889C3          mov rbx,rax            ← RBX = swap
2E 488B45F8        mov rax,[rbp-0x8]      ← target/addr
32 4889C2          mov rdx,rax            ← RDX = target
35 4C89C0          mov rax,r8             ← RAX = compare
38 F0480FB11A      lock cmpxchg [rdx],rbx ← 语义正确
3D 488BC0          mov rax,rax            ← 读回 cmpxchg 之后的 RAX
40 50              push rax
41 488B45F0        mov rax,[rbp-0x10]
45 415A            pop r10
47 4939C2          cmp r10,rax
4A 0F94C0          setz al
4D 0FB6C0          movzx eax,al
50 C9              leave                  ← 块内 return 的尾声（块外 return false 是死代码）
51 C3              ret
```

**块内 `return` 一直在发射**。原因很直接：两个后端的 `case AST_HW_BLOCK` 都是
"置 `in_hardware_block=1` 后**用普通语句发射器递归**"（x86 在 `mc_emit_stmt_inner`
的 `for (int j…) mc_emit_stmt(...)`），而 `AST_RETURN_STMT`/`AST_BREAK_STMT`/
`AST_CONTINUE_STMT`/`goto` 都在那张分派表里。

### 13.2 两后端 case 矩阵：`hardware{}` 块内控制流盘点

| 块内构造 | x86 | aarch64 | 证据 |
| :--- | :--- | :--- | :--- |
| `return`（无条件） | **正确发射** | 走同一递归分派 | 夹具 `hardware_return.ae` 第一个函数以 `48 C7 C0 5A5A5A5A C9 C3` 开头 |
| `return`（在 `if` 里） | **正确发射** | 同上 | `… 0F840E000000 jz 0x3d` 跳过 `mov rax,0xBADF00D; leave; ret` |
| `break` / `continue`（块内 `while`） | **正确发射** | 同上 | 块内循环头被回跳 2 次（`continue` + 回边） |
| `goto`（`hardware{ morph{ … goto X } }`） | **正确发射** | 同上 | `lea rax,…; mov rax,[rax]; FF E0 (jmp rax)` |
| `return`/`break`/`continue` **不在循环里** | SD-8 硬报错 | SD-8 硬报错 | 无 |

⇒ 块内控制流**没有任何需要新增硬报错的地方**（它们都能正确发射）；
真正需要硬报错的是 SD-8 那一批"分派表里根本没有 case"的构造。

### 13.3 那 ACLI 线观测到的"CAS 永不成功"是什么？

我**没有复现出来**，因此只能给出"已排除项"和"仍可能的原因"，不臆断：

**已用实测排除**：
1. 块内 `return` 被降级 —— 见 §13.1（当前编译器与修复前编译器都正确）；
2. `lockcmpxchg` 的操作数映射 —— 见 §13.1 的 `R8=compare / RBX=swap / RDX=target / RAX=compare`，
   与 `CMPXCHG [rdx],rbx` 的语义一致；
3. CAS **目标地址** 因字段偏移错而指错位置 —— `ch = ch/addr as ptr<Channel/Descriptor>`
   是**显式强转**，且 `Channel/Descriptor` 就声明在同一个编译单元的
   `PulseChoreographer.ae` 里（在 `kernelMain.aecf` 的输入清单内），所以偏移是真实的；
   同理 `arq = arq/paddr as ptr<LF/ARQ>`；
4. `Bool` 返回值的归一化 —— `setz al; movzx eax,al` ⇒ 0/1。

**仍可能需要 ACLI 线自查**（产品逻辑，不是编译器）：
`cas` 的**成功判据**是"cmpxchg 之后的 RAX（= 旧值）等于期望值"；这在
"期望值 == 交换值"**或者**"目标内存本来就等于期望值但比较寄存器被写错"两种情况下会给出
假阳/假阴。ACLI 现在的改写（`observed = after; if observed == compare/val`）与原实现
**语义等价**，所以如果改写后 CAS 才开始成功，那差异更可能来自**同一轮里的其它改动**
（例如 `PulseChoreographer.ae` 的环形协议、以及并行的 `R-55`/`R-48` 修复），
而不是块内 `return`。**建议**：把 HEAD 的原形状在你们的自证镜像里跑一遍
（它现在会正确返回），以确认症状是否已经随其它修复消失。

### 13.4 回归锁与清点（本轮新增）

* 正语料 `tests/corpus/positive/hardware_return.ae`：无条件块内 `return`（值 `0x5A5A5A5A`，
  与块外的 `0x1234` 区分）、条件块内 `return`（`0x0BADF00D`）、块内 `while` 里的
  `break`/`continue`；
* `e0_assert hardware-return`：断言 ActFlow **以块内 return 的指令序列开头**
  （`55 48 89 E5 48 C7 C0 5A 5A 5A 5A C9 C3`）、含 `48 C7 C0 0D F0 AD 0B`、
  且块内循环头被回跳 ≥2 次；
* 变异 `hardware-block-body-dropped`（把 x86 的 `AST_HW_BLOCK` 语句循环上界改成 0）
  ⇒ 断言必须 FAIL（已检出）；
* 扫描 `scan_silent_defects` 新增 **SD-9 段**：逐条列出**真实源码里 `hardware{}` 块内使用
  控制流**的站点（36 处：AethelOS 产品源码 22 处、Aethelium 示例/语料 14 处），
  只报告、不改他人代码。AethelOS 侧：
  `AInstance.ae:225/236/247`、`ActStream.ae:238/248/259/450/1173/1727`、
  `PulseChoreographer.ae:375`、`AEFS.ae:1015`、`Bootloader.ae:451`、`Entry.ae:833`、
  `PMM.ae:407/419/431/453/472`、`VMM.ae:331/342/365/380`。

> **取证时效**：本节结论的编译器指纹与复核状态见 §14.4c（凡"语言行为"结论必须附
> `aethelc` 的 sha256 + mtime）。

### 13.5 字节影响与重锁

**SD-9 没有改任何编译器代码**（只新增语料/断言/变异/扫描与文档），
所以**产物字节零变化、不需要新增任何重锁项**；上一节的 `hashes.sha256` 结论不变。
另外登记：`AethelOS/Complete/src/Entities/Acli.ae:550` 那条"本文件不得使用 `continue`"
的纪律注释**已经过时**（SD-8 之后 `continue` 是真跳转），ACLI 线可以删掉并恢复用它——
我按要求**未改 `AethelOS/**`**。

---

## 14. SD-10 — `&EXPR as T + K` 静默丢掉 `+ K`（**已定位并修复**）

### 14.1 根因：`as` 的优先级放在了 `+ - * / % << >>` **下面**

**实测证伪/证实过程**：真正的问题不是"`+ K` 从产物里消失"——它仍在产物里，
但**被降级成 `ret` 之后的一条独立死语句**。所以只找立即数会误判，必须看"算术是否落在
返回路径上"。修复前的生成（`--emit bin --bin-flat`，`func c1() : UInt64 { return &g/ix/nodes[0] as UInt64 + 0x1111 }`）：

```
fn[0] (真实函数)  55 48 89 e5 48 8d 05 .. .. .. .. 50 48 c7 c0 00 00 00 00 59 48 01 c8 c9 c3
                  push rbp; mov rbp,rsp; lea rax,[base]; mov rax,0x0([0]); add rax,rcx; leave; ret
fn[1] (死语句)    48 c7 c0 11 11 00 00 48 c7 c0 00 00 00 00 c9 c3
                  mov rax,0x1111; mov rax,0x0; leave; ret     ← `+ 0x1111` 变成独立语句，永远在 ret 之后
```

**根因**（`aec_parser.c`）：调用链是
`parse_range → parse_cast(as) → parse_shift → parse_additive → parse_multiplicative → parse_unary`，
也就是 **`as` 比 `<<`、`+ -`、`* / %` 都松**。`parse_cast` 用 `parse_shift` 取左操作数，
消费完 `as T` 就返回；那些比它**更紧**的运算符（`+ - * / % << >>`）在它下面，再也没有一层去消费 →
`parse_expression` 返回后语句解析器把 `+ K` 当成**新语句**发射（`asm` 层面可见，运行期在 `ret` 之后）。

**修法**（C 语言的强转位置）：
`parse_range → parse_shift → parse_additive → parse_multiplicative → parse_cast(as) → parse_unary`，
并把 `parse_relational` 的右操作数从 `parse_cast` 改成 `parse_range`（与左操作数同级）。

### 14.2 六写法对拍（同一个 `e0_assert cast-add`，修复前 vs 修复后）

| 写法（各带独有常量） | 修复前 | 修复后 |
| :--- | :--- | :--- |
| `&g/ix/nodes[0] as UInt64 + 0x1111` | **`+K` 在返回路径之外（死语句）** | 返回路径上 ✓ |
| `(&g/ix/nodes[0] as UInt64) + 0x2222` | ✓ | ✓ |
| 先绑局部量 `let b = … as UInt64; b + 0x3333` | ✓ | ✓ |
| `cast<UInt64>(&g/ix/nodes[0]) + 0x4444` | ✓ | ✓ |
| `&g/ix/nodes[0] + 0x5555`（不 cast） | ✓ | ✓ |
| `g/ix/nodes[0] as UInt64 + 0x6666` | **`+K` 在返回路径之外** | 返回路径上 ✓ |
| `&g/ix/nodes[0] as UInt64 + index*8` | **测试的** `index*8` 落在 `ret` 之后 | `imul` 与地址同在一个函数窗口 ✓ |

断言实现（`tests/e0_assert.py::check_cast_add`）：按 `leave; ret`(`C9 C3`) 切出每个函数窗口，
要求"该常量所在的窗口里，`lea rax,[rip+…]`(基址) 在常量之前、`add` 在常量之后" ——
即**算术必须在返回路径上**，而不是 `ret` 之后。修复前 c1/c6 判定为
"separate dead statement (the `+K` runs after `ret`)"，修复后六写法全部通过。

### 14.3 不许静默：悬空二元运算符 = 编译期硬报错

`parse_expression` 在表达式完整后检查是否仍残留 `+ - * / % << >> == != < > <= >= | ^ && || ?? ..`：
若有则**硬报错**并说明"该运算符及其右侧会被静默丢弃"。**实测**（把优先级改回旧链、
保留该 guard 的编译器上编同一夹具）：

```
[FATAL] Parse error at line 4 (col 37): unexpected '+' after a complete expression (SD-10):
        the operator and everything to its right would be silently dropped.
[FATAL] Compilation aborted due to syntax error. No output file generated.
```

⇒ 有了这条 guard，SD-10 从"静默错代码"变成"编译不过"。
（如实说明：在**修好后的调用链**上，所有运算符都会被某一层消费，所以该 guard 对合法输入
不可达 —— 它是**防回归的安全网**；它的"会开火"是用上面的旧链实验证明的。
本仓真实源码里"以二元运算符开头的续行"当时为 **0 处**，因此未对跨行续写做额外拦截 ——
R-59 已把跨行延续接入全部链层（两种写法都识别），见 §20。）

### 14.4 全仓扫描（`scan_silent_defects` SD-10 段）

* **A 类（`as T` 后面跟更紧的运算符 = 曾被丢弃的写法）：0 处**（120 个 `.ae` 文件全扫）。
  说明 AEFS 线报告的那 8 处**已经用"先绑局部量"绕开**，现树里没有残留；
  修好之后这些绕开不再必要（`&X as UInt64 + i*8` 现在是正确的写法）。
* **B 类（`A op B as T`，语义被本次修复改变）：1 处真实站点** ——
  `Aethelium/examples/UnlockDelete.ae:273` `pid = pid * 10 + (c - 48) as UInt64`
  （旧：`(pid*10 + (c-48)) as UInt64`；新：`pid*10 + ((c-48) as UInt64)`。
  两个操作数与目标类型都是整数、宽度不变 ⇒ **值相同**，只是解析形状变了；该文件不在任何门禁里）。
  扫描把它作为 INFO 列给所有者确认。
* 语义**未变**的运算符：`.. < > <= >= == != & | ^ && || ??` 这些本来就在 `as` **上面**的层里，
  与本次调整无关。

### 14.4b 归因更正（VFS 线撤回了产品侧归因）

**本缺陷本身由独立夹具证实**（见 §14.1–§14.3：`as` 优先级比 `+ - *` 松 ⇒ 残余被当新语句、
落在 `ret` 之后；已修链并加硬报错闸；变异 38→39 条全检出；字节零变化）。
**但产品侧的动机案例经受控复测证伪**：VFS 线**撤回**了"SD-10 导致 AEFS 下标恒 0"的归因 ——
①9 种写法的受控矩阵全部正确；②原探针逐字复现不出那个 `0`；③把它在 AEFS 里的改动**全部还原**后，
迷你树探针的 `idx/node/delta=0xd4`、`idx/vol/delta=0xa8`，即**寻址本来就是对的**。
⇒ `SD-10` 作为**编译器缺陷**成立并保持已修；它**不是** AEFS 那次故障的成因
（该次故障的真根因见 §15 的 SD-11 一族）。此处理方式与 §13 的 SD-9 一致：
**缺陷按独立证据判定，产品归因以受控复测为准。**

### 14.4c 取证时效纪律（凡"语言行为"结论必须附编译器指纹）

> 触发事实（另一条线实测登记）：`Aethelium/build/output/aethelc` 在 **13:31 被重建**，
> 此后「部分字段名」形态 `p\rest` 的**发射形状**变了。**这条纪律因此立项**：引用任何一条
> "语言行为"证据时，必须同时知道它对应的是**哪个编译器**。

**已自动化**：`tests/e0_assert.py` 与 `tests/run_compiler_tests.sh` 现在**每次运行都会先打印**
`compiler: aethelc sha256=… mtime=…`（指纹），因此今后任何一次取证的输出**自带编译器身份**，
不需要事后回忆用了哪个 `aethelc`。

> **读指纹的正确方式**：`aethelc` 的链接目标带 `FORCE`（§16.2），所以**每次 `make` 都会重链、
> mtime 会一直变**（本文档写作期间就从 13:36:42 走到 13:46:16）；**身份是 sha256**，
> mtime 只表示"这个二进制是什么时候建出来的"。两者要一起记：sha256 相同而 mtime 不同
> ＝同语义新构建；sha256 不同＝**语义可能变了，旧结论必须重取**。

**规则（强制）**

1. 凡"语言行为 / 发射形状"类结论，**必须随附 `aethelc` 的 sha256 与本机 mtime**。
   缺这两个的旧结论，一律标注为「**需按当前编译器重取**」，不得直接引用。
2. 凡**产品级**取证（真实源码 / 真实镜像上的量测）**早于 13:31** 的，一律标注
   「**需按当前编译器重取**」：SD-3 的 `out\rest` 命中、SD-10 的 AEFS 归因、
   SD-11 的 VFS 探针都属于这一类（SD-9/SD-10 的归因更正已经是"受控复测"的产物）。
3. 夹具级结论（前后反汇编、六写法对拍、字节零变化对照）**逐条标注**取证时所用的编译器，
   并说明是否已在当前编译器上复核；复核不成立的**如实更正**。

**已知编译器世代（本机 /tmp 对照件 + 现行件）**

| sha256[:16] | mtime | 说明 |
| :--- | :--- | :--- |
| `143079bfe72ceb01` | 11:37:42 | SD-1..SD-6 全部**反向回退**的对照件（§9.1 归因法） |
| `8ae48c85df873ba4` | 12:12:36 | SD-8 完成时（`/tmp/sd8x`） |
| `a121a281253f2d8e` | 13:00:19 | SD-10 之前的对照件（`/tmp/sd10g`） |
| `c3c58f26e988a965` | 13:26:40 | SD-11 之前的对照件（`/tmp/sd11o`） |
| `0ba38710c1051a60` | 13:34:29 | SD-11b 之前的对照件（`/tmp/sd11bo`） |
| **`7f5310cd66e22904d6b30acde93202d470fbbc3e89dc9fa53bc562bf26ec6bb2`** | **13:36:42** | **现行编译器**（含 SD-1..SD-11b、D-76、D-79）。完整 sha256 记于此 |

> 13:31 那次重建：`aec_parser.c` 的 **mtime 变成 13:31:51，但内容与 13:26 的副本
> `diff` 完全相同**（`aec_codegen.c` 仍是 12:57:32 的 SD-11b 版本）。也就是说
> **13:31 没有改解析器语义**；但重建后 `aethelc` 的**行为差异确实存在**，来源见下。

**复核结果：本节所有夹具级结论已在现行编译器（`7f5310cd`，13:36:42）上重跑**

`python3 tests/e0_assert.py --root . --aethelc build/output/aethelc` → **checks=21 failures=0**
（21 项逐一对应 SD-1..SD-11b，含全部字节级断言），另 `mutation_check.sh` **40/40**：

| 结论 | 原取证编译器 | 现行编译器复核 |
| :--- | :--- | :--- |
| SD-1 `0FB600 / 0FB700 / 8B00 / 488B00` | 本轮修复时 | ✅ `narrow-load` |
| SD-2 `FIELDS*4` 折成 `0x4080C10`、ConstantTruth 仅 1 格 | 修复时 | ✅ `const-fold` |
| SD-3 整数基底硬报错 + 无产物 | 修复时 | ✅ `field-base`（本轮另测：`SD-3` 消息 + 0 产物） |
| SD-4 `66 BA imm16` 且无裸 `BA imm16` | 修复时 | ✅ `port-imm16` |
| SD-5 无初值全局可读（RIP 相对） | 修复时 | ✅ `scalar-global` |
| SD-6 `.hda` `contract/pt@0x30` | D-76 时 | ✅ `hda-entry`；**真实件本轮复测 `Keybd.hda@0x30=0x15C9`**（与早期同值） |
| SD-7 四格式零尾 `[文件长度, size]`、`.aki` `0xE8==0xF8`/`0x0C==0xF0` | D-79 时 | ✅ `zero-tail`；**真实件本轮复测**：`Entry.aki [0x4d700,552624]`、`Kernel.aki [0x53120,569992]`、`Acli.aeb [0x2cfc,512]`、`Keybd.hda [0x1a57,3464]`，四者 `offset==文件长度`、别名相等 |
| SD-8 `continue` 回跳分布 `[1,1,2,2,2]` | 修复时 | ✅ `continue-loop` |
| SD-9 `hardware{}` 块内控制流 | 修复时 | ✅ `hardware-return` |
| SD-10 六写法对拍（`0x1111…0x6666` 全在返回路径） | 13:00 世代 | ✅ `cast-add` |
| SD-11 取址而非取值 + 元素宽度 8 | 13:26 世代 | ✅ `cast-field-addr` |
| SD-11b 硬报错 + 可操作措辞 | 13:34 世代 | ✅ `struct-object-cast` |
| SD-10/SD-11/SD-11b「字节零变化」 | 各自对照件对 | ✅ **相对结论仍成立**（同一份源码、两个编译器）；**绝对产品字节已随源码改动与重建移动**，引用字节时必须重取 |

**"`p\rest` 行为变了"——已量测、已归因（如实登记）**

同一夹具（`struct Probe/Path { rest/bytes: UInt64; rest/len: UInt64 }`，`p: ptr<Probe/Path>`），
跨世代逐条对拍发射形状：

| 形态 | SD-11 之前（`c3c58f26`, 13:26:40） | 现行（`7f5310cd`, 13:36:42） |
| :--- | :--- | :--- |
| `p\rest`（**取值**） | `mov rax,[p]; mov rax,[p]; mov rax,[rax+0x0]` = **读 `[base+0]`** | **完全不变**（仍是读 `[base+0]`） |
| `&p\rest`（取址） | `mov rax,[p]; mov rax,[p]` = `base+0` | **完全不变** |
| `p\rest[0]`（**取值**） | 走 SD-3b 兜底：**下标被丢弃**，求值对象（→ `0`） | `… push rax; mov rax,0; pop rcx; add rax,rcx; **movzx eax,byte [rax+0x0]**` = `(base+0)+0` 再**按元素读** |
| `&p\rest[0]`（取址） | 同上兜底（求值对象 ⇒ `0`） | **`base+0`**（对象地址） ← **这就是被观测到的"变成 `base + 0`"** |

**归因**：改变的是**带下标**的那两行，来自本轮 **SD-11 的修复**
（`mc_emit_indexed_address` 在符号解析失败时改为取"对象地址"而不是"求对象的值"）。
这与所有者裁定一致（**应取地址**），并且**不是新语义**：不带下标的两种形态跨世代**一字未变**
（对拍见上表，`a121a281`/`c3c58f26`/`7f5310cd` 三世代相同）。
**重要边界**：这些形态的"部分字段名"隐患本身**没有变**——偏移仍是 0，且**仍然响亮**
（现行编译器对四个形态各报一条 `SD-3 field 'p/rest' is not a member of struct 'Probe/Path'`）。
因此：
* 该观测**不推翻** SD-10/SD-11 的任何结论（它们的判据是"算术/地址是否在返回路径上"，与成员名能否解析无关）；
* 但**任何早于 13:31 的、针对 `\rest[...]` 形态的产品级量测都必须按现行编译器重取**
  （另一条线已经在现行编译器上重取：`raw_buggy == raw_base`、写入落点 `landed_at=0`、
  产品级修复前变体 `origin="CORE"`、`rest/len` 全 0 —— 这批新证据互相印证，取代早期那条）。

### 14.5 字节影响与重锁（**实测：零变化**）

用"同一份树、只把 SD-10 的解析器改动回退"的编译器（`/tmp/sd10g`）与修好的编译器
分别**整包构建 AethelOS**（`make AETHELC=… all`），逐个产物比对字节：

| 产物 | 差异区间（修复前 vs 修复后） | 与"同一编译器连编两次"的差异区间 | 结论 |
| :--- | :--- | :--- | :--- |
| `Entry.aki` | 34 段（0x14/0x2E + 0x3A800… 的 ID 表） | **完全相同（34 段）** | 代码未变 |
| `Kernel.aki` | 34 段（0x14/0x2E + 0x4E630… 的 ID 表） | **完全相同（34 段）** | 代码未变 |
| `Acli.aeb` | 3 段（0x13-0x2F AethelID、0xD8 CRC、0xE0） | **完全相同（3 段）** | 代码未变 |
| `Keybd.hda` | 3 段（0x14、0x2E、0xFC CRC） | **完全相同（3 段）** | 代码未变 |
| `BOOTX64.EFI` / `AELoader.efi` | 2 段（PE 头 0x48、0x98） | **完全相同（2 段）** | 代码未变 |

⇒ **差异集合与"同一编译器连编两次"逐段一致** = 全部是构建 ID/时间戳/CRC 的固有抖动，
**SD-10 不改变任何产品字节**（因为 8 处 AEFS 站点已被上游改成绕开写法，而唯一残留的
语义敏感站点在 examples 里、不进任何镜像）。因此：
* **不新增任何重锁项**；`tests/aki/hashes.sha256` 的处理与前面各条相同（门禁线）；
* `Acli.aeb` / `Keybd.hda` 亦不变。

### 14.6 断言、变异与回归

* 正语料 `tests/corpus/positive/cast_add_precedence.ae`（六写法 + `index*8` + `index as UInt64 * 8 + 1` + `1 + index as UInt64`）；
* `e0_assert cast-add`（第 19 项）：见 §14.2；
* 变异两条（**都要求两个后端无关、纯解析器改动**，均被检出）：
  * `cast-precedence-reverted`：回退 4 处优先级、**保留** guard ⇒ 夹具被解析器拒绝（响亮）⇒ 断言 FAIL；
  * `cast-add-silently-dropped`：回退优先级 **并删掉** guard ⇒ 历史缺陷原样复现（`+K` 变死语句）⇒ 断言 FAIL；
* `make -C Aethelium test`：语料 `pass=44`、`e0_assert 19/0`、`check_aetb_layout 12/0`、
  `scan_silent_defects hard=0`；`mutation_check.sh` **38/38**；
  `cd AethelOS && make all` EXIT=0，无头真实引导 `smokeBoot.sh` PASS。

---

## 15. SD-11 — `&(E as ptr<S>)\field[…]` 取到的是**内容**而不是**地址**

### 15.1 根因（一条叫 "address of" 的函数里，回退去求了"值"）

`&(E as ptr<S>)\arr[i]` 的 AST 是
`REFERENCE( ACCESS(member="[index]", object=ACCESS(member="arr", object=TYPECAST)) )`。

1. `&` 先试 `mc_emit_indexed_address()`；它的 `obj->type == AST_ACCESS` 分支要求
   `mc_resolve_access_layout()` 能绑定一个**符号**——而该函数开头就写着
   `if (!obj || obj->type != AST_IDENT ...) return -1;`。这里是 **cast 表达式**，
   没有符号可绑 ⇒ 解析失败 ⇒ `mc_emit_indexed_address` 直接 `return -1`。
2. `&` 于是回退到 `mc_emit_address_of_access(ACCESS([index]))`。它的第 3 步
   （`this_is_index` 分支，本意是"元素地址算不出来"的兜底）执行的是
   **`ok = mc_emit_expr(ctx, obj)`** —— 求 `(E as ptr<S>)\arr` 这个**值**。
   对数组字段就是**把字段内容读出来**（`mov rax,[rax+disp]`），
   于是"取地址"变成了"取内容"（或 0）。

**同一形状下还有第二个静默错地址**：`mc_access_index_elem_size()` 对
`obj->type == AST_ACCESS` 也只走 `mc_resolve_access_layout`，失败后落到函数末尾的
`return 1`。于是 `[8]UInt64` 数组会被按**字节**缩放（应为 8）——地址错得更远。

### 15.2 规范判定（**并附"文档缺口"上报**）

* **设计文档的确切表述**：`Aethelium/docs/AetheliumLanguageReferenceManual.md`
  §2.2 与 §8 的算符表写着 `\` = Member Access，**C 等价物为 `.` 或 `->`**。
  在 C 里 `p->f` 就是 `(*p).f`，是**左值**；`&p->f` 取的是**字段地址**。
  产品的既有写法（297 处 `(<地址> as ptr<T>)\field`、以及 `&vv\field[0]`
  绑定局部量的写法）也都按"地址"在用。
* **缺口已被所有者裁定（已关闭）**：手册原算符表**没有列出前缀 `&`**（只把 `&` 列为按位与），
  所以"`&` 作用在 cast 表达式的字段访问上"当时没有逐字规范。
  **所有者裁定：应取字段地址（与 C 的 `&p->f` 一致），不要改成报错。**
  规范已按裁定**补写进手册**（本轮改动）：
  * `AetheliumLanguageReferenceManual.md` §2.2 算符表新增一行
    "Address-of (prefix) | `&` | `&x`, `&p\field`, `&p\field[0]`"；§8 速查表把 `&`
    拆成"中缀按位与"与"前缀取地址"两行；并新增 **§3.3.1 Member access on a pointer is
    an lvalue**：`p\field` 是 C 的 `p->field`、是**左值**，`&p\field` 取成员地址、
    `&p\field[i]` 取元素地址（`基址 + 字段偏移 + i * 元素宽度`），且基址可以是任意
    产生指针值的表达式（含强转）。
  * `Aethelium语言参考手册.md` 同步补写同样三处（§2.2 表 + §8 表 + §3.3.1）。
* 反证（当时上报的依据）：若改成硬报错，会**拒绝**产品里正在使用的取址写法族
  （297 处同族写法），与现状不自洽；现在的"取地址"实现与裁定一致。

### 15.3 前后反汇编（夹具 `tests/corpus/positive/cast_field_addr.ae`，结构体 `id@0x00 [16]UInt8`、`count@0x10`、`arr@0x18 [8]UInt64`）

| 写法 | 修复前 | 修复后 |
| :--- | :--- | :--- |
| `&(v as ptr<S>)\id[0]` | `mov rax,[v]; mov rax,[v]; mov rax,[rax+0x0]` ← **读内容** | `mov rax,[v]; push rax; mov rax,0; pop rcx; add rax,rcx` ← **地址** |
| `&(v as ptr<S>)\arr[k]` | 走 SD-3b 兜底：**下标被丢弃**，且读内容 | `mov rax,[v]; add rax,0x18; push rax; mov rax,[k]; push rax; mov rax,8; pop rcx; **imul rax,rcx**; pop rcx; add rax,rcx` ⇒ `(v+0x18) + k*8` |
| `&(v as ptr<S>)\count` | 地址（不带下标，本来就对） | 不变：`mov rax,[v]; add rax,0x10` |
| `(v as ptr<S>)\count`（**取值**，不带 `&`） | 读 `[v+0x10]` | **不变**：`add rax,0x10; mov rax,[rax+0x0]`（取值路径没被动） |
| 先绑局部量 `&vv\arr[2]` | 正确 | 正确（回归锁 w5） |

### 15.4 修法

* `mc_emit_indexed_address()`：`AST_ACCESS` 分支在 `mc_resolve_access_layout` 失败时，
  改为调用 **`mc_emit_address_of_access(ctx, obj, …)`**（不带上标时**本来就正确**的那条路）
  把**对象的地址**放进 RAX，再 `goto index_scaling` 走共享的 `i * elem_size` 收尾。
  ——只让"带下标"与"不带下标"两种写法一致，没有新语义。
* `mc_access_index_elem_size()`：末尾增加一条兜底，用
  **`mc_access_runtime_type_name()`**（纯查询，不发码）拿到元素类型，
  再用 `mc_type_size_from_name()` 得到宽度；这样 `[8]UInt64` 会正确地乘 8。
* **不再静默**：`mc_emit_address_of_access` 里那条 `mc_emit_expr(obj)` 兜底的行为被
  根因修掉后仍然保留（还有其他形状会走到），但**它不再被"取地址"的路径用到**。
  同时新增 **SD-11b 响亮诊断**：`(<结构体对象> as ptr<T>)\field` ——
  把**结构体对象**（不是地址）cast 成指针时，指针值取自对象首字，编译器现在
  逐行点名并提示用 `&X`（见 15.5）。

### 15.5 全仓扫描（`scan_silent_defects` SD-11 段）

* **`&(<expr> as ptr<T>)\field` / `…\field[…]`：真实站点 0 处**
  （120 个 `.ae`，含各种嵌套写法）。原因：AEFS/VFS 线已经把受影响的写法
  改成"先绑局部量"（`let vv = v as ptr<S>` 然后 `&vv\field[0]`），
  而那条路一直是正确的。⇒ **SD-11 目前是潜伏缺陷**：夹具证明它真实存在，
  现树里没有触发点（与 SD-10 的处理方式一致）。
* **同族（正常写法）**：`(<地址名> as ptr<T>)\field` 共 **297 处真实站点**
  （`record/addr`、`acb/paddr`、`sblock/addr`、`pdn`、`medium` …），
  全部是"地址变量 cast 成指针"，本来就走对的分支、字节不变。
* **SD-11b —— 所有者裁定：硬报错（已落地）**。`(<结构体对象> as ptr<T>)\field`
  把**对象实体** cast 成指针，指针值取自对象首字 ⇒ 曾经是**静默错地址**。
  按裁定改为**编译期硬报错**，措辞可操作：

  ```
  [FATAL] Code generation failed: Failed to emit function machine code:
          probe/global/object: cannot cast the struct object 'Probe/Vol' to 'ptr<Probe/Vol>'
          (SD-11b): the pointer value would be taken from the object's first word instead of
          its address; write `&g/probe/vol` to take the object's address (line 13)
  ```

  * **传播保证**：该诊断由 `mc_emit_access_base_object()` 记录，而它的唯一调用者
    `mc_emit_address_of_access()` 原来是 `if (… == 0 && struct_name)` —— 会把 `-1`
    当成"没解析出结构体"**吞掉**，然后落到"偏移 0"的兜底上（硬报错又变回静默！）。
    因此本轮同时加了**传播闸**：调用点比较调用前后的 `ctx->err[0]`，只要**本次调用
    新记下**了致命诊断就立刻 `return -1`。
  * **断言**：`e0_assert struct-object-cast` —— 负例必须 rc≠0、stderr 含
    `cannot cast the struct object` 与 ``write `&` ``、且**不产出产物**；
    同时正例（`&X` 取址族）必须仍然编译通过。
  * **负语料**：`tests/corpus/negative/struct_object_cast.ae`（全局对象 + 局部对象两种写法）。
  * **变异**：`struct-object-cast-allowed`（把硬报错换回"放行"）⇒ 断言 FAIL（已检出）。
  * **全仓扫描（"0 处"已写成红项）**：`scan_silent_defects` 的 **SD-11b** 段用*精确*
    检测——同一文件里被声明为结构体类型的名字被 cast 成指针 ⇒ **HARD**。现树真实站点
    **0 处**（`hard=0`）；另做**植入验证**：把一条该形态写进临时目录后扫描立刻 `HARD`
    （`hard=1`）。跨文件声明的结构体由**编译器**兜住（那是精确闸门）；扫描是同文件的
    早期预警。
  * 若未来某处**确实需要**"把首字当指针"的语义，按纪律**不自行发明**，报所有者。

> **取证时效**：SD-11 的夹具结论已在现行编译器（`7f5310cd`，13:36:42）复核；
> 产品级探针（VFS 线）已在现行编译器上重取。规则与世代表见 §14.4c。

### 15.6 断言、变异、字节影响与重锁

* 正语料 `tests/corpus/positive/cast_field_addr.ae`（w1 无下标 / w2 宽元素带下标 /
  w3 **取值**路径 / w4 标量字段取址 / w5 绑定局部量）；
* `e0_assert cast-field-addr`（第 20 项）：按 `leave;ret` 切函数窗口，逐一断言
  "取址形态**没有**内容加载指令"、"`add rax,0x18` + `mov rax,8` + `imul` + `add rax,rcx`"、
  "取值形态**必须**仍有 `add rax,0x10` + `mov rax,[rax+0x0]`"；
* 变异 `cast-field-addr-evaluates-value`（把两处回退同时改回旧行为）⇒ 断言 FAIL（已检出）；
* **字节影响：实测零变化** —— 用"只回退 SD-11 两处改动"的编译器与修好的编译器分别整包构建
  AethelOS，逐产物差异区间与"**同一编译器连编两次**"**逐段完全一致**
  （`.aki` 各 34 段 ID/时间戳、`Acli.aeb`/`Keybd.hda` 各 3 段、PE 各 2 段）
  ⇒ 全部是构建 ID/CRC 抖动，**SD-11 不改变任何产品字节 ⇒ 不新增重锁项**；
* `make -C Aethelium test`：语料 `pass=45`、`e0_assert 20/0`、`check_aetb_layout 12/0`、
  `scan_silent_defects hard=0`；`mutation_check.sh` **39/39**；
  `cd AethelOS && make all` EXIT=0 + 无头引导 PASS。

---

## 16. SD-12 — 契约头注释里的"前导 `/` 化石"（照抄注释而不是照抄字节）

### 16.1 事实与根因

两次事故（`Stage1.ae` 的 `/AEFS/ANC`、`AEFS.ae` 的 `/AEFS/CKP`）**同一个根因**：
有人**照抄了注释文本**，而不是照抄字节序列。冻结契约头里写的是

```c
#define AEFS_ANCHOR_OFF_MAGIC 0u  /* 标注 [8]，紧跟的字符串却是 9 字符 "/AEFS/ANC"；数值 0x434E412F53464541 本身是对的 */
```
（上面这行本身就是化石的写法：注释标注 `[8]`，紧跟的字符串多一个前导 `/`。
本门禁会拒绝**契约头里**这种"标注与紧跟字符串不一致"的写法；本文档里它只作为反例出现，
所以按"标注与字符串不紧邻"的方式书写，避免文档自己触发门禁。）

—— 标注是 `[8]`，紧跟的字符串却是 **9** 个字符（多一个前导 `/`）；**而它标注的数值本身是对的**
（`0x434E412F53464541` 恰好 8 字节 = `"AEFS/ANC"`）。**注释与自己标注的 `[8]` 自相矛盾**，
是个主动误导的陷阱，且与同一文件里设计说明（"magic 一律恰好 8 字节（不含前导斜杠）"）冲突。

### 16.2 全仓审计与修正（Aethelium 侧 86 个契约/文档文件）

修正 **6 处**（全部是"注释文本长度 ≠ 标注宽度"）：

| 位置 | 修前 | 修后 |
| :--- | :--- | :--- |
| `aefs_layout.h:282` | `[8] "/AEFS/ANC"` | `[8] "AEFS/ANC"`（8 字节，不含前导斜杠） |
| `aefs_layout.h:357` | `[8] "/AEFS/CKP"` | `[8] "AEFS/CKP"` |
| `aefs_layout.h:393` | `[8] "/AEFS/SSA"` | `[8] "AEFS/SSA"` |
| `aefs.h:77` | `[8] "/AEFS/EXT"` | `[8] "AEFS/EXT"` |
| `aefs.h:22` | `u32 "/AEFS/ENT"` | `u32 "ENT/"`（= `0x2F544E45`） |
| `aefs.h:49` | `u32 "/AEFS/LNK"` | `u32 "LNK/"`（= `0x2F4B4E4C`） |
| `adl_iso_builder.h:416` | `[5] "EL TORITO SPECIFICATION"`（同一陷阱形状） | `[5] "EL TO"（"EL TORITO SPECIFICATION" 的开头 5 字节）` |

**数值本身全部正确 —— 逐条核对（要求 4：数值错误要先报告；实际为零）**：

| 常量 | 注释里的值 | 核对结果 |
| :--- | :--- | :--- |
| `AEFS_ANCHOR_OFF_MAGIC` | `0x434E412F53464541` | = LE u64(`"AEFS/ANC"`)，8 字节 ✓ |
| `AEFS_CKPT_OFF_MAGIC` | `0x504B432F53464541` | = LE u64(`"AEFS/CKP"`) ✓ |
| `AEFS_SSA_OFF_MAGIC` | `0x4153532F53464541` | = LE u64(`"AEFS/SSA"`) ✓ |
| `AEFS_ENT_MAGIC_U32` | 「`/AEFS/ENT`」 | 实测 `0x2F544E45` ⇒ 内存字节 `45 4E 54 2F` = **`ENT/`** ✓（消费侧一致：`AethelOS/docs/handover/AEFS-IMPL.md` §3.8 记 `ENT/`；`vfs-partial-field-fix.md` 把该值列为合法，且 `genAefsProbe.py`/`mkAefsFixture.py`/`aefs.c:25` 同值） |
| `AEFS_LNK_MAGIC_U32` | 「`/AEFS/LNK`」 | 实测 `0x2F4B4E4C` ⇒ `LNK/` ✓（同 §3.9） |
| `AEFS_POOL_MAGIC_LEN` | — | `8u` ✓，且所有 `memcpy/memcmp` 都用 8 字符字面量 |

**未算化石、未改**（断言不会误报的形态）：`char segname[16]; /* 如 "__TEXT" */`、`uint8_t name[128]; /* 例如 "home" */`
这类"**数组声明尺寸** + 举例值"——断言只认注释里**紧邻**的 `<宽度> "TEXT"`。

### 16.3 断言（已做成门禁，将来再写化石当场红）

`tests/check_layout_comment_lengths.py`（新；接入 `make test` 与 `test-layout`）：

* **规则 A**：注释里**紧邻**的 `[N] "TEXT"` ⇒ `byte_length(TEXT) == N`；
  `u8|u16|u32|u64 "TEXT"` ⇒ 1/2/4/8；`\xNN` 转义按 1 字节计。
* **规则 B**：注释里 `[N] … 0xHEX` 且中间有 `小端/大端` ⇒ `byte_width(HEX) == N`（守住数值侧）。
* 当前：`checks=11 failures=0`。
* **植入验证**：把 `"AEFS/ANC"` 改回 `"/AEFS/ANC"` ⇒ 立即
  `FAIL … annotation [8] next to "/AEFS/ANC" (9 bytes) -- a comment that disagrees with its own
  byte count`，`rc=1`。
* **变异**：`layout-comment-fossil-restored`（把该行注释改回化石）⇒ `e0_assert layout-comment-lengths`
  必须 FAIL —— **已检出**。
* 覆盖范围：Aethelium 侧（`core/**/*.h|*.inc|*.c|*.asm|*.py`、`docs/*.md`、`eightcc/*`、`tools/*.py`）。

### 16.4 只报告、不改 `AethelOS/**`

* `AethelOS/script/mkAefsFixture.py:461/477/507/523` 仍写 **9 字节**：
  `ssa[0:9] = b"/AEFS/SSA"`、`anchor[0:9] = b"/AEFS/ANC"`、`ck[0:9] = b"/AEFS/CKP"`、`vreg[0:9] = b"/AEFS/VOL"`。
  读侧只比较前 8 字节仍会匹配，但第 9 字节 `/` 会压在 `version@8` 上——正是历史上 Stage-1
  "magic 与 version 字段重叠"那一形态。**建议该线改成 8 字节**（我只报告）。
* `AethelOS/docs/handover/*.md` 里的 9 字节 `"/AEFS/ANC"` 是**历史事故记录**（描述已废止的旧形态），
  属正确表述，无需改。`vfs-partial-field-fix.md:829-830` 已在描述本节要修的化石本身。

### 16.5 同族构建缺口：**"输入改了但目标不重烘"**（本轮一并修好）

按另一条线的 ISO 教训（`build/AethelOS.iso` 是空 FAT，而 `make all` 因"已是最新"返回 0）
自查我方构建，**实测到同族缺口两处**：

| 缺口 | 实测（改输入 + 构建） | 后果 |
| :--- | :--- | :--- |
| `core/toolsASM/include/aethel_layout.inc` 由 `*_layout.h` 生成，但**既无生成规则**、也**不是任何 NASM 对象的先决条件** | `touch aetb_layout.h && make compilerCore` ⇒ 13 个 C 对象重编，而 `.inc` **mtime 不变**、`binary_weaver.o` **mtime 不变** | 织进 AKI 的偏移会来自**旧** `.inc`（`make test` 的 `layout-inc-fresh` 门禁会红，但 `make all` 单独跑就会烘旧值） |
| `abi_table.c/.h` + `core/abi/AethelABI.ae` 由 `eightcc/*.tsv` 生成，但**无生成规则** | `touch eightcc/*.tsv && make compilerCore` ⇒ `abi_table.o` **不重编** | 用旧 ABI 表编译（`gen_abi_table --check` 门禁会红，但构建不重烘） |

**修法**（Makefile，均为"把生成物接进依赖图"，与 §17.1 的 `-MMD` 同一族）：

```make
$(AETHEL_LAYOUT_INC): $(LAYOUT_HEADERS) tools/gen_layout_inc.py
	@$(PYTHON) tools/gen_layout_inc.py --root $(ROOT) --write
$(OUTPUT_DIR)/core/toolsASM/%$(OBJ_EXT): $(ROOT)/core/toolsASM/%.asm $(AETHEL_LAYOUT_INC)

$(COMPILER_C_ABI_TABLE): $(wildcard $(ROOT)/eightcc/*.tsv) $(ROOT)/tools/gen_abi_table.py
	@$(PYTHON) tools/gen_abi_table.py --root $(ROOT) --write
```

**验证**（两处都实测）：
* 再 `touch aetb_layout.h` ⇒ 日志出现 `[GEN] Regenerating aethel_layout.inc …` + 三个
  `[NASM] Assembling: …`（含 `binary_weaver.asm`），`.inc` 与 `.o` 的 mtime 均**新于**头文件，`rc=0`；
* 再 `touch eightcc/*.tsv` ⇒ 出现 `[GEN] Regenerating the ABI artifacts …` + `[CC] Compiling: abi_table.c`，
  `abi_table.o` 的 mtime **新于** TSV，`rc=0`；
* 两个生成器都**幂等**（连续 `--write` 两次内容哈希不变），所以不会造成构建抖动。

> AethelOS 侧的 `build/AethelOS.iso` 同族问题按纪律**只知悉、不改**（其 Makefile 不在我的修改范围）；
> 教训记为纪律：**门禁必须校验产物本身**，`make` 的"已是最新"不等于产物正确。

---

## 17. 附带发现：两个"静默用旧东西"的构建系统缺陷（本轮真实踩到）

### 17.1 Makefile 的对象规则**不跟踪头文件** ⇒ 改头文件后静默链接新旧结构体

`$(OUTPUT_DIR)/core/toolsC/compiler/%$(OBJ_EXT): $(ROOT)/core/toolsC/compiler/%.c`
只把 `.c` 当先决条件。D-79 落地时我给 `HdaEmitOptions` 加了一个字段，`aethelc_main.o`
却**没有重编**，于是调用方按旧的小结构体压栈、`hda_gen.o` 按新的读越界的字段 ——
`pulse/memory size` 写进去是**垃圾**。这正是本轮的主题：编译成功、链接成功、
产物是错的，且没有任何诊断。

**修法**：所有 C 对象规则加 `-MMD -MP`，并 `-include` 对应的 `.d`
（`DEPFLAGS`，见 Makefile 顶部与末尾）。验证：`touch core/.../hda.h && make compilerCore`
→ `aethelc_main.c` / `aec_codegen.c` / `hda_gen.c` 全部重编。

### 17.2 GNU make 3.81 的秒级时间戳 ⇒ 同一秒内的重编**不触发重链接**

macOS 自带 GNU make 3.81 用**秒**比较 mtime：若某个 `.o` 的重编与上一次链接落在同一秒，
make 认为二进制不需要重链，于是**变异后的编译器其实还是旧的**。本轮变异校验里
`hda-contract-entry-zero`、`srv-literal-id` 两条就是这样"应用了、重建了、断言却通过"
（=`变异未检出`），是一次**真实的假绿**。

**修法**：
* 产品 Makefile：链接目标加 `FORCE` 先决条件，**每次 make 都重链**（约 1 秒）；
* 变异夹具：`rebuild()` 先 `rm -f "$AETHELC"`，永不复用上一次的二进制。
* 另注：`restore_sources` 改用 `cp -Rp`（保留快照 mtime），否则每次恢复都刷新所有
  源文件时间戳，会把"只重编一个对象"退化成全量重建。

---

## 18. CR-10 — 解析不出来的左值必须硬报错，绝不静默丢弃整条赋值

### 根因（五个"解析失败但静默降级"的入口，同一族）

`AetheOS/Complete/src/Hardware/input/Keybd.ae` 的 `keybd/bind()` 把成员分隔符写成了 `/`：

```
g/keybd/ring/page/upcall\abi = KEYBD/UPCL/ABI     // 应为 g/keybd/ring/page\upcall\abi
```

`g/keybd/ring/page/upcall` 不是已声明的全局，地址构造失败，赋值发射器把 store 丢掉并
**返回成功**：8 条环头赋值一条都没生成，环头 8 个字全 0，内核 `Hdw/PlsB` 以
`Err/Args r=0x20` 拒绑，整条键盘链路死了几个月 —— `rc=0`，而且因为 `mc_error` 只在发射
失败时才打印，连诊断都没有。

同族的五个入口（本轮全部收口）：

| # | 形态 | 修复前 | 修复后 |
| :-- | :--- | :--- | :--- |
| 1 | `g/a/b\c = v`（基名不解析，`/` 写成 `\`） | store 静默消失，rc=0 | 硬报错，并**拼出正确路径** `did you mean 'g/a\b\c'?` |
| 2 | `g/x\未声明成员 = v`（结构体已知） | 写到偏移 0（覆盖首个字段） | 硬报错，给出结构体名 + 候选字段 |
| 3 | `g/未声明全局 = v`（裸标识符） | 整条语句消失，rc=0，无诊断 | 硬报错，点名对象与行号 |
| 4 | `g/未声明[i] = v`（带下标） | 凭空造 extern 符号 + PC32 重定位；`.hda/.srv` 没有重定位区，位移留 0，store 落进**代码段** | 硬报错；显式 `extern var` 不受影响 |
| 5 | `g/无初值全局 = v`（零尾/BSS 标量） | 只判 `kind == MC_SYM_GLOBAL`，PulseMemory 被跳过 ⇒ store 静默消失 | **把 store 修好**（合法左值不该拒绝）：`mc_emit_global_addr` 本来就同时处理两种 kind |

第 4 条顺带找出产品里的真实命中：`AethelOS/Complete/src/DMKernel/reg/RegistryKeys.ae:118`
写的是裸 `digits[0] = 48`，而声明是 `g/reg/keys/digits`（同函数 122 行用的是正确名字）——
旧编译器把它编成"未解析 extern + 位移 0"，内核一直在往自己的镜像里写 48。修好这一行后
内核构建通过，产物与修复前**逐字节相同**（正确源码上 CR-10 零字节影响）。

### 修法

* 新增 `mc_lvalue_error()`（点名 + 置 `type_name_error` 粘滞位，让发射器拒绝产物）与
  `mc_lvalue_separator_hint()`（当某个**已声明**全局是本路径的分隔符前缀时，把正确写法
  拼出来 —— 这正是 `/` 与 `\` 笔误的判定依据）。
* 三个丢弃点（裸标识符、成员、下标）与"基对象解析失败"、"已知结构体未知成员"全部改为
  `mc_error` + `return -1`；`mc.err` 由 256 扩到 640 字节，否则提示被截断。
* 保留的一档：结构体布局**不在本单元**（UEFI 协议类型/AELibrary 模型）无法证明成员
  不存在，仍按偏移 0 兜底 + 逐行 stderr 点名。

### 封锁

* 负语料 ×4：`cr10_slash_member_lvalue.ae`（真实 Keybd 形状）、`cr10_unknown_member.ae`、
  `cr10_dropped_store_global.ae`、`cr10_indexed_undeclared.ae`。
* 正语料 ×2：`cr10_member_path_stores.ae`（断言两条 store 真的落在 +0x0/+0x8，
  仅 rc=0 曾经什么也证明不了）、`cr10_extern_indexed.ae`（显式 `extern var` 仍可链接）。
* 断言：`tests/e0_assert.py --only cr10-lvalue-resolved`（反汇编走 `lea`/`add rax` 累计位移）；
  零尾写入另由 `--only pulse-refs-base` 覆盖。
* 变异 ×4：`cr10-lvalue-silent-drop-member`、`cr10-lvalue-silent-drop-ident`、
  `cr10-zero-tail-store-dropped`、`cr10-indexed-extern-fallback`。

## 19. CR-12 — 入口是"位置即语义"？只有 `.aki` 是；其余四个容器入口是显式字段

### 事实（两侧都实测过）

| 容器 | 入口由谁决定 | 权威字段 | 位置即语义？ |
| :--- | :--- | :--- | :--- |
| `.aki` | `AethelOS/Genernal/src/boot/uefi/Stage1.ae:2071`：`entry = buf + M/Ld64(buf + AKI/OFF/ACT/OFFSET)` | **ActFlow 区首字节**（`act/flow@0x40`） | **是** |
| `.aeb` / `.iya` | `ModuleLoader.ae:755`：`entry = act/flow@0x40 + genesis@0x30` | `genesis@0x30`（ActFlow 内偏移） | 否 |
| `.srv` | `ModuleLoader.ae:750`：`entry = act/flow@0x40 + genesis@0x30` | `genesis@0x30` | 否 |
| `.hda` | `ModuleLoader.ae:772`：`entry = act/flow@0x60 + contract/pt@0x30`（`== 0` ⇒ 显式拒装 `why=4`） | `contract/pt@0x30` | 否 |
| `.efi`/`.pe`/`.exe`/`.sys` | PE 头 `AddressOfEntryPoint`（`pe_gen.c:315`，由 `@entry` 偏移算出） | PE 头 | 否 |

`.aki` 之所以特殊：`genesis/pt@0x30` 在 AKI 写入链里是**装载基点 `0x100000`**（`aki_gen.c:177`，
x86-64 1MiB 标准加载点；API 是 `aki_header_set_genesis_point()`，语义是*地址*而不是 ActFlow 偏移），
与 AETB 里同名同偏移字段（ActFlow 相对入口）**语义不同**，且 Stage1 **根本不读它** ——
所以"把入口写进头字段"在 `.aki` 上不成立，除非同时改 Stage1 与 AKI 写入链。

### 事故与修法

有人在 `KernelMain.ae` 的 `@entry kernel/main` 之前加了两个辅助函数。aethelc 按源文件顺序发射
函数 ⇒ `act/flow@0x40` 指到辅助函数序言，机器启动即 `IY/EXC vec=0x6 #UD`，`Kernel.aki active`
一行都没有，**编译 rc=0、零告警**。

* **`.aki` 走 B（硬报错）**：`codegen_generate` 在入口解析完成后判定
  `target_format == AKI && entry_point != 0 && entry_point != funcs[0].offset` ⇒ 拒绝产物，
  消息点名 `@entry` 函数、它的偏移、抢到 0 偏移的函数，并给出两种改法：
  `the `.aki` entry is the FIRST emitted function (CR-12): ... so '@entry cr12/Main' at +0x2c is
  unreachable while 'cr12/Helper' is emitted first at +0x0.  Move the `@entry` function to the top
  of its unit, or move 'cr12/Helper' after it`。
* **其余四个容器走 A，且已经是显式**：实测把 `@entry` 放在第三个函数时，
  `.aeb`/`.aetb` 的 `genesis@0x30 = 0x2c`（**等于符号表里 `cr12/Main` 的地址**）、
  `.hda`/`.srv` 的入口字段同样 = 0x2c，装载器公式 `act/flow + entry` 恰好落在入口函数体上
  （首条被发射的函数在 0 偏移、函体标记是 `mov rax,0xABCD`）。本轮把它**锁住**：
  编译器侧不需要改，断言 `entry-explicit` 守住"字段 = 真实入口"。

### 封锁

* 反例 `negative/cr12_aki_entry_not_first.ae`（+ `.ae.args = --emit aki`）：辅助函数在 `@entry`
  之前 ⇒ 必须失败，且消息含"the `.aki` entry is the FIRST emitted function" / `cr12/Main` /
  `cr12/Helper`，且**不得留下产物**。
* 正例 `positive/cr12_explicit_entry.ae`：同一形状对 `.aeb/.aetb/.hda/.srv` 必须编译通过。
* 断言：`e0_assert.py --only cr12-aki-entry`、`--only entry-explicit`。
* 变异：`cr12-aki-entry-check-off`（关掉判定 ⇒ 反例编译通过）、
  `entry-explicit-genesis-zero`（`.aeb` genesis 写 0 ⇒ 正例断言红）。
* 顺带修好两个**自身就被这个缺陷坑到**的 e0 夹具：`ZERO_TAIL_FIXTURE`、`CONST_FIXTURE`
  都把 `@entry` 写在辅助函数之后，它们的 `.aki` 变体一直在造"入口指向辅助函数"的产物
  （字节层断言只看头部，所以没人发现）—— 现在 `@entry` 提到最前。

## 20. R-59 — 跨行运算符：多行 `||` 延续必须被识别，整族算符必须在每个目标上可生成

### 根因（解析器一处 + 代码生成两处的同族三 defect）

lexer 对每个物理行发 `TK_NEWLINE`，而二元运算符链的每一层（`parse_logical_or` 直到
`parse_multiplicative`，外加 `as` 与范围）都**不越过换行看运算符**，于是跨行断开的链
在两种写法下都死在边界上：

```
a ||                 a
   b                     || b
```

* 运算符在行尾（`a ||` ⏎ `b`）：`Expected expression` —— 运算符后面的换行被当成语句结束；
* 运算符在续行行首（`a` ⏎ `|| b`）：同样报错 —— 没有任何一层越过换行去找运算符。
  前一种写法是**响的**（parse error），后一种在 `+` 上曾经是**静默的**：`return X` ⏎ `+ Y`
  的 `+ Y` 落成 `ret` 之后的死语句（SD-10 的姊妹形状，`cr6_ptr_stride.ae` 的入口正是
  7 行这种写法，求和从来就没加上去过）。

同根的两处**代码生成静默/宽度缺陷**（§8.1.4 族）：

* aarch64 二元分派的尾部是裸 `return 0`：没有分支认领的运算符把左操作数一起丢掉、
  把右操作数当结果返回 —— `??` 正是此形（x86 侧早已改成 `mc_error`，aarch64 侧漏了）；
* x86 的 `&&`/`||` 序列无条件发射 `48` REX 前缀，16/32 位机器发出的是 64 位 test
  （其余算符都按 `mc_is_x64` 约定守卫，唯独这两个分支没有）。

另有一处折叠表脱同步：owner ruling（2026-01-30）判定除法是 `÷`、`/` 从不是算术运算符，
而常量折叠表里登记的偏偏是 `/`、漏了 `÷` —— `const A = 10 ÷ 2` 被 SD-2 拒掉。

### 修法

* 新增 `bridge_to_ops()`：链层**仅当**边界换行之后跟着本层的运算符时才消耗这些换行
  （光标落到运算符上），否则光标不动、换行仍是语句分隔符；每层再在运算符之后跳过换行
  才取右操作数。13 层全部接入（11 个二元运算符层 + 范围 + `as`）。单行写法走的就是
  成员判定，**x86-64 字节零变化**。
* `??` 补上发射（nil 即 0，`a ?? b` = `a != 0 ? a : b`；右操作数本就在累加器里，只有
  "取左"一侧需要指令）：x86 为 `test` + `jz rel8` + `mov`（16 位底线不假设 PPro 级硬件，
  故不用 CMOVcc；只借 CX/AX 与标志位，R-54 成立）；aarch64 为 `CMP X1,#0` +
  `CSEL X0,X1,X0,NE`。aarch64 尾部的 `return 0` 改为 `mc_error`（§8.1.4，与 x86 同规则）。
* x86 `&&`/`||` 的两个 REX 前缀加 `mc_is_x64` 守卫：`85 C9`/`85 C0` 在 16 位是
  test cx,cx / test ax,ax、在 32 位是 test ecx,ecx / test eax,eax，setne/movzx/and/or/mov
  的编码模式中性；x86-64 字节不变。
* 常量折叠表补 `÷`（与 `/` 同一分支；`/` 保留 —— 它本来就折叠，去掉是行为变化）。

### 封锁

* 正语料 `tests/corpus/positive/multiline_or_continuation.ae`：`or/eol` 与 `or/lead` 是
  同一函数的两种跨行写法；`and/multi` 是三操作数 `&&` 链；`coalesce/multi` 是跨行 `??`
  加跨行 `+`；`sum/lead` 是 cr6 入口形状（行首 `+` 续行）；`cast/cont` 锁 `as` 层
  （SD-10 的运算符）的跨行写法；`const HALF = 100 ÷ 4` 锁 `÷` 折叠。
* 断言 `tests/e0_assert.py --only or-continuation`：四目标（x86 16/32/64 + aarch64）
  全部编译通过；两种 `||` 写法的函数窗口**逐字节相同**且各含 2 个比较、由 `or` 相连；
  行首 `+` 链的三项全部落在返回路径上（无 `ret` 后死语句）；每个目标的 `??` 形状
  （`85 C9 74 02 89 C8` / REX 形式 / `CMP`+`CSEL`）逐一在场；16/32 位的 `||` 序列
  无 REX、x86-64 序列与锁定字节一致。
* 变异 ×4：`or-continuation-unbridged`（拆桥 ⇒ 夹具编不过）、
  `coalesce-silently-dropped`（去 aarch64 CSEL ⇒ 静默丢算符）、
  `logical-and-or-rex-unconditional`（还原无条件 REX ⇒ 16/32 位断言红）、
  `const-div-fold-reverted`（折叠表去 `÷` ⇒ SD-2 拒编）。

## 附：复现命令

```sh
# 1) 编译器门禁（含七类断言 + 全仓扫描）
cd Aethelium && make test

# 2) 变异实测（独立副本；32 条必须全部被检出）
cd Aethelium && tests/mutation_check.sh

# 3) 全仓同类扫描（默认同时扫 Aethelium + ../AethelOS；--gate 只对 HARD 失败）
cd Aethelium && python3 tests/scan_silent_defects.py --root . --gate

# 4) 消费者回归
cd ../AethelOS && make all

# 5) 单条断言 / 单条变异
cd ../Aethelium && python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only hda-entry
MUT_ONLY=hda-contract-entry-zero tests/mutation_check.sh

# 6) D-79 零尾声明（四个格式同一对字段 0xF0/0xF8）
python3 -c '
import struct
for name in ("Kernel.aki","Entry.aki","Acli.aeb","Keybd.hda"):
    p="/Users/jyld/Documents/GitHub/AethelOSDEV/AethelOS/build/output/"+name
    d=open(p,"rb").read()
    off=struct.unpack_from("<Q",d,0xF0)[0]; sz=struct.unpack_from("<I",d,0xF8)[0]
    print(name, "file=%d pulse=[%#x, %d] offset==filesize=%s" % (len(d), off, sz, off==len(d)))
'
cd Aethelium && python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only zero-tail

# 7) SD-8 `continue`：回跳分布必须是 [1,1,2,2,2]
cd Aethelium && python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only continue-loop
#    真实站点（AEFSVolume.ae 的三个 continue）的定向验证见 §12.3

# 8) 真实引导路径（`make qemu` 的等价物，无头）
cd ../AethelOS && script/smokeBoot.sh --max-secs 180

# 9) SD-10 `as` 优先级：六写法对拍 + 悬空运算符硬报错
cd Aethelium && python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only cast-add
#    全仓 A 类（曾被丢弃的写法）必须为 0：
python3 tests/scan_silent_defects.py --root .. 2>/dev/null | grep "SD-10"

# 10) SD-11 `&(E as ptr<S>)\field[...]` 必须取地址
cd Aethelium && python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only cast-field-addr
python3 tests/scan_silent_defects.py --root .. 2>/dev/null | grep "SD-11"

# 11) SD-11b `(<结构体对象> as ptr<T>)` 必须编译失败
cd Aethelium && python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only struct-object-cast

# 12) SD-12 契约头注释长度门禁（含植入验证：改回化石必须红）
cd Aethelium && python3 tests/check_layout_comment_lengths.py --root .

# 13) `.hda` 入口的真实值
python3 - <<'PY'
import struct
d = open('/Users/jyld/Documents/GitHub/AethelOSDEV/AethelOS/build/output/Keybd.hda','rb').read()
act_off, act_sz = struct.unpack_from('<QQ', d, 0x60)
cp = struct.unpack_from('<Q', d, 0x30)[0]
print(f"contract/pt@0x30={cp:#x} act/flow=[{act_off:#x},{act_sz}] body={d[act_off+cp:act_off+cp+6].hex()}")
PY
```

# 14) CR-10 左值解析失败必须硬报错（正反夹具 + 变异）
cd Aethelium && python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only cr10-lvalue-resolved
cd Aethelium && tests/run_compiler_tests.sh build/output/aethelc | grep cr10
cd Aethelium && python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only pulse-refs-base
```

# 15) CR-12 入口语义（`.aki` 位置即入口 = 硬报错；其余容器显式字段 = 正例）
cd Aethelium && python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only cr12-aki-entry
cd Aethelium && python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only entry-explicit
cd Aethelium && tests/run_compiler_tests.sh build/output/aethelc | grep cr12
```

# 16) R-59 跨行运算符延续（`||` 两种写法 + `&&`/`??`/行首 `+`/`÷` 折叠，四目标矩阵 + 变异 ×4）
cd Aethelium && python3 tests/e0_assert.py --root . --aethelc build/output/aethelc --only or-continuation
cd Aethelium && tests/run_compiler_tests.sh build/output/aethelc | grep multiline
cd Aethelium && for t in or-continuation-unbridged coalesce-silently-dropped logical-and-or-rex-unconditional const-div-fold-reverted; do MUT_ONLY=$t tests/mutation_check.sh | tail -1; done
```
