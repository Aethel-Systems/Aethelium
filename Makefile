# Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program. If not, see <https://www.gnu.org/licenses/>.

# ============================================================================
# Aethelium Core Build System
# Migrated from AethelOS core bootstrap compiler chain
# ============================================================================

.PHONY: all build-dirs compilerCore check-platform clean distclean help status FORCE \
        test test-compiler test-isa test-e0 test-layout test-mutation test-macos test-aecb test-core \
        test-import test-dynamic test-setup test-windows tools aefstool aefstool-test

ifeq ($(OS),Windows_NT)
export UNAME_S := Windows_NT
export UNAME_M := $(PROCESSOR_ARCHITECTURE)
else
export UNAME_S := $(shell uname -s 2>/dev/null)
export UNAME_M := $(shell uname -m 2>/dev/null)
endif
export ROOT := $(CURDIR)
export BUILD_DIR := $(ROOT)/build
export OUTPUT_DIR := $(BUILD_DIR)/output

# Core layout (refactored)
export CORE_DIR := $(ROOT)/core
export TOOLS_C_DIR := $(CORE_DIR)/toolsC
export WEAVER_DIR := $(ROOT)/core/weaver
export TOOLS_C_INCLUDE := $(TOOLS_C_DIR)/include
export TOOLS_ASM_DIR := $(CORE_DIR)/toolsASM
export TOOLS_ASM_INCLUDE := $(TOOLS_ASM_DIR)/include
export TOOLS_ASM_SRC := $(TOOLS_ASM_DIR)/src

MINGW_X64_GCC := $(shell command -v x86_64-w64-mingw32-gcc 2>/dev/null)
os ?= native
ifeq ($(os),win)
TARGET_OS := windows
else
TARGET_OS := native
endif

# Toolchain common flags
export NATIVE_LDFLAGS :=
export NATIVE_LDLIBS :=

# Header dependency tracking for the C objects (see the `-include` lines at the
# bottom of the object rules).  `-MP` also emits phony targets so a deleted header
# does not break the next build.
DEPFLAGS := -MMD -MP

# Toolchain
ifeq ($(UNAME_S),Darwin)
ifeq ($(TARGET_OS),windows)
ifeq ($(MINGW_X64_GCC),)
$(error TARGET_OS=windows requires x86_64-w64-mingw32-gcc in PATH)
endif
export PLATFORM := windowsX64
export NATIVE_CC ?= x86_64-w64-mingw32-gcc
export NATIVE_CFLAGS := -Wall -Wextra -O2 -g -DWIN32_LEAN_AND_MEAN
export NATIVE_LDLIBS += -lkernel32
else
export PLATFORM := darwinX64
export NATIVE_CC ?= clang
export NATIVE_CFLAGS := -Wall -Wextra -O2 -g -arch x86_64
endif
else ifeq ($(UNAME_S),Linux)
export PLATFORM := linuxX64
export NATIVE_CC ?= clang
export NATIVE_CFLAGS := -Wall -Wextra -O2 -g
else ifeq ($(UNAME_S),Windows_NT)
export NATIVE_CC ?= clang
export NATIVE_CFLAGS := -Wall -Wextra -O2 -g -DWIN32_LEAN_AND_MEAN
export NATIVE_LDLIBS += -lkernel32
ifneq (,$(filter ARM64 AARCH64 arm64 aarch64,$(UNAME_M)))
export PLATFORM := windowsARM64
export NATIVE_CFLAGS += --target=x86_64-w64-mingw32
export NATIVE_LDFLAGS += --target=x86_64-w64-mingw32
else
export PLATFORM := windowsX64
endif
else ifneq (,$(findstring MINGW,$(UNAME_S)))
export NATIVE_CC ?= clang
export NATIVE_CFLAGS := -Wall -Wextra -O2 -g -DWIN32_LEAN_AND_MEAN
export NATIVE_LDLIBS += -lkernel32
ifneq (,$(filter arm64 aarch64,$(UNAME_M)))
export PLATFORM := windowsARM64
export NATIVE_CFLAGS += --target=x86_64-w64-mingw32
export NATIVE_LDFLAGS += --target=x86_64-w64-mingw32
else
export PLATFORM := windowsX64
endif
else ifneq (,$(findstring MSYS,$(UNAME_S)))
export NATIVE_CC ?= clang
export NATIVE_CFLAGS := -Wall -Wextra -O2 -g -DWIN32_LEAN_AND_MEAN
export NATIVE_LDLIBS += -lkernel32
ifneq (,$(filter arm64 aarch64,$(UNAME_M)))
export PLATFORM := windowsARM64
export NATIVE_CFLAGS += --target=x86_64-w64-mingw32
export NATIVE_LDFLAGS += --target=x86_64-w64-mingw32
else
export PLATFORM := windowsX64
endif
else ifneq (,$(findstring CYGWIN,$(UNAME_S)))
export NATIVE_CC ?= clang
export NATIVE_CFLAGS := -Wall -Wextra -O2 -g -DWIN32_LEAN_AND_MEAN
export NATIVE_LDLIBS += -lkernel32
ifneq (,$(filter arm64 aarch64,$(UNAME_M)))
export PLATFORM := windowsARM64
export NATIVE_CFLAGS += --target=x86_64-w64-mingw32
export NATIVE_LDFLAGS += --target=x86_64-w64-mingw32
else
export PLATFORM := windowsX64
endif
else
$(error Unsupported platform: $(UNAME_S))
endif

ifneq (,$(filter windowsX64 windowsARM64,$(PLATFORM)))
NASM_FORMAT := win64
else ifeq ($(UNAME_S),Darwin)
NASM_FORMAT := macho64
else
NASM_FORMAT := elf64
endif
ifeq ($(NASM_FORMAT),win64)
NASM_FLAGS := -f $(NASM_FORMAT) -g -F cv8
else
NASM_FLAGS := -f $(NASM_FORMAT) -g -F dwarf
endif
NASM_INCLUDE := -I$(TOOLS_ASM_INCLUDE)/

# Output binary
ifeq ($(NASM_FORMAT),win64)
EXE_EXT := .exe
OBJ_EXT := .obj
else
EXE_EXT :=
OBJ_EXT := .o
endif
export COMPILER_CORE := $(OUTPUT_DIR)/aethelc$(EXE_EXT)

# toolsC/aetb
AETB_GEN_SRC := $(TOOLS_C_DIR)/aetb/src/aetb_gen.c
AETB_GEN_OBJ := $(patsubst $(ROOT)/%.c,$(OUTPUT_DIR)/%$(OBJ_EXT),$(AETB_GEN_SRC))

# toolsASM
TOOLS_ASM_MAIN := $(TOOLS_ASM_SRC)/main.asm
TOOLS_ASM_EMIT := $(TOOLS_ASM_SRC)/core/binary_emit.asm
TOOLS_ASM_WEAVER := $(TOOLS_ASM_SRC)/core/binary_weaver.asm
TOOLS_ASM_SYSCALL_MACOS := $(TOOLS_ASM_SRC)/core/syscall_macos.asm
TOOLS_ASM_OS_WINDOWS := $(TOOLS_ASM_SRC)/core/os_windows.asm
ifeq ($(NASM_FORMAT),win64)
TOOLS_ASM_OS_SRC := $(TOOLS_ASM_OS_WINDOWS)
else
TOOLS_ASM_OS_SRC := $(TOOLS_ASM_SYSCALL_MACOS)
endif
TOOLS_ASM_SRCS := $(TOOLS_ASM_MAIN) $(TOOLS_ASM_EMIT) $(TOOLS_ASM_WEAVER) $(TOOLS_ASM_OS_SRC)
TOOLS_ASM_OBJS := $(patsubst $(ROOT)/%.asm,$(OUTPUT_DIR)/%$(OBJ_EXT),$(TOOLS_ASM_SRCS))

# toolsC/compiler sources
COMPILER_C_SRC_DIR := $(TOOLS_C_DIR)/compiler/src
COMPILER_C_MAIN_DIR := $(COMPILER_C_SRC_DIR)/main
COMPILER_C_FRONTEND_DIR := $(COMPILER_C_SRC_DIR)/frontend
COMPILER_C_LEXER_DIR := $(COMPILER_C_FRONTEND_DIR)/lexer
COMPILER_C_PARSER_DIR := $(COMPILER_C_FRONTEND_DIR)/parser
COMPILER_C_SYNTAX_DIR := $(COMPILER_C_FRONTEND_DIR)/syntax
COMPILER_C_MIDDLEEND_DIR := $(COMPILER_C_SRC_DIR)/middleend
COMPILER_C_CODEGEN_DIR := $(COMPILER_C_MIDDLEEND_DIR)/codegen
COMPILER_C_LINKER_DIR := $(COMPILER_C_SRC_DIR)/linker
COMPILER_C_FORMATS_DIR := $(COMPILER_C_SRC_DIR)/formats

COMPILER_C_MAIN := $(COMPILER_C_MAIN_DIR)/aethelc_main.c
COMPILER_C_LEXER := $(COMPILER_C_LEXER_DIR)/aec_lexer.c
COMPILER_C_UNIX_STRIKE := $(COMPILER_C_LEXER_DIR)/unix_strike.c
COMPILER_C_STRING_TABLE := $(COMPILER_C_PARSER_DIR)/ast_string_table.c
COMPILER_C_STRING_TABLE_INTEGRATION := $(COMPILER_C_PARSER_DIR)/ast_string_table_integration.c
COMPILER_C_PARSER := $(COMPILER_C_PARSER_DIR)/aec_parser.c
COMPILER_C_PREPROCESS := $(COMPILER_C_FRONTEND_DIR)/preprocessor.c
COMPILER_C_SEMANTIC := $(COMPILER_C_FRONTEND_DIR)/semantic_checker.c
COMPILER_C_SILICON_SEM := $(COMPILER_C_FRONTEND_DIR)/silicon_semantics.c
COMPILER_C_IMPORT_RESOLVER := $(COMPILER_C_FRONTEND_DIR)/import_resolver.c
COMPILER_C_AECF_PARSER := $(COMPILER_C_FRONTEND_DIR)/aecf_parser.c
COMPILER_C_ARTIFACT_SYMBOLS := $(COMPILER_C_FRONTEND_DIR)/artifact_symbols.c
# E-0.2/E-0.3: the generated ICC/EightCC + ABI constant table (single source:
# eightcc/eightcc.tsv + eightcc/icc_status.tsv; regenerate with
# `tools/gen_abi_table.py --write`; `tools/gen_abi_table.py --check` is a gate).
COMPILER_C_ABI_TABLE := $(COMPILER_C_FRONTEND_DIR)/abi_table.c
COMPILER_C_HARDWARE_LAYER := $(COMPILER_C_FRONTEND_DIR)/hardware_layer.c
COMPILER_C_HARDWARE_GATES := $(COMPILER_C_FRONTEND_DIR)/hardware_gates.c
COMPILER_C_CODEGEN := $(COMPILER_C_CODEGEN_DIR)/aec_codegen.c
COMPILER_C_BINARY_FMT := $(COMPILER_C_CODEGEN_DIR)/binary_format.c
COMPILER_C_SILICON_CODEGEN := $(COMPILER_C_MIDDLEEND_DIR)/silicon_semantics_codegen.c
COMPILER_C_ZERO_COPY_VIEW := $(COMPILER_C_MIDDLEEND_DIR)/zero_copy_view.c
COMPILER_C_BUILTIN_PRINT := $(COMPILER_C_MIDDLEEND_DIR)/builtin_print.c
COMPILER_C_HARDWARE_CODEGEN := $(COMPILER_C_MIDDLEEND_DIR)/hardware_codegen.c
COMPILER_C_X86_ENCODER := $(COMPILER_C_MIDDLEEND_DIR)/x86_encoder.c
COMPILER_C_AARCH64_ENCODER := $(COMPILER_C_MIDDLEEND_DIR)/aarch64_encoder.c
COMPILER_C_AEFS := $(TOOLS_C_DIR)/mkiso/aefs/aefs.c
COMPILER_C_ADL_DISK := $(TOOLS_C_DIR)/mkiso/aefs/adl_disk.c
COMPILER_C_FORMAT_COMMON := $(COMPILER_C_FORMATS_DIR)/common/format_common.c
COMPILER_C_FORMAT_AKI := $(COMPILER_C_FORMATS_DIR)/aki/aki_gen.c
COMPILER_C_FORMAT_HDA := $(COMPILER_C_FORMATS_DIR)/hda/hda_gen.c
COMPILER_C_FORMAT_SRV := $(COMPILER_C_FORMATS_DIR)/srv/srv_gen.c
COMPILER_C_FORMAT_AX := $(COMPILER_C_FORMATS_DIR)/ax/ax_gen.c
COMPILER_C_FORMAT_PE := $(COMPILER_C_FORMATS_DIR)/efi/pe_gen.c
COMPILER_C_FORMAT_PE_INDUSTRIAL := $(COMPILER_C_FORMATS_DIR)/efi/pe_industrial.c
COMPILER_C_FORMAT_LET := $(COMPILER_C_FORMATS_DIR)/let/let_gen.c
COMPILER_C_FORMAT_LET_WEAVER := $(COMPILER_C_FORMATS_DIR)/let/let_weaver_bridge.c
COMPILER_C_FORMAT_EXE_WEAVER := $(COMPILER_C_FORMATS_DIR)/exe/exe_binary_weaver_impl.c
COMPILER_C_FORMAT_EXE_CODEGEN := $(COMPILER_C_FORMATS_DIR)/exe/exe_codegen_win64_impl.c
COMPILER_C_FORMAT_EXE_PORTAL := $(COMPILER_C_FORMATS_DIR)/exe/portal/exe_native_portal_impl.c
COMPILER_C_FORMAT_EXE_GUI := $(COMPILER_C_FORMATS_DIR)/exe/gui/exe_gui_subsystem_impl.c
COMPILER_C_FORMAT_WSYS := $(COMPILER_C_FORMATS_DIR)/wsys/wsys_gen.c
COMPILER_C_FORMAT_ROM := $(COMPILER_C_FORMATS_DIR)/rom/rom_gen.c
COMPILER_C_FORMAT_MACHO := $(COMPILER_C_FORMATS_DIR)/macho/macho_weaver.c
COMPILER_C_FORMAT_DER := $(COMPILER_C_FORMATS_DIR)/im4p/der_encoder.c
COMPILER_C_FORMAT_IM4P := $(COMPILER_C_FORMATS_DIR)/im4p/im4p_generator.c

COMPILER_C_WEAVER_SRCS := $(WEAVER_DIR)/src/abi_profile.c $(WEAVER_DIR)/src/sha256.c $(WEAVER_DIR)/src/macho_signature.c $(WEAVER_DIR)/src/macho_exec.c $(WEAVER_DIR)/src/aecb.c
COMPILER_C_SRCS := $(COMPILER_C_MAIN) $(COMPILER_C_AETHELC) \
	$(COMPILER_C_LEXER) $(COMPILER_C_UNIX_STRIKE) $(COMPILER_C_STRING_TABLE) $(COMPILER_C_STRING_TABLE_INTEGRATION) \
	$(COMPILER_C_PREPROCESS) $(COMPILER_C_SEMANTIC) $(COMPILER_C_PARSER) $(COMPILER_C_SILICON_SEM) $(COMPILER_C_IMPORT_RESOLVER) $(COMPILER_C_AECF_PARSER) $(COMPILER_C_ARTIFACT_SYMBOLS) \
	$(COMPILER_C_ABI_TABLE) \
	$(COMPILER_C_HARDWARE_LAYER) $(COMPILER_C_HARDWARE_GATES) \
	$(COMPILER_C_CODEGEN) $(COMPILER_C_BINARY_FMT) $(COMPILER_C_SILICON_CODEGEN) $(COMPILER_C_ZERO_COPY_VIEW) $(COMPILER_C_BUILTIN_PRINT) \
	$(COMPILER_C_HARDWARE_CODEGEN) $(COMPILER_C_X86_ENCODER) $(COMPILER_C_AARCH64_ENCODER) \
	$(COMPILER_C_AEFS) $(COMPILER_C_ADL_DISK) \
	$(COMPILER_C_FORMAT_COMMON) $(COMPILER_C_FORMAT_AKI) $(COMPILER_C_FORMAT_HDA) \
	$(COMPILER_C_FORMAT_SRV) $(COMPILER_C_FORMAT_AX) \
	$(COMPILER_C_FORMAT_PE) $(COMPILER_C_FORMAT_PE_INDUSTRIAL) $(COMPILER_C_FORMAT_LET) $(COMPILER_C_FORMAT_LET_WEAVER) \
	$(COMPILER_C_FORMAT_EXE_WEAVER) $(COMPILER_C_FORMAT_EXE_CODEGEN) $(COMPILER_C_FORMAT_EXE_PORTAL) $(COMPILER_C_FORMAT_EXE_GUI) \
	$(COMPILER_C_FORMAT_ROM) $(COMPILER_C_FORMAT_WSYS) $(COMPILER_C_FORMAT_MACHO) $(COMPILER_C_FORMAT_DER) $(COMPILER_C_FORMAT_IM4P) \
	$(COMPILER_C_WEAVER_SRCS)

COMPILER_C_OBJS := $(patsubst $(ROOT)/%.c,$(OUTPUT_DIR)/%$(OBJ_EXT),$(COMPILER_C_SRCS))

# `all` 同时构建编译器与 C 工具链（aefstool）。两者互不依赖，
# 单独构建仍可用 `make compilerCore` / `make aefstool`。
all: compilerCore aefstool

build-dirs:
	@mkdir -p $(OUTPUT_DIR)

FORCE:

check-platform:
	@echo "OS: $(UNAME_S)"
	@echo "Build selector (os): $(os)"
	@echo "Platform: $(PLATFORM)"
	@echo "Native CC: $(NATIVE_CC)"
	@echo "Native CFLAGS: $(NATIVE_CFLAGS)"
	@echo "Native LDFLAGS: $(NATIVE_LDFLAGS)"
	@echo "Native LDLIBS: $(NATIVE_LDLIBS)"
	@echo "NASM format: $(NASM_FORMAT)"

compilerCore: $(COMPILER_CORE)
	@echo "================================================================================"
	@echo "✓ Core Compiler Complete: Bootstrap C compiler ready"
	@echo "  Binary: $(COMPILER_CORE)"
	@echo "================================================================================"

# `FORCE` makes the link run on every `make`: GNU make 3.81 (macOS) compares
# mtimes at 1-second granularity, so an object rebuilt in the same second as the
# previous link would leave the OLD binary in place -- a silently stale compiler.
# Relinking costs about a second; a stale compiler costs a wrong artifact.
$(COMPILER_CORE): $(COMPILER_C_OBJS) $(AETB_GEN_OBJ) $(TOOLS_ASM_OBJS) FORCE | build-dirs
	@echo "================================================================================"
	@echo "Linking Core Compiler (native C bootstrap compiler + assembly layer)"
	@echo "  C Objects: $(words $(COMPILER_C_OBJS)) files"
	@echo "  Assembly Objects: $(words $(TOOLS_ASM_OBJS)) files"
	@echo "  Output: $(COMPILER_CORE)"
	@echo "================================================================================"
	$(NATIVE_CC) $(NATIVE_CFLAGS) $(NATIVE_LDFLAGS) -o $@ $(COMPILER_C_OBJS) $(AETB_GEN_OBJ) $(TOOLS_ASM_OBJS) $(NATIVE_LDLIBS)
	@echo "✓ Core Compiler linked successfully: $@"

$(OUTPUT_DIR)/core/toolsC/compiler/%$(OBJ_EXT): $(ROOT)/core/toolsC/compiler/%.c
	@mkdir -p $(dir $@)
	@echo "  [CC] Compiling: $(notdir $<)"
	$(NATIVE_CC) -c $(NATIVE_CFLAGS) $(DEPFLAGS) \
		-I$(TOOLS_C_INCLUDE) \
		-I$(TOOLS_ASM_INCLUDE) \
		-I$(COMPILER_C_FRONTEND_DIR) \
		-I$(COMPILER_C_LEXER_DIR) \
		-I$(COMPILER_C_PARSER_DIR) \
		-I$(COMPILER_C_SYNTAX_DIR) \
		-I$(COMPILER_C_MIDDLEEND_DIR) \
		-I$(COMPILER_C_CODEGEN_DIR) \
		-I$(COMPILER_C_LINKER_DIR) \
		-I$(COMPILER_C_MAIN_DIR) \
		-I$(COMPILER_C_FORMATS_DIR) \
		-I$(COMPILER_C_FORMATS_DIR)/common \
		-I$(COMPILER_C_FORMATS_DIR)/aki \
		-I$(COMPILER_C_FORMATS_DIR)/hda \
		-I$(COMPILER_C_FORMATS_DIR)/srv \
		-I$(COMPILER_C_FORMATS_DIR)/ax \
		-I$(COMPILER_C_FORMATS_DIR)/efi \
		-I$(COMPILER_C_FORMATS_DIR)/exe \
		-I$(COMPILER_C_FORMATS_DIR)/exe/codegen \
		-I$(COMPILER_C_FORMATS_DIR)/exe/portal \
		-I$(COMPILER_C_FORMATS_DIR)/exe/gui \
		-I$(COMPILER_C_FORMATS_DIR)/let \
		-I$(COMPILER_C_FORMATS_DIR)/wsys \
		-I$(COMPILER_C_FORMATS_DIR)/rom \
		-I$(COMPILER_C_FORMATS_DIR)/macho \
		-I$(COMPILER_C_FORMATS_DIR)/im4p \
		-I$(WEAVER_DIR)/include \
		-I$(TOOLS_C_DIR)/aetb/src \
		$< -o $@

$(OUTPUT_DIR)/core/toolsC/aetb/%$(OBJ_EXT): $(ROOT)/core/toolsC/aetb/%.c
	@echo "[CC] Compiling AETB Generator: $<"
	@mkdir -p $(@D)
	$(NATIVE_CC) -c $(NATIVE_CFLAGS) $(DEPFLAGS) \
		-I$(TOOLS_C_INCLUDE) \
		-I$(TOOLS_C_DIR)/aetb/src \
		-I$(COMPILER_C_FORMATS_DIR) \
		$< -o $@

$(OUTPUT_DIR)/core/weaver/%$(OBJ_EXT): $(ROOT)/core/weaver/%.c
	@mkdir -p $(dir $@)
	@echo "  [CC] Compiling weaver: $(notdir $<)"
	$(NATIVE_CC) -c $(NATIVE_CFLAGS) $(DEPFLAGS) \
		-I$(WEAVER_DIR)/include \
		-I$(TOOLS_C_INCLUDE) \
		-I$(COMPILER_C_FRONTEND_DIR) \
		-I$(COMPILER_C_LEXER_DIR) \
		-I$(COMPILER_C_PARSER_DIR) \
		-I$(COMPILER_C_MIDDLEEND_DIR) \
		-I$(COMPILER_C_CODEGEN_DIR) \
		-I$(COMPILER_C_FORMATS_DIR) \
		$< -o $@

$(OUTPUT_DIR)/core/toolsC/mkiso/%$(OBJ_EXT): $(ROOT)/core/toolsC/mkiso/%.c
	@mkdir -p $(dir $@)
	@echo "  [CC] Compiling mkiso source: $(notdir $<)"
	$(NATIVE_CC) -c $(NATIVE_CFLAGS) $(DEPFLAGS) -I$(TOOLS_C_INCLUDE) $< -o $@

# The assembly view of the C layout headers.  `binary_weaver.asm` `%include`s it
# and bakes those offsets into every AKI it weaves, so it must be RE-BAKED when a
# layout header changes -- exactly the "input changed but the target was not
# regenerated" family (the gate `layout-inc-fresh` would catch the staleness, but
# `make all` alone would happily weave the old offsets).
AETHEL_LAYOUT_INC := $(ROOT)/core/toolsASM/include/aethel_layout.inc
LAYOUT_HEADERS := $(wildcard $(COMPILER_C_FORMATS_DIR)/aetb_layout.h) \
                  $(wildcard $(COMPILER_C_FORMATS_DIR)/aki_layout.h) \
                  $(wildcard $(COMPILER_C_FORMATS_DIR)/hda_layout.h) \
                  $(wildcard $(COMPILER_C_FORMATS_DIR)/srv_layout.h)

# Same family as the layout view below: `abi_table.c` / `abi_table.h` and
# `core/abi/AethelABI.ae` are GENERATED from `eightcc/*.tsv`.  `make test`'s
# `gen_abi_table --check` gate catches a stale artifact, but a plain `make all`
# would quietly compile the old tables -- "the input changed and the target was
# not re-baked".  The recipe rewrites all three outputs and is idempotent.
ABI_TABLE_SOURCES := $(wildcard $(ROOT)/eightcc/*.tsv) $(ROOT)/tools/gen_abi_table.py

$(COMPILER_C_ABI_TABLE): $(ABI_TABLE_SOURCES)
	@echo "  [GEN] Regenerating the ABI artifacts from eightcc/*.tsv"
	@$(PYTHON) tools/gen_abi_table.py --root $(ROOT) --write

$(AETHEL_LAYOUT_INC): $(LAYOUT_HEADERS) tools/gen_layout_inc.py
	@echo "  [GEN] Regenerating $(notdir $@) from the layout headers"
	@$(PYTHON) tools/gen_layout_inc.py --root $(ROOT) --write

$(OUTPUT_DIR)/core/toolsASM/%$(OBJ_EXT): $(ROOT)/core/toolsASM/%.asm $(AETHEL_LAYOUT_INC)
	@mkdir -p $(dir $@)
	@echo "  [NASM] Assembling: $(notdir $<)"
	nasm $(NASM_FLAGS) $(NASM_INCLUDE) -o $@ $<

# Header dependencies.  The object rules above only list the `.c` file as a
# prerequisite, so WITHOUT this a header-only edit (a struct field added to
# `hda.h`, an offset added to `*_layout.h`) left every object that includes it
# stale and silently linked two different views of the same struct -- observed
# for real while landing D-79, where `aethelc_main.o` still had the old, smaller
# `HdaEmitOptions` and `hda_gen.o` read a field past the end of it (garbage in
# `pulse/memory`).  `-MMD -MP` records those headers at compile time.
-include $(COMPILER_C_OBJS:$(OBJ_EXT)=.d)
-include $(AETB_GEN_OBJ:$(OBJ_EXT)=.d)

clean:
	rm -rf $(BUILD_DIR)

# Backward-compatible aliases

# New aliases
compilerCore: $(COMPILER_CORE)

status:
	@test -f "$(COMPILER_CORE)" && echo "✓ Core Compiler" || echo "✗ Core Compiler (missing)"
	@test -f "$(AEFSTOOL_OUT)" && echo "✓ aefstool" || echo "✗ aefstool (missing)"

help:
	@echo "make all            - Build core compiler + aefstool"
	@echo "make all os=win     - Cross-build Windows x64 on macOS (mingw-w64 required)"
	@echo "make compilerCore   - Build core compiler"
	@echo "make aefstool       - Build the host-side AEFS disk tool (build/output/aefstool)"
	@echo "make tools          - Same as 'make aefstool'"
	@echo "make aefstool-test  - Run the aefstool test suite"
	@echo "make check-platform - Show platform/toolchain info"
	@echo "make clean          - Remove build outputs"
	@echo "make test           - Run the compiler test suite (corpus + ISA goldens)"

# =============================================================================
# core/toolsC/aefstool -- AethelOS 宿主侧磁盘工具
#
# 纯 C11，除 libc 外无依赖。产物 build/output/aefstool。
# 权威依据：AethelOS/docs/design/AEFS.md、AethelOS/docs/AEFS-LAYOUT.md，
#           以及 aefstool/LAYOUT.md（池内部结构的位级冻结）。
# =============================================================================
AEFSTOOL_DIR := $(TOOLS_C_DIR)/aefstool
AEFSTOOL_INCLUDE := $(AEFSTOOL_DIR)/include
AEFSTOOL_SRC := $(AEFSTOOL_DIR)/src
AEFSTOOL_OUT := $(OUTPUT_DIR)/aefstool$(EXE_EXT)

AEFSTOOL_CFLAGS := $(NATIVE_CFLAGS) -std=c11 -I$(AEFSTOOL_INCLUDE) -I$(AEFSTOOL_SRC)

AEFSTOOL_SRCS := \
	$(AEFSTOOL_SRC)/common/util.c \
	$(AEFSTOOL_SRC)/common/xxh3.c \
	$(AEFSTOOL_SRC)/common/aethelid.c \
	$(AEFSTOOL_SRC)/disk/layout.c \
	$(AEFSTOOL_SRC)/disk/blockio.c \
	$(AEFSTOOL_SRC)/disk/adl.c \
	$(AEFSTOOL_SRC)/disk/gpt.c \
	$(AEFSTOOL_SRC)/aefs/path.c \
	$(AEFSTOOL_SRC)/aefs/aefs.c \
	$(AEFSTOOL_SRC)/cli/cliutil.c \
	$(AEFSTOOL_SRC)/cli/main.c \
	$(AEFSTOOL_SRC)/cli/cmd-format.c \
	$(AEFSTOOL_SRC)/cli/cmd-show.c \
	$(AEFSTOOL_SRC)/cli/cmd-edit.c \
	$(AEFSTOOL_SRC)/cli/cmd-fsck.c

tools: aefstool

aefstool: $(AEFSTOOL_OUT)

$(AEFSTOOL_OUT): $(AEFSTOOL_SRCS) | build-dirs
	@echo "================================================================================"
	@echo "Building aefstool (host-side AEFS disk tool)"
	@echo "  Sources: $(words $(AEFSTOOL_SRCS)) C files"
	@echo "  Output:  $@"
	@echo "================================================================================"
	$(NATIVE_CC) $(AEFSTOOL_CFLAGS) -o $@ $(AEFSTOOL_SRCS) $(NATIVE_LDLIBS)
	@echo "✓ aefstool built: $@"

# 独立跑 aefstool 自己的测试套件（不并入 `make test` 的 9 道门，保持门禁不变）
aefstool-test: $(AEFSTOOL_OUT)
	@AEFSTOOL=$(AEFSTOOL_OUT) sh $(AEFSTOOL_DIR)/tests/run_tests.sh

# =============================================================================
# Compiler test suite
#
# These tests belong to the COMPILER repository: they exercise aethelc itself
# (language semantics, instruction encodings, diagnostics), not AethelOS.
# AethelOS consumes a built compiler exactly like a Python project consumes an
# installed interpreter -- it neither rebuilds nor re-tests it. Keeping the suite
# here is what makes `make all` / `make qemu` in AethelOS pure OS operations.
#
# Coverage:
#   tests/gen_isa_corpus.py  -- source of truth for corpus/isa/*.ae + isa_expected.tsv
#   tests/isa_golden.py      -- byte-level golden; NASM is an independent reference
#   tests/run_compiler_tests.sh -- positive/negative/pending corpus, bounded time
#                                 (with per-entry `.args` / `.expect` sidecars, so a
#                                  negative test asserts its *message*, not just rc)
#   tests/e0_assert.py       -- E-0.1..E-0.5 byte-level artifact assertions
#   tools/gen_abi_table.py   -- generated ABI artifacts must match their tables
# =============================================================================
PYTHON ?= python3

test: test-compiler test-macos test-aecb test-core test-import test-dynamic test-setup

test-compiler: $(COMPILER_CORE)
	@chmod +x tests/run_compiler_tests.sh tests/gen_isa_corpus.py tests/isa_golden.py \
	          tests/e0_assert.py tests/check_aetb_layout.py tests/mutation_check.sh \
	          tests/scan_silent_defects.py tests/check_layout_comment_lengths.py \
	          tools/gen_abi_table.py tools/gen_layout_inc.py
	@$(PYTHON) tests/gen_isa_corpus.py
	@$(PYTHON) tests/isa_golden.py --root $(ROOT) --aethelc $(COMPILER_CORE)
	@tests/run_compiler_tests.sh $(COMPILER_CORE)
	@$(PYTHON) $(ROOT)/tools/gen_abi_table.py --root $(ROOT) --check
	@$(PYTHON) tests/e0_assert.py --root $(ROOT) --aethelc $(COMPILER_CORE)
	@$(PYTHON) tests/check_aetb_layout.py --root $(ROOT) --aethelc $(COMPILER_CORE)
	@$(PYTHON) tests/check_layout_comment_lengths.py --root $(ROOT)
	@$(PYTHON) tests/scan_silent_defects.py --root $(ROOT) --no-consumer --gate

# Native macOS arm64 end-to-end test: compile a real dynamic Mach-O, run it on
# this host, and verify imports/signature/LC_MAIN.  The script exits 77 on a
# non-Darwin/non-arm64 host and this recipe treats that as a skip.
test-macos: $(COMPILER_CORE)
	@chmod +x tests/macos/run_macos_tests.sh
	@tests/macos/run_macos_tests.sh $(COMPILER_CORE) || { rc=$$?; if [ $$rc -eq 77 ]; then exit 0; fi; exit $$rc; }

# Generic aecb weaver: compile a real ELF64/AArch64 from a blueprint and run it
# in an Apple container Linux guest when the service is available.
test-aecb: $(COMPILER_CORE)
	@chmod +x tests/aecb/run_aecb_tests.sh
	@tests/aecb/run_aecb_tests.sh $(COMPILER_CORE)

# AELibrary is the first-class core library; portable modules run on the
# native macOS target, with the runtime/ABI loaded from <install>/Library.
test-core: $(COMPILER_CORE)
	@chmod +x tests/core/run_core_tests.sh
	@tests/core/run_core_tests.sh $(COMPILER_CORE)

# Project imports: CORE manifest resolution, [External] packages, cycles and
# the deprecated --lib compatibility path.
test-import: $(COMPILER_CORE)
	@chmod +x tests/import/run_import_tests.sh
	@tests/import/run_import_tests.sh $(COMPILER_CORE)

# Real binary-library contracts: custom dylib, PE import table, static blob.
test-dynamic: $(COMPILER_CORE)
	@chmod +x tests/dynamic/run_dynamic_tests.sh
	@tests/dynamic/run_dynamic_tests.sh $(COMPILER_CORE)

# Portable setup scripts: syntax, English-only output and fail-closed offline.
test-setup: $(COMPILER_CORE)
	@chmod +x tests/setup/run_setup_tests.sh
	@tests/setup/run_setup_tests.sh $(COMPILER_CORE)

# ISA byte-level golden only (fast; same independent NASM reference).
test-isa: $(COMPILER_CORE)
	@$(PYTHON) tests/isa_golden.py --root $(ROOT) --aethelc $(COMPILER_CORE)

# AETB/`AethelBinaryHeader` layout gate only (owner ruling D-73 -- the frozen
# offsets, the generated assembly view, the real emitters, the real consumer and
# the `.let` weave paths).
test-layout: $(COMPILER_CORE)
	@chmod +x tests/check_aetb_layout.py tests/check_layout_comment_lengths.py tools/gen_layout_inc.py
	@$(PYTHON) tests/check_aetb_layout.py --root $(ROOT) --aethelc $(COMPILER_CORE)
	@$(PYTHON) tests/check_layout_comment_lengths.py --root $(ROOT)

# E-0.1..E-0.5 byte-level assertions only.
test-e0: $(COMPILER_CORE)
	@chmod +x tests/e0_assert.py
	@$(PYTHON) tests/e0_assert.py --root $(ROOT) --aethelc $(COMPILER_CORE)

# Mutation verification: prove every E-0 assertion can fail (R-25/R-31/R-41/R-47
# discipline).  Builds a private copy of the repository and mutates it, so it is
# slower than `make test` and never touches this working tree.  Deliberately NOT
# part of `make test`; run it whenever an assertion is added or changed.
test-mutation:
	@chmod +x tests/mutation_check.sh
	@tests/mutation_check.sh

# Windows real-machine gate.  AEL_WIN_PASS must be exported; the host defaults
# to 192.168.1.104 and can be overridden with AEL_WIN_HOST.
test-windows: compilerCore
	@test -n "$$AEL_WIN_PASS" || { echo "AEL_WIN_PASS is not set" >&2; exit 2; }
	bash tests/windows/run_windows_tests.sh \
		tests/windows/ShortCircuitTest.ae \
		Library/Windows/tests/*.ae
