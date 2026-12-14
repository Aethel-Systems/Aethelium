# Aethelium

> **A Hardware & Kernel-First, Runtime-Less Systems Language Toolchain for Bare-metal & Native Windows.**

**Aethelium** is an independent, self-contained systems programming language toolchain. By abandoning the cumbersome traditional "compiler-assembler-linker" workflow, it not only focuses on providing extremely streamlined build solutions for **UEFI environments and bare-metal development**, but also fully supports building zero-runtime, zero-C-dependency, high-performance native applications (Win64 EXE) on **Windows platforms**.

---

Aethelium's multi-platform build capability can be freely emitted through the same compiler.

<p align="center">
  <img src="Assets/Aethelium-AethUI.png" alt="AethUI Gallery running as a native Win64 EXE: Direct2D/DirectWrite rendering, DWM Mica backdrop, 60 fps" width="600">
</p>

> **AethUI Gallery** — a showcase for **AethUI**, [AELibrary](https://github.com/Aethel-Systems/AELibrary)'s UI toolkit:
> written entirely in Aethelium and compiled per platform to a zero-CRT (zero C runtime) native binary —
> the Win64 EXE above (Direct2D/DirectWrite + DWM Mica), the same source on macOS as a native app
> (CoreAnimation/CoreText backend).
>
> - **Fully Aethelium**: toolkit, widgets and platform backends are pure `.ae` source — no C, no ObjC, no web view.
> - **Modern by construction**: the OS composites the window — Mica/acrylic materials, rounded corners and 60 fps vsync-locked paint lists; light/dark theming and IME included.
> - **Declarative and typed**: node tree with a one-pass flex layout; mouse, keyboard and IME arrive as typed event records and widgets emit typed actions; a bounded paint list fails closed instead of half-drawing a frame.
> - **A real widget set**: buttons, text fields, lists, menus, sliders, charts, dialogs, navigation and more.
> - **Reproducible**: build commands — aethelc 'examples/AethUIGallery.ae' /o:AethUIGallery.exe (Windows) or aethelc 'examples/AethUIGallery.ae' -o AethUIGallery.exe (macOS), with cross-compilation support.

---

## 🏗 Core Architecture

Aethelium employs a unique **"Weaver-Filler"** dual-engine architecture, achieving direct mapping from high-level semantics to low-level target platform binaries (PE32+/Mach-O/ROM/BIN):

*   **Binary Weaver (`.aecb`)**:
    Responsible for orchestrating the low-level binary physical layout described by an `.aecb` blueprint. In the late stages of compilation, the compiler weaves the structural skeleton of the target binary in memory exactly as the blueprint's target-format specification describes it (relocation tables, exception sections, etc.).
*   **Logic Filler (`.ae`)**:
    The compiler frontend performs semantic analysis, AST construction and strong type checking on Aethelium `.ae` syntax, and precisely fills the generated machine-code logic (ActFlow), global state data (MirrorState) and read-only constants (ConstantTruth) into the memory slots pre-allocated by the Binary Weaver.

### Directory Structure

```text
Aethelium/
├── setup.sh                # Portable setup (macOS/Linux): Library + Release binary
├── setup.bat               # Portable setup (Windows): Library + Release binary
├── Library/                # AELibrary checkout (created by setup, git-ignored)
├── Makefile                # Unified build orchestration system
├── README.md               # Project technical documentation (English)
├── README_CN.md            # Project technical documentation (Chinese)
└── core/                   # Core toolchain source code
    ├── toolsC/             # [Frontend] Compiler frontend and logic filler layer
    │   ├── include/        #   - Core headers (Binary format specs, AEFS protocol)
    │   ├── aetb/           #   - AETB target format generation engine
    │   ├── compiler/       #   - Lexical/syntax analysis and multi-platform code gen logic
    │   └── mkiso/aefs/     #   - Boot media and file system support
    └── toolsASM/           # [Backend] Binary Weaver and assembly emission layer
        ├── include/        #   - Assembly interface definitions
        └── src/            #   - Core instruction emission and layout implementation (NASM)
```

---

## 🧵 Hosted Targets and the Generic Weaver

*   **Native macOS arm64 executable (`--format macos`)** emits an `MH_EXECUTE`
    image, binds libSystem through dyld (chained fixups, GOT, stubs, `LC_MAIN`,
    in-process ad-hoc signature) and links the Darwin runtime wrappers by
    default.  No external linker or `codesign` is invoked.
*   **Generic `.aecb` weaver (`--aecb <blueprint>`)** describes segments,
    zones, fields, tables, seals and assertions in AECF/Aethelium syntax; the
    compiler emits any self-contained image directly.  `Library/Formats/
    elf-arm64.aecb` produces an ELF64/AArch64 executable that runs in an Apple
    container Ubuntu arm64 guest.
*   **ABI profiles (`Library/ABI/*.aecb`)** make the syscall instruction/register,
    number, dylib calls and entry/exit contract data: Darwin uses `x16` +
    libSystem, Linux uses `x8` + `svc`.
*   **Binary-library contracts**: `.aecb` `[Dylib]` / `[Dll]` / `[Static]` /
    `[Export]` declarations are consumed by source `use`.  macOS emits a real
    `LC_LOAD_DYLIB`; Windows emits a real PE import directory/IAT; static blobs
    are appended to ActFlow and their calls are patched.

```sh
# macOS arm64
./build/output/aethelc examples/MacOSRuntime.ae --format macos -o /tmp/macos-runtime
/tmp/macos-runtime

# ELF64/AArch64 from a blueprint
./build/output/aethelc examples/ELFHello.ae --aecb Library/Formats/elf-arm64.aecb -o /tmp/hello-elf
```

---

## 📦 Portable Setup and Imports

The source repository intentionally does not contain AELibrary.  Run the setup
script from the repository root:

```sh
# macOS / Linux
./setup.sh

# Windows
setup.bat
```

The script installs `AELibrary` at `<repo>/Library` (the fixed core-library
location), downloads the latest `aethelc` / `aethelc.exe` release into
`build/output/`, removes the macOS quarantine flag and ad-hoc signs the binary.
On Windows, if antivirus or Smart App Control blocks the binary, it explains
the two supported options (build from source with a C toolchain, or temporarily
disable both protections) and exits.

### Import syntax

```ae
import CORE\String              // core module from Library/Library.aecf [Module]
import CORE\Collections\Ring
import mylib                     // [External] package
import mylib\Math               // deeper levels use backslashes, never dots
```

* `CORE\` is only a prefix; `Library/Library.aecf` owns the logical-name map
  through `[Module]` and `[Target/<Target>]` overrides.
* Third-party packages are declared in the project `config.aecf` under
  `[External]`; the library root must contain `Package.aecf` with a `[Module]`
  map.
* Legacy relative imports are removed.  `--lib` remains only for compatibility
  and prints a deprecation warning.

```aecf
> [External]
[mylib]: [https://github.com/example/mylib]

> [AECB]
[system]: [Library/ABI/darwin-arm64.aecb]
```

```ae
use "system"
@link(dylib: \System, symbol: "write")
extern func Sys/Write(fd: Int32, buf: ptr<UInt8>, n: UInt64) : Int64
```

---

## 🛠 Build Workflow and Dependencies

## Windows users are recommended to download the compiler's .exe file directly via Release to avoid using a Posix simulation layer to build the source code.

> Building is optional: run `setup.sh` / `setup.bat` to install the official
> release binary and the core library directly.

### Environmental Dependencies

Building the Aethelium toolchain requires the following standard environment:

| Component | Requirement | Note |
| :--- | :--- | :--- |
| **Compiler** | Clang / GCC | Supports C11 standard, Clang recommended |
| **Assembler** | NASM 2.15+ | Used for backend binary orchestration |
| **Build System** | GNU Make 4.0+ | Automated build management |

*Source compilation supports architecture: Darwin (macOS) x86_64/arm64; Final output supports: macOS x86_64/arm64, Linux x86_64, and Windows x86_64*

### Compilation Commands

Execute in the repository root directory:

1.  **Environment Check**
    ```bash
    make check-platform
    ```

2.  **Build Core Compiler**
    ```bash
    make all
    ```
    *Note: This command will automatically compile `toolsC` and `toolsASM`, and link them into the final `aethelc` executable.*

3.  **Output Verification**
    After a successful build, the compiler binary will be located at:
    ```text
    build/output/aethelc
    ```

---

## ⚡ Core Technical Features

Aethelium designs two parallel compilation and execution mechanisms tailored for bare-metal boot and modern Windows system environments:

### 1. Bare-Metal & Firmware Features
*   **Runtime-less**: Aethelium does not rely on libc or any complex runtime environments; the generated binaries contain nothing redundant beyond hardware instructions.
*   **Direct UEFI Emission**: The compiler has built-in PE32+ format generation capabilities, eliminating the need for external linking tools like EDK II or massive frameworks. Standard `.efi` applications or drivers can be compiled and generated with a single command.
*   **Declarative Hardware Control**: Through semantics such as `@gate` and `@packed`, precise control over memory alignment, calling conventions, and register behavior is achieved at the high-level language layer.
*   **Physical ROM & Mode Switching**: Supports direct construction of burnable physical `.rom` images. Provides one-click Mode Jump functionality, allowing seamless migration between 16-bit Real Mode, 32-bit Protected Mode, and 64-bit Long Mode, with automatic generation and loading of internal GDT/IDT.
*   **Apple Silicon Support**: For Apple's custom chips, it supports emitting bare-metal Mach-O firmware in MH_PRELOAD format, automatically encapsulated into IM4P containers that support Secure Boot.

### 2. Windows Native Features
*   **Zero-CRT (Zero C Runtime Dependency)**: Breaks free from traditional C runtime library constraints. It does not reference any standard C initialization or memory management code, resulting in extremely fast application startup and no runtime library distribution burden.
*   **Direct NT Portal (Kernel System Call Mapping)**: Bypassing traditional Win32 API encapsulation, the Native Portal mechanism allows programs to directly bind and access native `ntdll.dll` system interfaces (e.g., `NtWriteFile`, `NtAllocateVirtualMemory`, `NtCreateThreadEx`) via the IAT (Import Address Table).
*   **Source-Weaved AELibrary**: Windows I/O operations (IOCP, Registry, Process/Thread) and graphical interfaces are inlined at compile-time using `.ae` source code provided by [AELibrary](https://github.com/Aethel-Systems/AELibrary). Combined with aggressive Dead Code Elimination (DCE), only the logic actually used is statically weaved into the final executable.
*   **Declarative Rendering Subsystem (Aura & Flux)**: AELibrary embeds a lightweight declarative interface system based on GDI. The window intercepts and takes over background drawing (`WM_CTLCOLORSTATIC`, `WM_PAINT`), allowing user interfaces to be rendered perfectly on DWM Mica (Liquid Glass) backgrounds without complex repaint logic.

---

## 📺 Running Showcase

### 1. Bare-Metal/UEFI Example
```aethelium
@entry
@gate(type: \efi)
func efi/main(image/handle: ptr<Void>, sys/table: ptr<EFI/SystemTable>) : UInt64 {
    // Hierarchical namespace: sys/cpu/id, efi/con_out...
    print("Hello, AethelOS World!")

    hardware {
        loop {
            hardware\isa\pause() // Directly call underlying CPU instructions
        }
    }
    return 0 
}
```

### 2. Windows Native Application Example
```aethelium
//Aethelium
@entry
func start() : UInt64 {
    print("Launching native Windows GUI tools...")
    
    // 1. Open a webpage directly using the default Windows browser!
    // Invoking the magic of ShellExecuteA in shell32.dll, the last parameter 1 means show window normally
    win { shell32/ShellExecuteA(0, "open", "https://github.com/Aethel-Systems", 0, 0, 1) }
    
    // 2. Start Windows Notepad directly!
    win { shell32/ShellExecuteA(0, "open", "notepad.exe", 0, 0, 1) }
    
    print("Launch commands sent successfully.")
    return 0
}

/* Python, which requires importing about 2200 lines of external dependencies to achieve a simple "start browser and notepad" operation, plus loading a massive interpreter.
import subprocess
import webbrowser
webbrowser.open("https://github.com")
subprocess.Popen("notepad.exe")
*/
```

![UEFIDemo](https://github.com/Aethel-Systems/AetheliumDemo/blob/main/UEFI/AERescue/assets/screenshot.png)

---

## 📂 User Manual

To get started quickly with different compilation targets, detailed technical documentation is included in the repository:

*   **Aethelium_Language_Reference.md**: Provides core explanations of Aethelium (.ae) syntax.
*   **Hardware_Layer_Manual_Machine_Code_Reference.md**: Provides a low-level guide for hardware passthrough and machine code generation.

---

## ⚠️ Supplementary Notes

*   **Target Output**: This toolchain supports Cross-Compilation. The generated executables can be **Aethelium Native** (.let / .aki / .srv / .hda), **Bare-metal BIN/ROM**, **Mach-O**, or **Windows x86_64 Native Applications**, or **any target binary (via `.aecb`)**, depending on command-line arguments.
*   **Rejecting POSIX Historical Baggage**: Aethelium will never self-host through traditional POSIX libraries. Its long-term goal is to rewrite its compiler natively in Aethelium within future, pure system architectures untainted by UNIX/POSIX.

---

## ❤️ Special Thanks

I would like to thank the following individuals for their support during the early stages of Aethelium:

- **[@gravermistakes](https://github.com/gravermistakes)** — Early star and follow

- **[@SherlockH0olms](https://github.com/SherlockH0olms)** — Early star and support

Although some time has passed since those stars were given, I still remember your support; it means a great deal to me as I continue development. Thank you very much! 🙏

If you have any feedback, suggestions, or wish to discuss topics related to systems programming, please feel free to open an issue or submit a PR.

---

## 📄 License

This project is licensed under the **GNU General Public License v3.0 (GPLv3)**.

**Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.**
