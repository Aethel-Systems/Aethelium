# Aethelium 语言参考手册

**版本**: 1.0 (Bootstrap Core)  
**适用对象**: 系统架构师、内核开发者、裸机编程人员

## 1. 引言与设计哲学 (Paradigm Purge)

Aethelium 是一门为现代硬件而生的系统级语言。为了消除 Unix 时代的遗留包袱，我们执行了严格的“范式清洗”：

1.  **拒绝下划线**：标识符禁止使用 `_`（蛇形命名法），推荐使用 `/` 进行逻辑分层。
2.  **符号重定义**：`/` 被归还给标识符命名空间，除法运算回归其数学本源 `÷`。
3.  **层级访问**：成员访问与枚举使用 `\`（反斜杠），以此区别于命名空间路径。
4.  **无运行时**：没有 `main` 函数，只有 `@entry` 入口点；没有 libc，只有直接的硬件指令。

---

## 2. 词法结构

### 2.1 标识符 (Identifiers)
标识符用于变量名、函数名、类型名。
*   **允许**：字母、数字、`/` (正斜杠)。
*   **禁止**：`_` (下划线)、以数字开头。
*   **风格**：Aethelium 推荐使用 **Leaning-Tower** 命名法。

```aethelium
// 正确
var system/cpu/count: UInt64
var pci/bus/id: UInt8

// 错误
var system_cpu_count: UInt64  // 禁止下划线
var 2nd/bus: UInt8            // 禁止数字开头
```

### 2.2 运算符变更
由于 `/` 用于标识符，数学运算符发生了以下变更：

| 运算 | 符号 | 示例 | 说明 |
| :--- | :--- | :--- | :--- |
| 除法 | `÷` | `a = 100 ÷ 4` | 必须使用 UTF-8 字符 `0xC3 0xB7` |
| 成员访问 | `\` | `ctx\rip` | 访问结构体成员或对象属性 |
| 取地址（前缀） | `&` | `&x`、`&p\字段`、`&p\字段[0]` | 对左值取地址；见 §3.3 |
| 枚举引用 | `\` | `\Success` | 引用枚举值或状态 |
| 路径分隔 | `/` | `sys/io/port` | **属于标识符名称的一部分** |

### 2.3 字面量
*   **整数**: `123`, `0xFF`, `0b1010`。
*   **字符串**: `"Hello World"` (UTF-8)。
*   **布尔值**: `true`, `false`。
*   **空值**: `nil`。

---

## 3. 类型系统 (Type System)

Aethelium 采用强类型系统，所有类型必须显式声明。

### 3.1 基础类型
*   `UInt8`, `UInt16`, `UInt32`, `UInt64` (无符号整数)
*   `Int8`, `Int16`, `Int32`, `Int64` (有符号整数)
*   `Float`, `Double` (浮点数)
*   `Bool` (布尔)
*   `Void` (空类型)

### 3.2 硬件强类型
为了防止内核开发中的地址混淆，Aethelium 引入了地址强类型：
*   `PhysAddr`: 物理地址（不可直接解引用，需映射）。
*   `VirtAddr`: 虚拟地址。

### 3.3 指针与视图
*   **指针**: `ptr<T>`。表示指向类型 T 的内存地址。
*   **视图 (Zero-Copy View)**: `view<T>`。
    *   `view<T>` 是 Aethelium 的核心特性，它将一段裸内存区域“解释”为类型 T，而不发生数据拷贝。
    *   常用于解析网络包头、ACPI 表、文件系统元数据。

```aethelium
// 将原始字节指针转换为 ACPI 表头视图
let raw/ptr: ptr<UInt8> = ...
let acpi/table = raw/ptr as view<ACPI/Header>

// 直接读取，无需 memcpy
if acpi/table\signature == 0x54445352 { ... }
```

#### 3.3.1 指针上的成员访问是左值

`\` 是 C 的 `.` **或 `->`**（见 §2.2）。当基址是指针——`ptr<T>`、`view<T>`，
或任何产生指针值的表达式（例如强转）——`p\字段` 表示成员本身，即 C 的 `p->field`，
它是**左值**。因此：

*   `&p\字段` 取的是**该成员的地址**，不是它的值；
*   `&p\字段[i]` 是元素 `i` 的地址：`基址 + 字段偏移 + i * 元素宽度`；
*   基址可以是任意产生指针值的表达式，所以 `&(E as ptr<S>)\字段[i]` 的含义是
    “把 `E` 强转为 `ptr<S>`，再取 `字段[i]` 的地址”；
*   若 `object` 是结构体**实体**（不是地址），写 `(object as ptr<S>)\字段` 是
    **编译错误**：那样指针值会来自对象首字；请改写为 `&object`。

### 3.4 硬件绑定类型
*   `reg<"name", T>`: 物理寄存器绑定。将变量直接映射到 CPU 寄存器。
*   `port<T>`: I/O 端口抽象。
*   `vector<T, N>`: SIMD 向量类型（如 `vector<UInt8, 32>` 对应 YMM）。

---

## 4. 声明与定义

### 4.1 变量
使用 `var` (可变) 和 `let` (不可变)。

```aethelium
// 变量声明语法：var 名称: 类型 = 值
var counter: UInt64 = 0
let max/limit: UInt64 = 100

// 物理寄存器绑定 (仅在 hardware 块中有效)
var rax: reg<"rax", UInt64>
rax = 1  // 生成: mov rax, 1
```

### 4.2 结构体 (Struct)
支持 `@packed` 和 `@aligned(n)` 装饰器。

```aethelium
@packed
struct EFI/SystemTable {
    header: EFI/TableHeader
    firmware/vendor: ptr<UInt16>
    firmware/revision: UInt32
    // ...
}
```

### 4.3 函数 (Func)
函数定义使用 `func` 关键字。返回值类型使用 `:` 指定。

```aethelium
// 语法: func 名称(参数: 类型): 返回类型
func kernel/init(boot/info: ptr<BootInfo>): Void {
    // ...
}
```

### 4.4 装饰器 (Decorators)
*   `@entry`: 标记程序的入口点（替代 main）。
*   `@gate(type: ...)`: 定义特殊的硬件门函数（中断、异常、系统调用）。
    *   `@gate(type: \interrupt)`: 自动生成 `iretq` 返回。
    *   `@gate(type: \syscall)`: 自动处理 `sysretq`。
    *   `@gate(type: \efi)`: 遵循 Microsoft x64 ABI (用于 UEFI)。
    *   `@gate(type: \naked)`: 不生成序言和尾声。
    *   `@gate(type: \rom)`: ROM固件入口，不自动生成序言/尾声。

---

## 5. 控制流 (Control Flow)

### 5.1 条件与循环
Aethelium 摒弃了 C 风格的 `for(;;)`，采用更现代的迭代器风格。

```aethelium
if x > 10 {
    // ...
} else {
    // ...
}

// 无限循环 (替代 while(true))
loop {
    if status\ready { break }
}

// 条件循环
while x < 100 {
    // ...
}

// 整数区间迭代循环（`..` 含端点，`..<` 不含端点）
// 边界只求值一次；循环变量是新的局部量。
for i in 0..n {
    // i = 0, 1, ..., n
}
for i in 0..<n {
    // i = 0, 1, ..., n-1
}
```

区间是升序的：`start > end` 时循环体一次也不执行。语言没有降序形式；
需要倒序时请用索引表达式自行计算。

### 5.2 模式匹配 (Match)
用于替代 switch，支持枚举和数值。每个分支使用胖箭头 `=>`（`->` 不属于本语言）。
分支不会贯穿，`break` 只退出 match，`default` 可省略。case 模式必须是编译期整数/枚举
常量；枚举值使用 `\Case` 简写，显式序号（`case Name = 7`）会被采用并从该值继续编号。

```aethelium
match port\status {
    case \Ready => { handle/ready() }
    case \Error => { handle/error() }
    default => { wait() }
}
```

### 5.3 形态置换 (Morph)
**硬件层独有特性**。`morph` 块表示控制流的终结与上下文的彻底切换。

```aethelium
hardware func context/switch(next: ptr<Thread>) {
    // ... 保存当前状态 ...
    
    // 执行形态置换：加载新栈、切换页表、跳转指令指针
    morph {
        reg<"rsp"> = next\rsp
        reg<"cr3"> = next\cr3
        goto next\rip
    }
    // 此处代码永远不会执行
}
```

---

## 6. 系统层级块 (System Blocks)

Aethelium 将代码分为不同的抽象层级，通过特定的块语法隔离。

### 6.1 `hardware { ... }`
硬件层代码块。在此块中可以：
*   绑定物理寄存器 (`reg<...>`)。
*   执行 ISA 直通指令 (`hardware\isa\...`)。
*   操作 I/O 端口。
*   访问控制寄存器 (`CPU/Current\Control\CR3` 等)。

```aethelium
hardware {
    var cr0: UInt64 = CPU/Current\Control\CR0
    hardware\isa\cli()
    // ...
}
```

### 6.2 `silicon { ... }`
硅基语义块。用于微架构级别的调优和配置。
*   流水线控制。
*   缓存管理。
*   预取提示。

```aethelium
silicon {
    // 配置 MSR (Model Specific Register)
    using CPU/Current {
        MSR/EFER\Syscall/Enable = true
    }
    
    // 缓存行冲刷
    silicon\cache\flush(addr)
}
```

### 6.3 `metal { ... }`
裸金属逻辑块。允许直接的内存指针操作和不安全的类型转换（如 `as view<T>`）。

```aethelium
metal {
    let ptr = 0xB8000 as ptr<UInt16> // VGA 显存
    *ptr = 0x0F41  // 打印白色 'A'
}
```

---

## 7. 模块化、导入与二进制库

导入由编译器解析并真正编译进同一个编译单元，不再交给外部构建系统。

### 7.1 核心库模块

`CORE\` 只是前缀；其后的逻辑名由已安装的 `Library/Library.aecf` 的
`[Module]` 清单解析，目标块可以覆盖同名模块。整个过程不读取环境变量。

```ae
import CORE\String
import CORE\Memory
import CORE\Collections\Ring
```

```aecf
> [Module]
[String]: [Core/String.ae]
[Collections/Ring]: [Core/Collections/Ring.ae]

> [Target/Darwin]
[Module/IO/File]: [Darwin/Core/IO/File.ae]
```

### 7.2 外部包

项目 `config.aecf` 的 `[External]` 声明第三方库根：可以是目录，也可以是
git/HTTPS 地址；库根必须包含 `Package.aecf`，其中用自己的 `[Module]` 清单
声明可导入名。更深层级使用反斜杠，而不是点。

```aecf
> [External]
[mylib]: [https://github.com/example/mylib]
```

```ae
import mylib
import mylib\Math
```

### 7.3 二进制库与 `use`

`.aecb` 蓝图可在根级声明二进制库契约：

```aecb
> [Blueprint] : \vendor\foo
[Dylib/foo]: [/usr/local/lib/libfoo.dylib]
[Dll/winfoo]: [winfoo.dll]
[Static/blob]: [>:vendor-libblob.o]
[Export/foo/add]: [foo_add]
[Export/winfoo/messageBox]: [MessageBoxA]
[Export/blob/add]: [add]
[StaticOffset/blob/add]: [0x40]
```

项目在 `config.aecf` 中把名称绑定到蓝图：

```aecf
> [AECB]
[foo]: [>:vendor-foo.aecb]
```

源码声明调用 ABI 并绑定库：

```ae
use "foo"

@link(dylib: \foo, symbol: "foo_add")
extern func foo/add(a: Int32, b: Int32) : Int32
```

- `[Dylib]` 是 macOS/Mach-O 依赖；发射器写入真实 `LC_LOAD_DYLIB` 与
  chained fixups。
- `[Dll]` 是 Windows PE 依赖；发射器写入真实导入表并通过 IAT 调用。
- `[Static]` 是自包含 blob：编译器把它追加到 ActFlow，解析 `[Export]` 偏移
  （优先显式 `[StaticOffset]`，否则读工件的 ELF/PE/Mach-O 符号表），再修正
  调用。含未解析重定位的工件会被拒绝——静态 blob 不是链接器。
- `@link` 的 `static:` 选择静态契约，`dll:` 选择 Windows 加载名，`dylib:`
  选择 Darwin 库；含 `_` 的二进制符号要加引号：`symbol: "foo_add"`。

`[Strings]` 会在编译器符号/导入字符串之后追加所有已声明库名、路径和导出
符号。蓝图字段可使用表达式 `libraries\count`、
`library\<name>\kind|index`、`exports\count`、
`export\<library>/<name>\offset|index`。

### 7.4 移除与弃用

旧式相对导入（`import localmod`）已移除。`--lib` 仅作为旧项目的兼容路径：
有 `AELibraryPATH` 时读它，否则读已安装的 `Library`，并打印弃用警告。

## 8. 附录：常用运算符速查表

| 运算符 | 描述 | C 语言对应 | 备注 |
| :--- | :--- | :--- | :--- |
| `÷` | 除法 | `/` | **必须使用 `÷`，`/` 是标识符字符** |
| `\` | 成员访问 | `.` 或 `->` | 用于结构体成员、枚举值 |
| `as` | 类型转换 | `(Type)` | `val as UInt8` |
| `^` | 按位异或 | `^` | |
| `&`（中缀） | 按位与 | `&` | |
| `&`（前缀） | 取地址 | `&` | 对左值取地址：`&x`、`&p\字段`、`&p\字段[i]`；`p\字段` 是左值（见 §3.3.1） |
| `|` | 按位或 | `|` |
| `<<` | 左移 | `<<` | |
| `>>` | 右移 | `>>` | |

**跨行延续**（R-59）：任何二元运算符都可以停在行尾，或落在续行的行首 —— 两种写法等价，
换行只在运算符确实跟随其后时才被吞掉，否则仍是语句分隔符：

```
if a == 0 ||              if a == 0
   b == 0 {                   || b == 0 {
```

---

*有关各条指令对应的具体机器码生成规则，请参阅 `docs/硬件层手册_机器码对照版_2026-03-06.md`。*
