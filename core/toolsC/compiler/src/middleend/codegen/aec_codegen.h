/*
 * Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * AethelOS Aethelium Compiler - Code Generator Header
 * 代码生成器：AST → x86-64 汇编
 */

#ifndef AEC_CODEGEN_H
#define AEC_CODEGEN_H

#include "aec_parser.h"
#include "abi_profile.h"
#include <stdio.h>

/*
 * One unresolved call to a host symbol.  The target-format weaver owns the
 * symbol -> stub/GOT/import translation; codegen only records the call site
 * and the logical (dylib, symbol) pair so a hosted image can be linked by the
 * loader at run time without a separate linker.
 *
 * `code_offset` is the offset of the instruction/immediate inside ActFlow
 * (AArch64: the `bl` instruction; x86-64: the rel32 field).  `symbol` is the
 * raw C name without the ABI symbol prefix (the weaver applies it).
 */
typedef struct {
    uint32_t code_offset;
    uint32_t rel_width;      /* 26 for AArch64 BL, 4 for x86-64 rel32 */
    const char *symbol;
    const char *dylib;
} CodegenExternalCall;

/* Compiler facts handed to a generic weaver.  These are NOT read from AETB:
 * codegen owns them directly, so AECB never treats a target image as an
 * intermediate symbol store. */
typedef enum {
    CODEGEN_SYMBOL_FUNCTION = 1,
    CODEGEN_SYMBOL_DATA = 2
} CodegenSymbolKind;

typedef struct {
    const char *name;      /* Aethelium declaration name */
    uint64_t offset;       /* offset inside its zone */
    uint64_t size;
    uint32_t kind;         /* CodegenSymbolKind */
    uint32_t section;      /* 1 act/flow, 2 mirror/state, 3 truth, 4 pulse */
} CodegenSymbol;

typedef struct {
    const char *symbol;    /* C symbol (no _ prefix) */
    const char *dylib;     /* logical dylib, e.g. System */
    uint32_t index;
} CodegenImport;

/* Hosted/binary library contract registered by `use` (from an AECB
 * declaration).  `kind`: 1 dynamic, 2 static.  `platform`: 1 Darwin,
 * 2 Windows, 0 any.  Static libraries carry their blob bytes and a symbol
 * table; codegen appends every blob to ActFlow and patches static calls. */
typedef struct {
    const char *library;
    const char *name;        /* Aethelium-visible name */
    const char *symbol;      /* binary symbol */
    uint64_t offset;
    int has_offset;
} CodegenHostExport;

typedef struct {
    const char *logical;
    const char *path;        /* dylib install name / DLL name / static file */
    const char *dll_name;    /* PE loader name (may equal path) */
    int kind;
    int platform;
    uint8_t *blob;
    size_t blob_size;
    CodegenHostExport *exports;
    size_t export_count;
    size_t export_capacity;
} CodegenHostLibrary;

typedef struct {
    uint32_t code_offset;    /* offset of the FF 15 instruction in ActFlow */
    const char *dll;
    const char *symbol;
} CodegenPeImportCall;

typedef struct CodegenRuntime CodegenRuntime;

typedef struct {
    FILE *output;
    FILE *binary_output;     /* 原始二进制输出（硬件层使用） */
    int label_count;
    int var_offset;
    int machine_bits;
    const char *target_isa;
    int target_format;       /* TARGET_FORMAT_*: PE, AETB, BIN等 */
    int use_uefi;            /* PE/UEFI时为1 */
    int use_syscall;         /* AETB/AKI/SRV/HDA时为1 */
    int in_hardware_block;   /* 是否在硬件层块中（直接二进制输出） */
    int emit_assembly;       /* 是否输出汇编文本（0=二进制，1=汇编） */
    char error[1024];        /* 扩展错误缓冲区 - 工业级别 */
    char errors[64][256];    /* 错误历史记录 */
    int error_count;         /* 错误计数 */
    /* [任务实现-06] 入口点管理 */
    const char *entry_point_name;  /* 从命令行或@entry装饰器指定的入口点名称 */
    uint64_t pulse_memory_size;    /* 新增：支持 PulseMemory (BSS) 大小传参 */
    /* E-0.4: 1 — 本编译单元确实声明了入口（@entry 或 --entry），0 — 没有。
     * 与 `entry_point` 的区别：入口函数的偏移**可以是 0**（它是行为流的第一段），
     * 因此"偏移为 0"不能用来判断"没有入口"。.srv 的 srv/genesis 需要这个事实。 */
    int has_explicit_entry;

    /* Hosted-runtime contract: set by the driver before codegen.  A NULL
     * profile means the target is freestanding and must not emit host calls. */
    const AetheliumAbiProfile *abi_profile;
    CodegenRuntime *runtime;
} CodeGenerator;

int codegen_register_host_library(CodeGenerator *gen, const char *logical,
                                  const char *path, int kind, int platform,
                                  const char *dll_name);
int codegen_register_host_export(CodeGenerator *gen, const char *library,
                                 const char *name, const char *symbol,
                                 uint64_t offset, int has_offset);
int codegen_register_static_blob(CodeGenerator *gen, const char *library,
                                 const uint8_t *data, size_t size);
const CodegenHostLibrary *codegen_host_libraries(CodeGenerator *gen, size_t *count);
const CodegenPeImportCall *codegen_pe_import_calls(CodeGenerator *gen, size_t *count);
int codegen_has_static_libraries(CodeGenerator *gen);

/* Append every static blob to ActFlow (16-byte aligned), then patch the
 * recorded static calls (AArch64 BL / x86-64 rel32).  On success `*out_data`
 * is an owned buffer and `*out_size` its size; the caller frees it. */
int codegen_blend_static_blobs(CodeGenerator *gen, const uint8_t *code, size_t code_size,
                               uint8_t **out_data, size_t *out_size,
                               char *err, size_t err_size);


/**
 * 创建代码生成器
 * @param output 输出文件指针
 * @return 初始化的代码生成器
 */
CodeGenerator* codegen_create(FILE *output);

int codegen_set_target(CodeGenerator *gen, const char *isa, int machine_bits);

/* Attach the [ABI] profile used by hosted targets. */
void codegen_set_abi_profile(CodeGenerator *gen, const AetheliumAbiProfile *abi);

/**
 * 析构代码生成器
 * @param gen 代码生成器
 */
void codegen_destroy(CodeGenerator *gen);

/**
 * 生成代码
 * @param gen 代码生成器
 * @param ast 抽象语法树
 * @return 成功返回 0
 */
int codegen_generate(CodeGenerator *gen, ASTNode *ast);

/**
 * 获取错误信息
 * @param gen 代码生成器
 * @return 错误字符串
 */
const char* codegen_get_error(CodeGenerator *gen);

/*
 * Hosted-image helpers.
 *
 * `codegen_relocate_zones` re-applies every ActFlow -> ConstantTruth /
 * PulseMemory displacement against the *final* virtual addresses chosen by a
 * weaver.  Codegen already applied a default (contiguous) layout; this second
 * pass is what lets a non-contiguous Mach-O / aecb layout move zones without
 * silently breaking RIP-relative/ADR references.
 *
 * `code` is the ActFlow buffer (including any runtime entry stub that codegen
 * appended).  `truth_va`/`pulse_va` are virtual addresses; pass 0 for a zone
 * that does not exist.  Returns 0 on success, -1 on overflow/range error.
 */
int codegen_relocate_zones(CodeGenerator *gen, uint8_t *code, size_t code_size,
                           uint64_t code_va, uint64_t truth_va,
                           uint64_t pulse_va);

/* Runtime entry stub offset inside ActFlow (LC_MAIN target), 0 if none. */
uint64_t codegen_runtime_entry_offset(CodeGenerator *gen);

/* User @entry function offset inside ActFlow, 0 if none. */
uint64_t codegen_user_entry_offset(CodeGenerator *gen);

/*
 * External calls collected during codegen.  The returned array is owned by the
 * generator and remains valid until codegen_destroy().  `count` may be NULL.
 */
const CodegenExternalCall *codegen_external_calls(CodeGenerator *gen,
                                                  size_t *count);
const CodegenSymbol *codegen_symbols(CodeGenerator *gen, size_t *count);
const CodegenImport *codegen_imports(CodeGenerator *gen, size_t *count);

#endif /* AEC_CODEGEN_H */
