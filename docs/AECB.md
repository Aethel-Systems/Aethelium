# AECB — Aethelium Binary Blueprint

`.aecb` is the **weaver's source document**, just as `.ae` is the filler's
source.  It describes a complete image: segments, zones, numeric fields, byte
strings, seals and assertions.  It is not a linker script: it never resolves
external symbols, merges objects, or performs library search.  The compiler
still emits a final binary directly from source.

```sh
aethelc app.ae --aecb Library/Formats/elf-arm64.aecb -o build/app
```

The driver parses the blueprint **before** codegen so it can learn the ISA,
runtime and ABI profile; `aecb_emit()` runs after codegen with the filler's
ActFlow / MirrorState / ConstantTruth / PulseMemory buffers.

## Document shape

```text
// AECF surface: bracketed values, // comments, -to-/ path routing
> [Blueprint] : \linux/elf64
[Runtime]: [linux]
[Isa]:     [arm64]
[Bits]:    [64]
[Endian]:  [little]
[Output]:  [>:build-elf-hello]

> [Image] {
    [Base]:         [0x400000]
    [File/Align]:   [0x1000]
    [Memory/Align]: [0x1000]
    [Fill]:         [0x00]
}

> [Segment/text] {
    [File]:  [0x1000]
    [Vaddr]: [0x401000]
    [Align]: [0x1000]
    [Perm]:  [r-x]
    [Zone/act/flow]: [align=0x10]
}

> [Segment/data] {
    [Vaddr]: [0x600000]
    [Align]: [0x1000]
    [Perm]:  [rw-]
    [Zone/constant/truth]: [align=0x10]
    [Zone/mirror/state]:   [align=0x10]
    [Zone/pulse/memory]:   [bss, align=0x10]
}

[Bytes]: [0x00, 0x7F, "ELF", 2, 1, 1, 0, 0]
[Field]: [0x10, u16, 2]                 // e_type
[Field]: [0x12, u16, 183]               // e_machine
[Field]: [0x18, u64, genesis\address]   // e_entry

> [Seal] {
    [Kind]: [crc32]
    [At]:   [0x1C]
    [From]: [0x00]
    [To]:   [image\size]
}

> [Assert] {
    [Expr]:    [segment/text\size > 0]
    [Message]: ["text segment is empty"]
}
```

## Keys and values

- `[Output]`, `[Runtime]`, `[ABI]`, `[Isa]`, `[Bits]`, `[Endian]` are
  document-level.  `[ABI]` may name a profile; otherwise `Runtime` selects
  `linux-arm64.aecb` or `darwin-arm64.aecb`.
- `[Image]`: `Base`, `File/Align`, `Memory/Align`, `Fill`, `Size`.
- `[Segment/<name>]`: `File`, `Vaddr`, `Align`, `Perm`, plus `[Zone/<zone>]`.
  Absent `File` auto-aligns after the previous segment; absent `Vaddr`
  defaults to `image\base + file`.
- Zones map to filler buffers: `act/flow`, `constant/truth`,
  `mirror/state`, `pulse/memory` (BSS).  Attributes: `align=`, `file=`,
  `vaddr=`, `fill=`, `bss`.  Hosted runtime profiles own the syscall register:
  Linux AArch64 uses `x8` for the syscall number (`x16` is the Darwin
  convention).
- `[Field]: [offset, type, expression]`; type is `u8/u16/u32/u64` (also
  `i8..i64`, optional `be`/`le` suffix).  Inside a `[Row]` block the offset is
  relative to the row base.
- `[Table/<name>]`: `At`, `Stride`, `Align`, `Count`; contains `[Row]: [name]`
  blocks with `When`, `Size` and `[Field]` directives.  A fixed-stride row is
  placed at `At + index * Stride`; without `Stride` rows are laid out
  sequentially with `Align`.  A `[Table]` may be nested inside a `[Row]`; its
  `At` is then relative to that row's base.  `table/<name>\count|at|stride|align`
  and `row\index|offset|size` are available to expressions.
- `[Bytes]: [offset, 0x7F, "ELF", 2, ...]` (strings become UTF-8 bytes).
- `[Blob]: [offset, path]` embeds an external file verbatim (path resolved
  relative to the document; `>` routing applies).
- `[Include]: [path]` splices another document at the root (nesting limit 8;
  paths relative to the including file).
- `[Strings]`: `At`, `Align`; builds a NUL-separated string table from every
  compiler symbol name plus import symbol/dylib names.
- `[Symbols]` / `[Imports]`: `At`, `Stride`, `Align`, `[Field]`; rows are
  populated from **compiler facts**, never from AETB.  Expressions:
  `symbol\name/offset|address|size|kind|section|index`,
  `import\symbol/offset|dylib/offset|index`.
- `[Repeat]`: `At`, `Count`, `Stride`, `Align`, `When`, `[Field]`; emits
  `loop\index` / `loop\count` rows.  This is the general repeated-record
  primitive; `[Table]` remains the named-record form.
- `[BitField]: [byte_offset, bit(0..7), width(1..64), expression]` writes a
  little-endian bit field.
- `[Seal]` accepts `crc32` (4 bytes) and `sha256` (32 bytes).
- `use "artifact"` (legacy raw bytes) adds external bytes as a `use/<stem>`
  zone; the blueprint places it like any other zone.  New projects bind a name
  to a blueprint through the project `config.aecf` `[AECB]` table and use a
  binary-library declaration instead.
- Binary-library declarations at the document root:
  - `[Dylib/<name>]: [install path]` -- macOS/Mach-O runtime dependency.
  - `[Dll/<name>]: [loader name]` -- Windows PE runtime dependency.
  - `[Static/<name>]: [path]` -- self-contained blob appended to ActFlow.
  - `[Export/<library>/<aethelium-name>]: [binary symbol]` -- export mapping.
  - `[StaticOffset/<library>/<aethelium-name>]: [offset]` -- explicit static
    offset; when absent the compiler reads the artifact's ELF/PE/Mach-O symbol
    table.  Artifacts with unresolved relocations are refused (fail-closed);
    produce a flat/self-contained blob (for example, compile the object with
    unwind tables disabled) rather than a relocatable object with references.
  - `use "<name>"` in `.ae` resolves through `config.aecf` `[AECB]`; the
    `@link(dylib:/dll:/static: ...)` declaration names the binary symbol.
- `[Strings]` appends every declared library name/path and export symbol after
  the compiler symbol/import strings.  Expressions: `libraries\count`,
  `library\<name>\kind|index|path|name/offset`, `exports\count`,
  `export\<library>/<name>\offset|index|symbol`.  `path`/`symbol` are offsets
  inside `[Strings]` (0 when no `[Strings]` section exists).
- `[Seal]`: currently `crc32` over `[From, To)`, written at `At`.
- `[Assert]`: a non-zero expression must hold or the weave fails.

## Expressions

Aethelium lexical rules apply: `/` is part of identifiers, `\` accesses a
member, division is `÷` (UTF-8 `C3 B7`).  Supported names:

```text
image\base  image\size  image\end  image\file/align  image\memory/align
segment/<name>\file|vaddr|size|memory/size|end|align
zone/<name>\file|vaddr|size|end|align
genesis\offset  genesis\address  build\epoch  build\version
true false
```

Functions: `align(x,n)`, `divup(x,n)`, `min`, `max`, `abs`, `len`.
Operators: `+ - * ÷ % & | ^ << >> == != < <= > >= && || ! ~`.  Integer
arithmetic is checked for division/modulo by zero; align boundaries must be
powers of two.

AArch64 references to ConstantTruth/PulseMemory use **ADRP+ADD**, so a
blueprint may place data anywhere in ±4 GiB of the code.  (The macOS emitter,
which previously used ADR, shares the same ADRP+ADD fixups.)

## Current slice

Implemented and tested: Blueprint/Image/Segment/Zone/Field/Bytes/Seal/Assert,
absolute and auto placement, BSS, CRC32, boundary checks, atomic output,
AECF `[Weave]/[Blueprint]`, and the `Library/Formats/elf-arm64.aecb`
ELF64/AArch64 ET_EXEC acceptance case.  `tests/aecb/run_aecb_tests.sh`
compiles that blueprint, verifies the ELF headers, and runs the image in an
Apple `container` Ubuntu arm64 guest (`hello elf`, exit 0).

Implemented in the table slice: fixed-stride and sequential `[Table]` rows,
conditional `When`, explicit `Size`, and row/table expression names.

Implemented in the industrial slice: compiler-fed `[Symbols]/[Strings]/[Imports]`
tables, `[Repeat]` loops, `[BitField]`, SHA-256 seals, `use` artifacts, and
the AECB gate (including container execution).  `AELibrary` now owns the
runtime/ABI/format files; the compiler resolves them through `Library.aecf`.

Validation is fail-closed: duplicate segment/zone/table names, overlapping
zones/segments in file or memory space, out-of-image fields, invalid seal
ranges and alignment violations are refused.

Binary-library contracts are implemented for `--format macos` (real
`LC_LOAD_DYLIB` + chained fixups), `--format exe` (real PE import directory +
IAT), and static blobs on every code target that keeps ActFlow (append + call
patch).  The generic `--aecb` image exposes the `[Dylib]/[Dll]/[Static]/[Export]`
facts for blueprint-authored tables/strings; a blueprint still authors any
dynamic-loader section bytes itself.  A static blob is not a linker: unresolved
relocations are refused.
