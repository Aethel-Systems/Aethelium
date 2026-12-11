# macOS arm64 target (`--format macos`)

Aethelium can emit a **native, dynamically linked macOS arm64 executable**
directly from `.ae` source.  There is no external linker, assembler, or
`codesign` invocation in the pipeline.

```sh
aethelc examples/MacOSRuntime.ae --format macos -o /tmp/macos-runtime
/tmp/macos-runtime
```

## What the emitter produces

The native Mach-O weaver (`core/weaver/src/macho_exec.c`) writes a complete
`MH_EXECUTE` image:

| Part | Contents |
| :--- | :--- |
| `__PAGEZERO` | 4 GiB guard region |
| `__TEXT` | Mach-O header, load commands, `__text` (ActFlow), `__stubs` |
| `__DATA_CONST` | `__got` (non-lazy import pointers), `SG_READ_ONLY` |
| `__DATA` | `__const` (ConstantTruth), `__data` (MirrorState), `__bss` (PulseMemory) |
| `__LINKEDIT` | chained fixups, symtab/strtab, indirect symbols, ad-hoc signature |

Load commands: `LC_SEGMENT_64`, `LC_DYLD_CHAINED_FIXUPS`, `LC_SYMTAB`,
`LC_DYSYMTAB`, `LC_LOAD_DYLINKER`, `LC_UUID`, `LC_BUILD_VERSION`, `LC_MAIN`,
`LC_LOAD_DYLIB`, `LC_CODE_SIGNATURE`.  The header carries
`MH_NOUNDEFS|MH_DYLDLINK|MH_TWOLEVEL|MH_PIE`; XNU refuses a non-PIE dyld image
on arm64.

## Runtime contract

The compiler runtime (entry stub, `print`, process exit) is **data**, not C:
`Library/ABI/darwin-arm64.aecb` declares the `[ABI]` services.

```text
[Runtime/Entry]: [call]
[Runtime/Write]: [call, dylib=System, symbol=write, fd=1]
[Runtime/Exit]:  [call, dylib=System, symbol=exit]
```

`codegen` appends a small AArch64 entry stub that calls the user `@entry`
function and forwards its return value to `exit(2)`.  `print()` becomes a
`write(1, buf, len)` call through the same import machinery.

`Library/Darwin/Platform/darwin.ae` is prepended for `--format macos`.  It provides the
Aethelium-visible wrappers `Runtime/Open`, `Runtime/Read`, `Runtime/Write`,
`Runtime/Close`, `Runtime/Seek`, `Runtime/Alloc`, `Runtime/Free`, `Runtime/Map`,
`Runtime/Unmap`, `Runtime/Exit` and the usual open/mmap constants.

## Host call declaration

Any host symbol is declared with `@link`; the Aethelium name is separate from
the C symbol:

```ae
@link(dylib: \System, symbol: \malloc)
extern func Mem/Alloc(size: UInt64) : ptr<UInt8>
```

A non-libSystem dylib is bound by an AECB `[Dylib/<name>]` declaration and a
project `config.aecf` `[AECB]` entry, then imported with `use`:

```aecb
> [Blueprint] : \vendor\foo
[Dylib/foo]: [/usr/local/lib/libfoo.dylib]
[Export/foo/add]: [foo_add]
```

```aecf
> [AECB]
[foo]: [>:vendor-foo.aecb]
```

```ae
use "foo"
@link(dylib: \foo, symbol: "foo_add")
extern func foo/add(a: Int32, b: Int32) : Int32
```

The weaver writes `LC_LOAD_DYLIB` for the declared path (not only
`/usr/lib/libSystem.B.dylib`) and resolves the call through its chained-fixup
stub/GOT.  Binary symbols containing `_` are quoted.

The weaver collects the called externs, emits one 12-byte AArch64 stub and one
GOT entry per unique `(dylib, symbol)`, writes a `dyld_chained_import` entry,
and patches every `BL` to the stub.  dyld resolves the symbol from libSystem at
load time.  Uncalled declarations produce no import.

## Zone relocation

Codegen emits ActFlow → ConstantTruth/PulseMemory references as PC-relative
`ADR`/`RIP-relative` placeholders against its default contiguous layout.  The
weaver chooses the final segment addresses, then calls
`codegen_relocate_zones()` before writing the image.  This is what lets
`__DATA_CONST`/`__DATA`/`__LINKEDIT` gaps exist without silently breaking global
reads and `print()` string addresses.

## Verification

`tests/macos/run_macos_tests.sh` (part of `make test` on Darwin/arm64):

- compiles `hello.ae`, runs it, and checks `MH_DYLDLINK`, `MH_PIE`, and the
  embedded ad-hoc signature;
- compiles `examples/MacOSRuntime.ae` and checks libSystem imports
  `_malloc`, `_free`, `_open`, `_read`, `_write`, `_close`;
- checks that the `@entry` return value becomes the process exit status;
- checks that a unit without `@entry` is refused without leaving an artifact.

## Current limits

- arm64 only; `--isa x86_64` is refused.  (The prototype for x86_64 static
  `LC_UNIXTHREAD` images is known to work, but is deliberately deferred.)
- `print()` supports string literals/arguments; runtime integer formatting on
  the Darwin ABI is not wired yet.
- No `argv`/`envp` bridge, threads, signals, or `dlopen`; those are runtime
  library work, not layout work.
- The ad-hoc signature is self-signed (`CS_LINKER_SIGNED`); it is not a
  Developer ID signature and does not provide notarization.
